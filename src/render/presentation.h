#pragma once
#include "frame.h"

namespace md {
// The reply can outlive its originating cache. Keep damage by value.
struct Damage {
    uint64_t revision{}, baseline{};
    std::array<Rect,16> areas{};
    size_t count{};
    void add(Rect area) noexcept {
        if(!baseline)return;
        if(count==areas.size()){baseline=0;count=0;return;}
        areas[count++]=area;
    }
};
class PresentationHistory {
    HWND window{};
    Rect rect{};
    unsigned generation{};
    uint64_t revision{};
public:
    void invalidate() noexcept {revision=0;}
    size_t stage(std::span<uint32_t>,const Frame&,HWND,Rect,unsigned,const Damage&);
    void accepted(HWND wnd,Rect dest,unsigned id,uint64_t next) noexcept {
        window=wnd;rect=dest;generation=id;revision=next;
    }
};
void present(HWND,Rect,const Frame&,unsigned generation=0,const Damage& damage={});
bool compositeDisplayOver(OwnedFrame&) noexcept;
void invalidatePresentation() noexcept;
void releaseCaptureSurface() noexcept;
void releaseDisplaySurface() noexcept;
void releaseRenderScratch() noexcept;

class IdleRelease {
    std::optional<Clock::time_point> since;
    bool released=false;
public:
    static constexpr auto delay=5s;
    void active(){since.reset();released=false;}
    bool due(bool inactive,Clock::time_point now){
        if(!inactive){active();return false;}
        if(!since)since=now;
        if(released || now-*since<delay)return false;
        released=true;
        return true;
    }
};
}
