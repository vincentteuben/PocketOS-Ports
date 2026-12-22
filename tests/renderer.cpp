#include "../ports/ascii/renderer.h"
#include <cassert>
#include <cstring>
using namespace terminal_port;
int main() {
    assert(!std::strcmp(mono_cell(false,false)," "));
    assert(!std::strcmp(mono_cell(true,false),"▀"));
    assert(!std::strcmp(mono_cell(false,true),"▄"));
    assert(!std::strcmp(mono_cell(true,true),"█"));
    assert(!mono_pixel(0) && mono_pixel(0xffff));
    Display m(128,64,true), c(240,135,false);
    assert(m.columns()==128&&m.rows()==32&&m.native_bytes()==1024);
    assert(c.columns()==240&&c.rows()==68&&c.native_bytes()==64800);
    Display test(4,2,true);
    const uint16_t p[]={0,65535,0,65535,123,0,0,65535,65535,123};
    test.blit(0,0,4,2,p,5);
    assert(test.frame().find(" ▀▄█")!=std::string::npos);
    test.blit(0,0,4,2,p,5); assert(test.frame().empty());
    uint16_t white=65535;
    test.blit(-1,0,2,1,p,2); assert(test.frame().find("▀▀▄█")!=std::string::npos);
    test.blit(4,2,1,1,&white,1); assert(test.frame().empty());
    test.blit(0,0,2,2,nullptr,2); assert(test.frame().empty());
    Display rgb(1,3,false);
    uint16_t pixels[]={0xf800,0x07e0,0x001f};
    rgb.blit(0,0,1,3,pixels,1);
    auto output=rgb.frame();
    assert(output.find("\033[38;2;255;0;0m\033[48;2;0;255;0m▀")!=std::string::npos);
    assert(output.find("\033[38;2;0;0;255m\033[48;2;0;0;0m▀")!=std::string::npos);
    assert(rgb.frame().empty());
    rgb.invalidate(); assert(!rgb.frame().empty());
    puts("Half-block renderer: PASS");
}
