#pragma once
#include "geometry.h"

namespace md {
class FrameAnalysis;
struct Frame{
private:
    friend class FrameAnalysis;
    FrameAnalysis* facts=nullptr;
    uint64_t observationEpoch{};
public:
    int w{},h{};
    std::vector<uint32_t> data;
    // Captures borrow a thread-local DIB until the next capture on that thread.
    std::span<const uint32_t> dib{};
    std::span<const uint32_t> pixels()const{return dib.empty()?std::span<const uint32_t>(data):dib;}
    Frame()=default;
    Frame(int width,int height);
    Rect rect()const{return {0,0,w,h};}
    static Frame load(const Path&);
    static Frame loadPinned(const winrt::file_handle&);
    static Result<Frame> capture(Rect);
    bool cinema(Rect view)const;
    bool film(Rect view)const;
    bool movie(Rect view)const;
    Rect plateInterior(Rect view,Rect band)const;
    bool whiteout(Rect view)const;
    bool hasAdvanceDiamond(Rect view,bool cinematic)const;
    Rect speechPanel(Rect view)const;
    Rect speechInkBounds(Rect panel)const;
    Rect dualBubble(Rect view)const;
    int strokeCount(Rect)const;
    unsigned pickupRows(Rect)const;
    void save(const Path&)const;
    using Hash=std::array<uint8_t,96*24>;
    Hash hash(Rect,bool text,bool outline=true,bool color=false,bool pill=false)const;
    Hash episodeHash(Rect)const;
    Hash narrationHash(Rect r)const{return hash(r,true,true,true);}
    static bool changed(const Hash&,const Hash&,bool text);
    static bool interiorChanged(const Hash&,const Hash&);
    static bool sceneCut(const Hash&,const Hash&,int percent);
};
}
