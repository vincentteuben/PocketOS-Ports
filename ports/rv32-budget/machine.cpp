// Machine support for the bare RV32 budget target: reset, the C library's
// system calls over QEMU semihosting, and the C++ runtime Core links to.
//
// The C library is the toolchain's newlib, as in a Tab5 image. Its memcpy,
// memmove and memset follow the same algorithms as the ESP32-P4 ROM copies
// a Tab5 image calls. README.md gives the instruction counts of both.
#include <errno.h>
#include <reent.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/stat.h>

extern "C" {
extern char __heap_start[], __heap_end[];

// Reset: QEMU jumps to the first byte of RAM in machine mode.
__attribute__((naked, section(".text.budget_reset"))) void _start() {
    asm(".option push\n.option norelax\nla gp, __global_pointer$\n.option pop\n"
        "la sp, __stack\n"
        "la a0, __bss_start\nla a1, __bss_end\n"
        "1: bgeu a0, a1, 2f\nsw zero, 0(a0)\naddi a0, a0, 4\nj 1b\n"
        "2: li t0, 0x2000\ncsrs mstatus, t0\n" // floating point on
        "call __libc_init_array\ncall main\ntail exit\n");
}

// The three instructions QEMU recognises as a semihosting request.
long budget_semihost(long operation, void* argument) {
    register long a0 asm("a0") = operation;
    register void* a1 asm("a1") = argument;
    asm volatile(".option push\n.option norvc\n.balign 16\n"
                 "slli zero, zero, 0x1f\nebreak\nsrai zero, zero, 7\n.option pop"
                 : "+r"(a0) : "r"(a1) : "memory");
    return a0;
}

struct _reent* __getreent() { return _GLOBAL_REENT; }
void* _sbrk(ptrdiff_t change) {
    static char* top = __heap_start;
    if (change > __heap_end - top || change < __heap_start - top) { errno = ENOMEM; return (void*)-1; }
    char* previous = top;
    top += change;
    return previous;
}
// Every stream is the console: SYS_WRITE0 takes zero-terminated text.
int _write(int, const void* data, size_t size) {
    const char* text = static_cast<const char*>(data);
    char part[128];
    for (size_t done = 0; done < size;) {
        size_t n = 0;
        while (n + 1 < sizeof(part) && done < size) part[n++] = text[done++];
        part[n] = 0;
        budget_semihost(0x04, part);
    }
    return int(size);
}
[[noreturn]] void _exit(int status) {
    long stopped[2] = {0x20026, status}; // application exit, with its status
    budget_semihost(0x20, stopped);
    for (;;) {}
}
int _close(int) { return 0; }
int _fstat(int, struct stat* status) { status->st_mode = S_IFCHR; return 0; }
int _isatty(int) { return 1; }
off_t _lseek(int, off_t, int) { return 0; }
int _read(int, void*, size_t) { return 0; }
int _getpid() { return 1; }
int _kill(int, int) { _exit(4); }

// libstdc++ is left out: its allocation failure path needs threads and
// unwinding. Core only needs these entry points.
void __cxa_pure_virtual() { abort(); }
void* __dso_handle = nullptr;
int __cxa_guard_acquire(char* guard) { return !*guard; }
void __cxa_guard_release(char* guard) { *guard = 1; }
void __cxa_guard_abort(char*) {}
}

void* operator new(size_t size) { void* p = malloc(size); if (!p) abort(); return p; }
void* operator new[](size_t size) { return operator new(size); }
void operator delete(void* p) noexcept { free(p); }
void operator delete[](void* p) noexcept { free(p); }
void operator delete(void* p, size_t) noexcept { free(p); }
void operator delete[](void* p, size_t) noexcept { free(p); }
