#pragma once
#ifdef _WIN32
#include <filesystem>
#endif
#include "geometry.h"

namespace md {
class FrameAnalysis;
void validateSize(int w,int h);
enum class PixelFormat { RGBA8888, BGRA8888, PBGRA8888 };
// Borrowed only for the duration of copyInto(). Strides are in bytes.
struct OwnedFrame;
struct FrameView {
    std::span<const uint8_t> bytes;
    int width,height;
    size_t rowStride,pixelStride=4;
    PixelFormat format=PixelFormat::RGBA8888;
    void copyInto(OwnedFrame&,std::optional<Rect> crop={})const;
    OwnedFrame copy(std::optional<Rect> crop={})const;
};
// Read-only interface for packed pixels. Only OwnedFrame can be published.
struct Frame {
private:
    friend class FrameAnalysis;
    friend struct BorrowedFrame;
    FrameAnalysis* facts=nullptr;
    std::weak_ptr<void> lifetime;
    uint64_t observationEpoch{};
protected:
    Frame()=default;
    Frame(const Frame&)=default;
    Frame(Frame&&) noexcept=default;
    Frame& operator=(const Frame&)=default;
    Frame& operator=(Frame&&) noexcept=default;
    ~Frame()=default;
public:
    int w{},h{};
    virtual std::span<const uint32_t> pixels()const=0;
    OwnedFrame clone()const;
    Rect content{};
    // Capture-coordinate evidence supplied only by hybrid mobile capture.
    // Desktop DIBs leave this empty regardless of their unused high byte.
    Rect hybridSubtitleMask{};
    Rect view()const{return content.w?content:viewport(w,h);}
    Rect rect()const{return {0,0,w,h};}
    bool cinema(Rect view,bool keyboard=true)const;
    bool film(Rect view,bool keyboard=true)const;
    bool movie(Rect view)const;
    Rect plateInterior(Rect view,Rect band)const;
    bool whiteout(Rect view)const;
    bool hasAdvanceDiamond(Rect view,bool cinematic)const;
    Rect speechPanel(Rect view,bool keyboard=true)const;
    Rect speechInkBounds(Rect panel)const;
    Rect dualBubble(Rect view,bool keyboard=true)const;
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

struct OwnedFrame final : Frame {
    std::vector<uint32_t> data;
    OwnedFrame()=default;
    OwnedFrame(int width,int height);
    std::span<const uint32_t> pixels()const override{return data;}
#ifdef _WIN32
    static OwnedFrame load(const std::filesystem::path&);
#endif
};

// A replay lease needs its source pixels to survive. A DIB lease additionally
// expires on the next capture attempt on this thread, even on another analyzer.
struct BorrowedFrame final : Frame {
private:
    friend class FrameAnalysis;
    std::span<const uint32_t> storage;
    const uint64_t* generation=nullptr;
    uint64_t stamp{};
    BorrowedFrame(int width,int height,std::span<const uint32_t> pixels,const uint64_t* dibEpoch=nullptr)
        :storage(pixels),generation(dibEpoch),stamp(dibEpoch?*dibEpoch:0){w=width;h=height;}
public:
    BorrowedFrame(const BorrowedFrame&)=delete;
    BorrowedFrame& operator=(const BorrowedFrame&)=delete;
    BorrowedFrame(BorrowedFrame&&) noexcept=default;
    BorrowedFrame& operator=(BorrowedFrame&&) noexcept=default;
    std::span<const uint32_t> pixels()const override{
        require(!generation || (!lifetime.expired() && *generation==stamp),"Expired desktop capture");
        return storage;
    }
};
}
