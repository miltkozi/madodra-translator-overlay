#pragma once
#include "render.h"
#include "presentation.h"
#include "text_raster.h"

namespace md {
struct CaptionInk {
    UINT32 color=0xfff6f7fb;
    int span=0,margin=INT_MAX;
};
class RefreshLayer {
    friend bool drawCached(RefreshLayer&,const Frame&,const Blocks&,const Config&,Rect);
    friend bool refreshBackground(RefreshLayer&,const Frame&,Clock::time_point,Clock::time_point);
    struct Work {
        std::vector<Rect> current,bounds;
        std::vector<bool> dirty,included;
    } work;
    Damage damage{};
    bool valid=false;
    Blocks blocks;
    Config cfg;
    Rect view{};
    Clock::duration backoff{};
public:
    struct InkLine {
        Rect box;
        bool protectedInk=false;
        std::vector<uint32_t> glyphs; // linear offsets of visible glyph cores
    };
    struct Patch {
        Rect bounds,layout;
        std::vector<InkLine> lines;
        std::vector<UINT32> samples;
        CaptionInk ink;
    };
private:
    friend bool composeCaptions(Frame&,const Frame&,const Blocks&,const Config&,Rect,RefreshLayer&,bool);
    TextRaster textLayer;
    // The worker is the sole writer. A pending or presenting Reply holds
    // a const reference, during which optional refreshes are skipped.
    std::shared_ptr<Frame> composite;
    std::vector<Patch> patches;
    Clock::time_point lastRefresh{};
    Clock::duration budget=6ms;
    size_t cursor=0;
public:
    RefreshLayer()=default;
    RefreshLayer(RefreshLayer&&)=default;
    RefreshLayer& operator=(RefreshLayer&&)=default;
    const Frame* image()const{return composite.get();}
    // Valid only until the layer changes or is destroyed. Use copyText()
    // when pixels must survive a refresh, replacement or clear.
    RasterView text()const & noexcept{return textLayer.view();}
    RasterView text()const &&=delete;
    [[nodiscard]] Frame copyText()const;
    bool mappedText()const noexcept{return textLayer.mapped();}
    std::shared_ptr<const Frame> snapshot()const{return composite;}
    const std::vector<Patch>& regions()const{return patches;}
    Clock::time_point refreshedAt()const{return lastRefresh;}
    size_t nextPatch()const{return cursor;}
    void setBudget(Clock::duration value){budget=value;}
    bool ready()const{return valid && bool(composite);}
    Damage publication(uint64_t next){
        damage.revision=next;
        return damage;
    }
    void clear(){*this={};}
};
bool drawCached(RefreshLayer&,const Frame&,const Blocks&,const Config&,Rect={});
bool refreshBackground(RefreshLayer&,const Frame&,Clock::time_point,
                       Clock::time_point deadline=Clock::time_point::max());
}
