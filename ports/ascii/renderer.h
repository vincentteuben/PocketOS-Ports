#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <algorithm>
#include <cstdio>

namespace terminal_port {
// Unicode half blocks represent two vertical pixels without resampling.
inline const char* mono_cell(bool top, bool bottom) {
    return top ? (bottom ? "█" : "▀") : (bottom ? "▄" : " ");
}
inline bool mono_pixel(uint16_t rgb) {
    const unsigned r = ((rgb >> 11) & 31) * 255 / 31;
    const unsigned g = ((rgb >> 5) & 63) * 255 / 63;
    const unsigned b = (rgb & 31) * 255 / 31;
    return 299*r + 587*g + 114*b >= 128000;
}
inline void color(std::string& out, bool fg, uint16_t rgb) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "\033[%d;2;%u;%u;%um", fg ? 38 : 48,
                  ((rgb >> 11) & 31u)*255/31, ((rgb >> 5) & 63u)*255/63, (rgb & 31u)*255/31);
    out += buf;
}
class Display {
    int w_, h_;
    bool mono_;
    std::vector<uint8_t> mono_data_;
    std::vector<uint16_t> rgb_;
    bool changed_ = true;
    uint16_t get(int x, int y) const {
        if (y >= h_) return 0;
        const auto i = size_t(y)*w_+x;
        return mono_ ? ((mono_data_[i/8] >> (7-i%8)) & 1u) : rgb_[i];
    }
public:
    Display(int w, int h, bool mono): w_(w), h_(h), mono_(mono),
        mono_data_(mono ? (size_t(w)*h+7)/8 : 0), rgb_(mono ? 0 : size_t(w)*h) {}
    int columns() const { return w_; }
    int rows() const { return (h_+1)/2; }
    size_t native_bytes() const { return mono_ ? mono_data_.size() : rgb_.size()*sizeof(uint16_t); }
    void blit(int x,int y,int w,int h,const uint16_t* src,int stride) {
        if (!src || w<=0 || h<=0 || stride<w) return;
        // ABI coordinates and dimensions originate from the core's bounded framebuffer.
        const int x0=std::max(0,x), y0=std::max(0,y);
        const int x1=int(std::min<int64_t>(w_,int64_t(x)+w));
        const int y1=int(std::min<int64_t>(h_,int64_t(y)+h));
        for(int j=y0;j<y1;++j) for(int i=x0;i<x1;++i) {
            const auto v=src[(size_t(int64_t(j)-y))*stride+size_t(int64_t(i)-x)];
            const auto p=size_t(j)*w_+i;
            if(mono_) {
                const bool on=mono_pixel(v);
                if(get(i,j)!=on) { mono_data_[p/8]^=uint8_t(1u<<(7-p%8)); changed_=true; }
            } else if(rgb_[p]!=v) { rgb_[p]=v; changed_=true; }
        }
    }
    void invalidate() { changed_=true; }
    std::string frame() {
        if(!changed_) return {};
        changed_=false;
        std::string out="\033[H\033[0m";
        out.reserve(size_t(w_)*rows()*(mono_?3:40));
        for(int y=0;y<h_;y+=2) {
            if(mono_) out+="\033[37;40m";
            int last_fg=-1,last_bg=-1;
            for(int x=0;x<w_;++x) {
                const auto top=get(x,y), bottom=get(x,y+1);
                if(mono_) out+=mono_cell(top,bottom);
                else {
                    if(last_fg!=top) { color(out,true,top); last_fg=top; }
                    if(last_bg!=bottom) { color(out,false,bottom); last_bg=bottom; }
                    out+="▀";
                }
            }
            out+="\033[0m";
            if(y+2<h_) out+="\r\n";
        }
        return out;
    }
};
}
