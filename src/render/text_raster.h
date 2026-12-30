#pragma once
#include "frame.h"

namespace md {
// Borrowed, packed PBGRA. Copying this view never extends pixel lifetime.
// Reacquire it after any change to the raster, including endInitialRead().
struct RasterView {
    int w{},h{};
    std::span<const uint32_t> buffer{};
    std::span<const uint32_t> pixels()const noexcept{return buffer;}
};

struct TextSection;
// Only the rendering thread owns these pixels. The published composite
// has independent storage, so a later refit can update the text in place.
class TextRaster {
    friend class Canvas;
    std::unique_ptr<TextSection> section;
    OwnedFrame fallback;
    void recycle() noexcept;
public:
    TextRaster() noexcept;
    ~TextRaster();
    TextRaster(TextRaster&&) noexcept;
    TextRaster& operator=(TextRaster&&) noexcept;
    RasterView view()const & noexcept;
    RasterView view()const &&=delete;
    // Discard the temporary WIC read alias before retaining or editing text.
    void endInitialRead() noexcept;
    std::span<uint32_t> writable() noexcept;
    bool mapped()const noexcept{return bool(section);}
};

// Thread-local and scoped so comparisons exercise the production fallback
// without changing the application's settings or other render workers.
class ScopedWicReadback {
    static thread_local bool forced;
    bool previous;
public:
    explicit ScopedWicReadback(bool force=true) noexcept:previous(std::exchange(forced,force)){}
    ~ScopedWicReadback(){forced=previous;}
    ScopedWicReadback(const ScopedWicReadback&)=delete;
    ScopedWicReadback& operator=(const ScopedWicReadback&)=delete;
    static bool active() noexcept{return forced;}
};
}
