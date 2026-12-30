#pragma once
#ifdef _WIN32
#include <filesystem>
#endif
#include "geometry.h"

namespace md {
class FrameAnalysis;
void validateSize(int w,int h);
enum class PixelFormat { RGBA8888, BGRA8888, PBGRA8888 };
// Borrowed only for the duration of copy(). Strides are in bytes.
struct Frame;
struct FrameView {
    std::span<const uint8_t> bytes;
    int width,height;
    size_t rowStride,pixelStride=4;
    PixelFormat format=PixelFormat::RGBA8888;
    Frame copy(std::optional<Rect> crop={})const;
};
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
    Rect content{};
    // Capture-coordinate evidence supplied only by hybrid mobile capture.
    // Desktop DIBs leave this empty regardless of their unused high byte.
    Rect hybridSubtitleMask{};
    Rect view()const{return content.w?content:viewport(w,h);}
    Rect rect()const{return {0,0,w,h};}
#ifdef _WIN32
    static Frame load(const std::filesystem::path&);
    static Result<Frame> capture(Rect);
#endif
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
#ifdef _WIN32
    void save(const std::filesystem::path&)const;
#endif
    using Hash=std::array<uint8_t,96*24>;
    Hash hash(Rect,bool text,bool outline=true,bool color=false,bool pill=false,bool letterbox=false)const;
    Hash episodeHash(Rect)const;
    Hash narrationHash(Rect r)const{return hash(r,true,true,true);}
    static bool changed(const Hash&,const Hash&,bool text);
    static bool interiorChanged(const Hash&,const Hash&);
    static bool panelChanged(const Hash&,const Hash&);
    static bool sceneCut(const Hash&,const Hash&,int percent);
};
}
