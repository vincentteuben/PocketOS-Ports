#include "pocketos/internal.h" // Inspect boot/app state only in --smoke.
#include "renderer.h"
#include <array>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <poll.h>

#ifndef PORT_MONO
#define PORT_MONO 0
#endif
namespace {
constexpr int W=PORT_MONO ? 128 : 240, H=PORT_MONO ? 64 : 135;
using Clock=std::chrono::steady_clock;
volatile std::sig_atomic_t stopped=0;
void stop(int) { stopped=1; }
struct Terminal {
    termios saved{};
    bool active=false;
    ~Terminal() {
        if(active) {
            tcsetattr(STDIN_FILENO,TCSANOW,&saved);
            std::fputs("\033[0m\033[?7h\033[?25h\033[?1049l",stdout);
            std::fflush(stdout);
        }
    }
    bool open() {
        winsize ws{};
        if(!isatty(0)||!isatty(1)||ioctl(1,TIOCGWINSZ,&ws)<0||
            ws.ws_col<W||ws.ws_row<(H+1)/2) {
            std::fprintf(stderr,"Need a UTF-8 terminal with at least %d columns and %d rows.\n",W,(H+1)/2);
            return false;
        }
        if(tcgetattr(0,&saved)<0) return false;
        auto raw=saved;
        raw.c_lflag &= ~(ICANON|ECHO);
        raw.c_cc[VMIN]=0; raw.c_cc[VTIME]=0;
        if(tcsetattr(0,TCSANOW,&raw)<0) return false;
        active=true;
        std::fputs("\033[?1049h\033[?25l\033[?7l\033[2J",stdout);
        return true;
    }
};
struct Adapter {
    std::array<uint16_t,size_t(W)*H> pixels{};
    terminal_port::Display display{W,H,PORT_MONO!=0};
    Clock::time_point start=Clock::now();
    bool headless=false;
    unsigned frames=0, presentations=0;
    int smoke_key=-1;
    void flush() {
        auto frame=display.frame();
        if(frame.empty()) return;
        ++presentations;
        if(!headless) {
            if(std::fwrite(frame.data(),1,frame.size(),stdout)!=frame.size()||std::fflush(stdout)!=0) stopped=1;
        }
    }
};
Adapter& a(void* p) { return *static_cast<Adapter*>(p); }
uint32_t micros(void* p) {
    return uint32_t(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-a(p).start).count());
}
uint32_t millis(void* p) {
    return uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-a(p).start).count());
}
void delay(void* p,uint32_t ms) { a(p).flush(); std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
bool init(void*,PocketOSPlatformState* s) {
    s->video_ready=s->buttons_ready=true;
    return true;
}
void update(void* p,PocketOSPlatformState* s) {
    auto push=[&](PocketOSEventType e) {
        if(s->navigation_count<sizeof s->navigation_keys)
            s->navigation_keys[s->navigation_count++]=uint8_t(e);
    };
    if(a(p).headless) {
        if(a(p).smoke_key>=0) {
            push(static_cast<PocketOSEventType>(a(p).smoke_key));
            a(p).smoke_key=-1;
        }
        return;
    }
    char ch;
    // WASD, Enter, brackets and Backspace avoid ambiguous escape sequences.
    for(unsigned n=0;n<16 && read(0,&ch,1)==1;++n) {
        using E=PocketOSEventType;
        switch(ch) {
        case 'a': push(E::KeyLeft); break;
        case 'd': push(E::KeyRight); break;
        case 'w': push(E::KeyUp); break;
        case 's': push(E::KeyDown); break;
        case '\r': case '\n': case ' ': push(E::KeyActivate); break;
        case '[': push(E::KeyPreviousPage); break;
        case ']': push(E::KeyNextPage); break;
        case 127: case 8: push(E::KeyEscape); break;
        case 'q': stopped=1; break;
        default: break;
        }
    }
}
uint16_t* framebuffer(void* p,size_t* n) { if(n)*n=a(p).pixels.size(); return a(p).pixels.data(); }
void blit(void* p,int x,int y,int w,int h,const uint16_t* src,int stride) {
    a(p).display.blit(x,y,w,h,src,stride);
}
}
int main(int argc,char** argv) {
    Adapter adapter;
    adapter.headless=argc==2 && std::strcmp(argv[1],"--smoke")==0;
    if(argc>1&&!adapter.headless) { std::fputs("Usage: target [--smoke]\n",stderr); return 2; }
    Terminal terminal;
    if(!adapter.headless&&!terminal.open()) return 2;
    std::signal(SIGINT,stop); std::signal(SIGTERM,stop);
    PocketOSPlatform p{};
    p.user=&adapter; p.video_width=W; p.video_height=H;
    p.video_format=PORT_MONO?PocketOSPixelFormat::Mono1:PocketOSPixelFormat::RGB565;
    p.init=init; p.update=update; p.millis=millis; p.micros=micros; p.delay_ms=delay;
    p.video_framebuffer=framebuffer; p.video_blit_rgb565=blit;
    PocketOS os(p);
    if(!os.init()) return 1;
    os.set_target_fps(10);
    auto until=Clock::now()+std::chrono::seconds(5);
    while(!stopped) {
        os.loop(); adapter.flush(); ++adapter.frames;
        if(adapter.headless&&Clock::now()>=until) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if(adapter.headless) {
        std::printf("PocketOS %dx%d: %u loops, %u changed frames, %zu native bytes\n",
                    W,H,adapter.frames,adapter.presentations,adapter.display.native_bytes());
        auto* state=pocketos::S(&os);
        if(state->boot_active || !state->app_count ||
            std::strcmp(state->apps[state->current_app].id,"LAUNCHER") || adapter.presentations<2) return 1;
        adapter.smoke_key=int(PocketOSEventType::KeyActivate);
        os.loop(); adapter.flush();
        if(!std::strcmp(state->apps[state->current_app].id,"LAUNCHER")) return 1;
        adapter.smoke_key=int(PocketOSEventType::KeyEscape);
        os.loop(); adapter.flush();
        if(std::strcmp(state->apps[state->current_app].id,"LAUNCHER")) return 1;
        std::puts("Boot -> launcher -> app -> launcher: PASS");
        return 0;
    }
}
