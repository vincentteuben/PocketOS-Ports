// PocketOS frame budget on a bare RV32IMAFC machine.
//
// The production Core, SILK and app catalogue run with the Tab5 settings on
// QEMU's virt board in machine mode. With -icount shift=0 the retired
// instruction counter is exact and repeatable, so every rendered frame gets
// a cost that does not depend on the host or on its load.
//
//   scenario -> frames -> instructions per frame -> report.py
//
// Instructions are not time. Memory speed, caches, the panel transfer and
// every peripheral are absent. Use the numbers to compare two builds of the
// same code, and to find where the instructions go. Measure time on a Tab5.
#include "pocketos/internal.h"
#include "pocketos/console.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef BUDGET_WIDTH
#define BUDGET_WIDTH 720
#define BUDGET_HEIGHT 1280
#endif
#ifndef BUDGET_OPTIONS
#define BUDGET_OPTIONS unknown
#endif
#define BUDGET_TEXT_(name) #name
#define BUDGET_TEXT(name) BUDGET_TEXT_(name)

extern "C" {
extern char __stack[], __stack_size[], __heap_start[];
long budget_semihost(long operation, void* argument);
}

namespace {
constexpr int W = BUDGET_WIDTH, H = BUDGET_HEIGHT;
uint16_t pixels[size_t(W) * H];
alignas(PocketOS) unsigned char os_storage[sizeof(PocketOS)];
PocketOS* os = nullptr;
uint32_t now_ms = 0;

// ---------------------------------------------------------------------------
// Machine: retired instructions, the timer and the stack
// ---------------------------------------------------------------------------
uint64_t retired() {
    uint32_t high, low, again;
    do {
        asm volatile("csrr %0, minstreth" : "=r"(high));
        asm volatile("csrr %0, minstret" : "=r"(low));
        asm volatile("csrr %0, minstreth" : "=r"(again));
    } while (high != again);
    return uint64_t(high) << 32 | low;
}

constexpr uint32_t StackPattern = 0x5ac3a55au;
uint32_t* stack_floor() { return reinterpret_cast<uint32_t*>(__stack - size_t(__stack_size)); }
// Paint everything below the caller. A later scan finds the deepest write.
__attribute__((noinline)) void stack_paint() {
    uint32_t* top = static_cast<uint32_t*>(__builtin_frame_address(0)) - 32;
    for (uint32_t* p = stack_floor(); p < top; ++p) *p = StackPattern;
}
size_t stack_used() {
    const uint32_t* p = stack_floor();
    const uint32_t* top = reinterpret_cast<uint32_t*>(__stack);
    while (p < top && *p == StackPattern) ++p;
    return size_t(top - p) * sizeof(uint32_t);
}
size_t heap_used() { return size_t(static_cast<char*>(sbrk(0)) - __heap_start); }

// ---------------------------------------------------------------------------
// Sampling profile
// ---------------------------------------------------------------------------
// QEMU's CLINT advances one tick per hundred instructions under
// -icount shift=0. The timer interrupt records the interrupted address and
// the return address register, which names the caller for as long as a
// routine has made no call of its own: all the time in memmove. The distance
// between samples changes every time, so a loop cannot hide behind a period
// that happens to match it.
volatile uint32_t* const mtimecmp = reinterpret_cast<volatile uint32_t*>(0x02004000u);
volatile uint32_t* const mtime = reinterpret_cast<volatile uint32_t*>(0x0200bff8u);
constexpr uint32_t TimerInterrupt = 0x80000007u, MachineTimerEnable = 1u << 7, MachineEnable = 1u << 3;
constexpr uint32_t SampleTicks = 32, SampleJitter = 64; // mean 6350 instructions
struct Sample { uint32_t pc, ra, count; };
constexpr unsigned SampleBits = 18;
constexpr uint32_t SampleSlots = 1u << SampleBits;
Sample* samples = nullptr;
uint32_t sample_seed = 0x2545f491u, sample_count = 0, sample_places = 0, sample_dropped = 0;
bool profiling = false;

inline __attribute__((always_inline)) void timer_arm() {
    sample_seed = sample_seed * 1664525u + 1013904223u;
    const uint32_t ticks = SampleTicks + (sample_seed >> 16) % SampleJitter;
    uint32_t high, low;
    do { high = mtime[1]; low = mtime[0]; } while (high != mtime[1]);
    const uint64_t next = (uint64_t(high) << 32 | low) + ticks;
    mtimecmp[1] = 0xffffffffu;
    mtimecmp[0] = uint32_t(next);
    mtimecmp[1] = uint32_t(next >> 32);
}

uint32_t fatal_cause = 0, fatal_pc = 0, fatal_value = 0;
[[noreturn]] void fatal_trap() {
    printf("FATAL\ttrap cause %08lx pc %08lx value %08lx\n", (unsigned long)fatal_cause,
           (unsigned long)fatal_pc, (unsigned long)fatal_value);
    _exit(3);
}

// The handler calls nothing, so only the registers it uses are saved, and
// its own return address is still the interrupted program's. An unexpected
// trap returns into fatal_trap, which reports it and stops.
__attribute__((interrupt("machine"), aligned(4))) void trap() {
    const uint32_t ra = uint32_t(uintptr_t(__builtin_return_address(0)));
    uint32_t cause, pc;
    asm volatile("csrr %0, mcause" : "=r"(cause));
    asm volatile("csrr %0, mepc" : "=r"(pc));
    if (cause != TimerInterrupt) {
        fatal_cause = cause;
        fatal_pc = pc;
        asm volatile("csrr %0, mtval" : "=r"(fatal_value));
        asm volatile("csrw mepc, %0" : : "r"(reinterpret_cast<uintptr_t>(&fatal_trap)));
        return;
    }
    // Open addressing, at most half full, so a probe always ends.
    for (uint32_t slot = (pc * 0x9e3779b1u ^ ra * 0x85ebca6bu) >> (32 - SampleBits);;
         slot = (slot + 1) & (SampleSlots - 1)) {
        Sample& sample = samples[slot];
        if (sample.count && sample.pc == pc && sample.ra == ra) { ++sample.count; break; }
        if (sample.count) continue;
        if (sample_places == SampleSlots / 2) { ++sample_dropped; break; }
        sample.pc = pc;
        sample.ra = ra;
        sample.count = 1;
        ++sample_places;
        break;
    }
    ++sample_count;
    timer_arm();
}

void profile_setup() {
    samples = static_cast<Sample*>(calloc(SampleSlots, sizeof(Sample)));
    if (!samples) { puts("FATAL\tno memory for the profile"); exit(2); }
    asm volatile("csrs mstatus, %0" : : "r"(MachineEnable));
    profiling = true;
}
void profile_start() {
    if (!profiling) return;
    timer_arm();
    asm volatile("csrs mie, %0" : : "r"(MachineTimerEnable));
}
void profile_stop() {
    if (profiling) asm volatile("csrc mie, %0" : : "r"(MachineTimerEnable));
}
void profile_report(const char* scenario, uint64_t instructions) {
    if (!profiling) return;
    printf("P#\t%s\t%lu\t%llu\t%lu\n", scenario, (unsigned long)sample_count,
           (unsigned long long)instructions, (unsigned long)sample_dropped);
    for (uint32_t i = 0; i < SampleSlots; ++i) {
        Sample& sample = samples[i];
        if (!sample.count) continue;
        printf("P\t%s\t%08lx\t%08lx\t%lu\n", scenario, (unsigned long)sample.pc,
               (unsigned long)sample.ra, (unsigned long)sample.count);
        sample = {};
    }
    sample_count = sample_places = sample_dropped = 0;
}

// ---------------------------------------------------------------------------
// Platform: a Tab5 without the peripherals
// ---------------------------------------------------------------------------
bool touching = false;
uint16_t touch_x = 0, touch_y = 0;
uint32_t blits = 0, blit_pixels = 0;

struct StoredFile { char path[96]; uint8_t* data; size_t size; };
StoredFile files[32] = {};
StoredFile* file_find(const char* path) {
    for (auto& file : files) if (file.data && !strcmp(file.path, path)) return &file;
    return nullptr;
}
PocketOSStorageReadResult storage_read_checked(void*, const char* path, void* out, size_t capacity, size_t* size) {
    using R = PocketOSStorageReadResult;
    if (!path || !out || !size) return R::InvalidArgument;
    const StoredFile* file = file_find(path);
    if (!file) return R::Missing;
    if (file->size > capacity) return R::BufferTooSmall;
    memcpy(out, file->data, file->size);
    *size = file->size;
    return R::Ok;
}
bool storage_read(void* user, const char* path, void* out, size_t capacity, size_t* size) {
    return storage_read_checked(user, path, out, capacity, size) == PocketOSStorageReadResult::Ok;
}
bool storage_write(void*, const char* path, const void* data, size_t size) {
    if (!path || strlen(path) >= sizeof(StoredFile::path) || (!data && size)) return false;
    StoredFile* file = file_find(path);
    if (!file) for (auto& candidate : files) if (!candidate.data) { file = &candidate; break; }
    if (!file) return false;
    auto* copy = static_cast<uint8_t*>(malloc(size ? size : 1));
    if (!copy) return false;
    if (size) memcpy(copy, data, size);
    free(file->data);
    strcpy(file->path, path);
    file->data = copy;
    file->size = size;
    return true;
}

bool platform_init(void*, PocketOSPlatformState* state) {
    state->video_ready = state->touch_ready = state->storage_ready = true;
    state->audio_ready = state->serial_ready = true;
    state->cpu_cores = 2;
    state->cpu_mhz = 360;
    state->battery_percent = -1;
    state->battery_mv = -1;
    return true;
}
void platform_update(void*, PocketOSPlatformState* state) {
    state->touching = touching;
    if (touching) { state->touch_x = touch_x; state->touch_y = touch_y; }
    // A level device on a desk, and a calendar that follows the frame clock.
    state->imu_ready = true;
    state->accel_x = 0.02f; state->accel_y = -0.01f; state->accel_z = 1.0f;
    const uint32_t seconds = 12u * 3600u + now_ms / 1000u;
    state->rtc_ready = true;
    state->rtc_year = 2026; state->rtc_month = 12; state->rtc_day = 22;
    state->rtc_hour = int(seconds / 3600u % 24u);
    state->rtc_minute = int(seconds / 60u % 60u);
    state->rtc_second = int(seconds % 60u);
    state->power_ready = true;
    state->battery_mv = 3900;
}
uint32_t platform_millis(void*) { return now_ms; }
uint32_t platform_micros(void*) { return now_ms * 1000u; }
uint16_t* platform_framebuffer(void*, size_t* capacity) {
    if (capacity) *capacity = size_t(W) * H;
    return pixels;
}
void platform_blit(void*, int, int, int w, int h, const uint16_t*, int) {
    ++blits;
    blit_pixels += uint32_t(w) * uint32_t(h);
}
void platform_ignore_int(void*, int) {}
void platform_tone(void*, int, int) {}
void platform_scan(void*) {}
int platform_http(void*, const char*, const char*, const char*, char* out, size_t capacity) {
    if (out && capacity) out[0] = 0;
    return -1;
}
void platform_text(void*, const char*) {}

// ---------------------------------------------------------------------------
// Scenarios
// ---------------------------------------------------------------------------
// Every pixel of every frame of a scenario goes into one hash, so "same"
// in a comparison means that no frame changed, not only the last one.
uint32_t frame_hash(uint32_t hash) {
    for (uint16_t pixel : pixels) hash = (hash ^ pixel) * 16777619u;
    return hash;
}
uint32_t frame_interval() {
    return 1000u / uint32_t(pocketos::clamp_int(pocketos::S(os)->target_fps, 10, 60));
}
// One rendered frame. The clock advances by exactly one frame interval, so
// Core renders once in every loop, as it does on a device that keeps up.
uint64_t frame() {
    now_ms += frame_interval();
    profile_start();
    const uint64_t start = retired();
    os->loop();
    const uint64_t cost = retired() - start;
    profile_stop();
    return cost;
}

struct Measure {
    const char* name;
    unsigned frames = 0;
    uint64_t first = 0, sum = 0, low = ~uint64_t(0), high = 0;
    uint32_t hash = 2166136261u;
    explicit Measure(const char* scenario) : name(scenario) { stack_paint(); }
    void add(uint64_t cost) {
        if (!frames) first = cost;
        ++frames;
        sum += cost;
        if (cost < low) low = cost;
        if (cost > high) high = cost;
        hash = frame_hash(hash);
    }
    void run(unsigned count) { for (unsigned i = 0; i < count; ++i) add(frame()); }
    ~Measure() {
        if (!frames) return;
        printf("F\t%s\t%u\t%llu\t%llu\t%llu\t%llu\t%08lx\t%lu\t%lu\n", name, frames,
               (unsigned long long)first, (unsigned long long)(sum / frames),
               (unsigned long long)low, (unsigned long long)high, (unsigned long)hash,
               (unsigned long)stack_used(), (unsigned long)heap_used());
        profile_report(name, sum);
    }
};

const char* active_app() {
    auto* state = pocketos::S(os);
    return state->apps[state->current_app].id;
}
bool launch(const char* id) {
    char line[48];
    snprintf(line, sizeof(line), "app launch %s", id);
    return pocket_os_console_execute(*os, line) && pocketos::str_eq(active_app(), id);
}
void tap(Measure& measure, int x, int y) {
    touch_x = uint16_t(x); touch_y = uint16_t(y);
    touching = true;
    measure.run(2);
    touching = false;
    measure.run(1);
}
void swipe(Measure& measure, int x0, int y0, int x1, int y1) {
    constexpr int Steps = 6;
    touching = true;
    for (int i = 0; i <= Steps; ++i) {
        touch_x = uint16_t(x0 + (x1 - x0) * i / Steps);
        touch_y = uint16_t(y0 + (y1 - y0) * i / Steps);
        measure.run(1);
    }
    touching = false;
    measure.run(1);
}
// Frames until the SILK transition has finished, bounded.
void settle(Measure& measure) {
    for (unsigned i = 0; i < 40; ++i) {
        measure.add(frame());
        if (pocketos::S(os)->silk.view().app_transition >= 0.999f) break;
    }
}

// The words after the program name on QEMU's semihosting command line.
char command_line[256];
const char* words[24];
int word_count = 0;
bool read_command_line() {
    long request[2] = {long(uintptr_t(command_line)), long(sizeof(command_line))};
    if (budget_semihost(0x15, request) != 0) return false;
    bool program = true;
    for (char* p = command_line; *p;) {
        while (*p == ' ') *p++ = 0;
        if (!*p) break;
        if (!program) {
            if (word_count == int(sizeof(words) / sizeof(words[0]))) return false;
            words[word_count++] = p;
        }
        program = false;
        while (*p && *p != ' ') ++p;
    }
    return true;
}
bool option(const char* word) { return !strcmp(word, "profile") || !strncmp(word, "frames=", 7); }
// Without scenario names every scenario runs.
bool word_used[sizeof(words) / sizeof(words[0])];
bool wanted(const char* id) {
    bool filtered = false;
    for (int i = 0; i < word_count; ++i) {
        if (option(words[i])) continue;
        filtered = true;
        if (!strcmp(words[i], id)) return word_used[i] = true;
    }
    return !filtered;
}
}

int main() {
    asm volatile("csrw mtvec, %0" : : "r"(reinterpret_cast<uintptr_t>(&trap)));
    if (!read_command_line()) { puts("FATAL\tthe command line is too long"); return 2; }
    unsigned steady = 30;
    bool profile = false;
    for (int i = 0; i < word_count; ++i) {
        if (!strcmp(words[i], "profile")) profile = true;
        else if (!strncmp(words[i], "frames=", 7)) steady = unsigned(atoi(words[i] + 7));
    }
    if (!steady || steady > 10000) { puts("FATAL\tframes must be 1..10000"); return 2; }

    PocketOSPlatform platform{};
    platform.video_width = W;
    platform.video_height = H;
    platform.button_count = 0;
    platform.init = platform_init;
    platform.update = platform_update;
    platform.millis = platform_millis;
    platform.micros = platform_micros;
    platform.video_framebuffer = platform_framebuffer;
    platform.video_blit_rgb565 = platform_blit;
    platform.video_orientation = platform_ignore_int;
    platform.video_brightness = platform_ignore_int;
    platform.storage_read = storage_read;
    platform.storage_write = storage_write;
    platform.storage_read_checked = storage_read_checked;
    platform.audio_tone = platform_tone;
    platform.audio_volume = platform_ignore_int;
    platform.network_scan = platform_scan;
    platform.network_http = platform_http;
    platform.serial_write = platform_text;
    platform.console_write = platform_text;

    printf("I\ttarget\t%s\nI\tdisplay\t%dx%d\nI\tcompiler\tGCC %s\nI\toptions\t%s\nI\tmode\t%s\n",
           POCKET_OS_TARGET_NAME, W, H, __VERSION__, BUDGET_TEXT(BUDGET_OPTIONS), profile ? "profile" : "count");
    stack_paint();
    const uint64_t init_start = retired();
    os = new (os_storage) PocketOS(platform);
    if (!os->init()) { puts("FATAL\tPocketOS init failed"); return 1; }
    printf("I\tinit\t%llu\nI\tinit_stack\t%lu\nI\tapps\t%lu\nI\tframe_ms\t%lu\n",
           (unsigned long long)(retired() - init_start), (unsigned long)stack_used(),
           (unsigned long)pocketos::S(os)->app_count, (unsigned long)frame_interval());
    if (profile) profile_setup();
    auto* state = pocketos::S(os);

    {
        Measure boot("boot");
        while (state->boot_active && boot.frames < 2000) boot.add(frame());
        if (state->boot_active) { puts("FATAL\tboot did not finish"); return 1; }
    }
    if (wanted("LAUNCHER")) {
        { Measure open("LAUNCHER open"); settle(open); }
        { Measure idle("LAUNCHER"); idle.run(steady); }
        {
            Measure page("LAUNCHER swipe");
            swipe(page, W * 4 / 5, H / 2, W / 5, H / 2);
            page.run(12);
        }
        { Measure back("LAUNCHER swipe back"); swipe(back, W / 5, H / 2, W * 4 / 5, H / 2); back.run(12); }
        {
            // A notification on top of the idle launcher.
            os->app_alert("BUDGET", "Budget", "A notification over the launcher", 600, 0x07e0);
            Measure toast("SILK toast");
            while (toast.frames < 200) {
                toast.add(frame());
                if (!state->silk.view().alert_active) break;
            }
        }
    }
    for (size_t i = 1; i < state->app_count; ++i) {
        const char* id = state->apps[i].id;
        if (!wanted(id)) continue;
        char name[32];
        const uint64_t before = retired();
        if (!launch(id)) { printf("FATAL\t%s did not launch\n", id); return 1; }
        const uint64_t command = retired() - before;
        {
            snprintf(name, sizeof(name), "%s open", id);
            Measure open(name);
            open.add(frame() + command);
            settle(open);
        }
        { Measure run(id); run.run(steady); }
        if (pocketos::str_eq(id, "FENIX")) {
            // The first tap shows the RASTA and KEHMRA verification scene.
            { Measure change("FENIX tap"); tap(change, W / 2, H / 2); }
            { Measure paths("FENIX 2D"); paths.run(steady); }
        }
        if (!pocketos::str_eq(active_app(), id) && !pocketos::str_eq(id, "FENIX")) {
            printf("W\t%s left the foreground\n", id);
        }
    }
    for (int i = 0; i < word_count; ++i) {
        if (!option(words[i]) && !word_used[i]) { printf("FATAL\tno scenario is named %s\n", words[i]); return 2; }
    }
    printf("I\tblits\t%lu\nI\tblit_pixels\t%lu\nI\tdone\t1\n", (unsigned long)blits, (unsigned long)blit_pixels);
    return 0;
}
