#pragma once
#include "config.h"
#include "render.h"
#include "presentation.h"
#include "text_raster.h"

namespace md {
struct CaptionInk {
    UINT32 color=0xfff6f7fb;
    int span=0,margin=INT_MAX;
};
class RefreshLayer {
    friend bool drawCached(RefreshLayer&,const Frame&,const Blocks&,const Config&,Rect,std::span<const Block>);
    friend bool refreshBackground(RefreshLayer&,const Frame&,Clock::time_point,Clock::time_point);
    struct Work {
        std::vector<Rect> current,bounds,layouts;
        std::vector<bool> dirty,included;
    } work;
    Damage damage{};
    bool valid=false;
    Blocks blocks;
    Config cfg;
    Rect view{};
public:
    struct InkLine {
        Rect box;
        bool protectedInk=false;
        std::vector<uint32_t> glyphs; // linear offsets of visible glyph cores
    };
    // Geometry derived from OCR is stable until the next scan. Only the
    // backdrop inside this limit needs to be checked on a paint wake.
    struct LeadingLayout {
        Rect base;
        int rightLimit,pad;
        float em;
    };
    struct Patch {
        Rect bounds,layout;
        std::vector<InkLine> lines;
        std::vector<UINT32> samples;
        CaptionInk ink;
        std::optional<LeadingLayout> leading;
    };
private:
    friend bool composeCaptions(Frame&,const Frame&,const Blocks&,const Config&,Rect,RefreshLayer&,bool,
                                std::span<const Block>);
    TextRaster textLayer;
    // The scan thread is the sole writer and the sole issuer of read
    // leases. Dropped replies, replaced messages and completed displays
    // all release their lease through the same lifetime boundary.
    struct Surface {
        Frame pixels;
        std::atomic<unsigned> readers{};
        Surface(int width,int height):pixels(width,height){}
    };
    struct ReadLease {
        std::shared_ptr<Surface> surface;
        explicit ReadLease(const std::shared_ptr<Surface>& owner):surface(owner){
            surface->readers.fetch_add(1,std::memory_order_relaxed);
        }
        ReadLease(const ReadLease&)=delete;
        ~ReadLease(){surface->readers.fetch_sub(1,std::memory_order_release);}
    };
    std::shared_ptr<Surface> composite;
    std::vector<Patch> patches;
    Clock::time_point lastRefresh{},lastAttempt{};
    Clock::duration budget=refreshBudget;
    size_t cursor=0;
public:
    RefreshLayer()=default;
    RefreshLayer(RefreshLayer&&)=default;
    RefreshLayer& operator=(RefreshLayer&&)=default;
    const Frame* image()const{return composite?&composite->pixels:nullptr;}
    // Valid only until the layer changes or is destroyed. Use copyText()
    // when pixels must survive a refresh, replacement or clear.
    RasterView text()const & noexcept{return textLayer.view();}
    RasterView text()const &&=delete;
    [[nodiscard]] Frame copyText()const;
    bool mappedText()const noexcept{return textLayer.mapped();}
    std::shared_ptr<const Frame> snapshot()const{
        if(!composite)return {};
        return {std::make_shared<ReadLease>(composite),image()};
    }
    bool writable()const{
        return ready() && composite->readers.load(std::memory_order_acquire)==0;
    }
    const std::vector<Patch>& regions()const{return patches;}
    Clock::time_point refreshedAt()const{return lastRefresh;}
    Clock::time_point attemptedAt()const{return lastAttempt;}
    bool due(Clock::time_point now)const{
        return cfg.bgRefresh>0 && writable() && now-lastAttempt>=refreshInterval(cfg.bgRefresh);
    }
    bool beginAttempt(Clock::time_point now){
        if(!due(now))return false;
        lastAttempt=now;
        return true;
    }
    size_t nextPatch()const{return cursor;}
    void setBudget(Clock::duration value){budget=value;}
    bool ready()const{return valid && bool(composite);}
    Damage publication(uint64_t next){
        damage.revision=next;
        return damage;
    }
    void clear(){*this={};}
};
bool drawCached(RefreshLayer&,const Frame&,const Blocks&,const Config&,Rect={},std::span<const Block> obstacles={});
bool refreshBackground(RefreshLayer&,const Frame&,Clock::time_point,
                       Clock::time_point deadline=Clock::time_point::max());
}
