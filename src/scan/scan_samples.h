#pragma once
#include <bit>
#include "frame.h"

namespace md {
Frame::Hash speechSignature(const Frame&,Rect panel,Rect next,bool dual,const Frame::Hash& baseline);
bool washedOut(const Frame&,Rect view,Rect plate);
// A moving horizontal rule can contribute twelve edges by itself. Count
// the two axes separately so only text-like detail starts a settle timer.
inline std::pair<int,int> popupDetail(const Frame& f,Rect tile,std::array<uint8_t,144>* samples=nullptr){
    int horizontal=0,vertical=0,sum=0;
    int above[12]{};
    for(int y=0;y<12;++y){
        auto row=f.pixels().data()+size_t(tile.y+(2*y+1)*tile.h/24)*f.w+tile.x;
        int left=0;
        for(int x=0;x<12;++x){
            int l=luminance(row[(2*x+1)*tile.w/24]);
            if(samples)(*samples)[y*12+x]=uint8_t(l);
            horizontal+=x && abs(l-left)>62;
            vertical+=y && abs(l-above[x])>62;
            above[x]=left=l;
            sum+=l;
        }
    }
    return {2*std::min(horizontal,vertical),sum/144};
}

// Compare the locations of the edges, not just their number. A striped
// backdrop can keep the same total even when every other pixel changes.
inline uint64_t spatialInk(const Frame& f,Rect r){
    uint64_t mask=0;
    for(int y=0;y<8;++y){
        auto row=f.pixels().data()+size_t(r.y+(2*y+1)*r.h/16)*f.w+r.x;
        for(int x=0;x<8;++x)mask=(mask<<1) | (luminance(row[(2*x+1)*r.w/16])>=165);
    }
    return mask;
}

// Growth needs contrast on both axes and a mix of light and dark cells.
// A bright striped backdrop can have many crossings on just one axis.
inline uint64_t growthInk(const Frame& f,Rect r){
    if(popupDetail(f,r).first<24)return 0;
    auto mask=spatialInk(f,r);
    int lit=std::popcount(mask);
    return lit>=3 && lit<=61?mask:0;
}

inline bool samePanel(Rect a,Rect b,Rect v){
    if(!a.w || !b.w)return a==b;
    int center=v.x+v.w/2;
    return (a.x<center)==(b.x<center) && abs(a.x-b.x)<=v.w/32 &&
           abs(a.right()-b.right())<=v.w/32 && abs(a.y-b.y)<=v.h/40 && abs(a.h-b.h)<=v.h/40;
}
// Compare the shape independently of global exposure.
inline bool sameBackdrop(const auto& reference,const auto& current){
    int delta=0;
    for(size_t i=0;i<current.size();++i)delta+=int(current[i])-reference[i];
    delta/=int(current.size());
    int changed=0;
    for(size_t i=0;i<current.size();++i)
        changed+=abs(int(current[i])-reference[i]-delta)>=38;
    return changed<=int(current.size()/36);
}
inline int changedCells(const Frame::Hash& a, const Frame::Hash& b) {
    int count = 0;
    for (size_t i = 0; i < a.size(); ++i) count += std::abs(a[i] - b[i]) > 48;
    return count;
}
}
