#pragma once
#include "tests.h"
#include "refresh_layer.h"
#include "test_frames.h"
#include "scan_state.h"
#include "ui_ocr.h"

namespace md {
inline void fill8(OwnedFrame& f,Rect r,UINT32 color){
    for(int y=r.y;y<r.bottom();++y)
        std::fill_n(f.data.begin()+size_t(y)*f.w+r.x,r.w,color);
}
inline bool clear8(const auto& f,Rect r){
    auto pixels=f.pixels();
    for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
        if(pixels[size_t(y)*f.w+x])return false;
    return true;
}
inline Fixture scaled8(const Fixture& native,int width){
    return width==native->w?native:std::make_shared<const OwnedFrame>(scaled6(*native,width));
}
inline Frame::Hash screen8(const Frame& f){return f.hash(f.rect(),false);}
inline Blocks scaledRows8(Blocks rows,Rect from,Rect to){
    for(auto& b:rows){
        b.box=Roi::ratio(b.box,from).pixels(to);
        for(auto& r:b.lines)r=Roi::ratio(r,from).pixels(to);
    }
    return rows;
}

inline constexpr Roi acquire8{.177,.287,.219,.538},coin8{.33,.394,.216,.534};

struct Sweeps8 {
    struct Hover { Str model; Blocks initial,rows; size_t slot; };
    struct Source {
        Fixture owner;
        std::optional<size_t> player,mouse;
        std::vector<Hover> hovers;
    };
    std::map<Str,Source> sources;
    Source& add(const Str& id,Fixture owner);
    void run(TestSuite&)const;
};
void benchmarkRefresh(TestSuite&,TimedOcr&,const Str&);
}
