#pragma once
#include "scene_router.h"
#include "banner_page.h"
#include "plate_projection.h"

namespace md {
// One instance per worker. A captured frame borrows both its DIB and the
// associated observations. Revalidation may overwrite the same DIB address.
class FrameAnalysis {
    // Replays can outlive this observation cache while their pixels survive.
    struct Lifetime {};
    std::shared_ptr<Lifetime> lifetime=std::make_shared<Lifetime>();
    LayoutProfile profile{};
    Rect safe{};
    uint64_t epoch=1;
    const uint32_t* buffer=nullptr;
    void attach(BorrowedFrame& f){
        f.facts=this;f.lifetime=lifetime;
        buffer=f.pixels().data();
        f.observationEpoch=epoch;
    }
    // An older view may still have live pixels, but must never read or
    // populate the current capture's slots, even if the DIB was reused.
    static FrameAnalysis* current(const Frame& f){
        auto* owner=f.facts;
        return owner && !f.lifetime.expired() && f.observationEpoch==owner->epoch && owner->buffer &&
               owner->buffer==f.pixels().data()?owner:nullptr;
    }
    template<class T> struct Slot {
        uint64_t stamp{};
        Rect view{};
        T value{};
        bool current(uint64_t e,Rect v)const{return stamp==e && view==v;}
    };
    Slot<MapHud> map;
    Slot<BannerPage> banner;
    struct Plate {
        uint64_t stamp{};
        Rect view{};
        int center{};
        Rect result{};
    };
    std::array<Plate,4> plates{};
    size_t nextPlate=0;
    PlateProjection projection;
public:
    Slot<GuideLayout> layout,keyboard;
    Slot<bool> movie,film,cinema,reward,gacha,transition,touchUltimate;
    Slot<Rect> speech,dual,subtitlePill;
    Slot<Foreground> front;
    Slot<CommandSelection> command;
    // A replay can evaluate several profiles on the same borrowed pixels.
    // Only facts that consume keycaps (directly or transitively) need two slots.
    Slot<bool> filmNoKeys,cinemaNoKeys,gachaNoKeys;
    Slot<Rect> speechNoKeys,dualNoKeys,subtitlePillNoKeys;
    Slot<Foreground> frontNoKeys;
    Slot<CommandSelection> commandNoKeys;
    Slot<unsigned> pickups;
    Slot<SceneKind> hud;

    FrameAnalysis()=default;
    FrameAnalysis(const FrameAnalysis&)=delete;
    FrameAnalysis& operator=(const FrameAnalysis&)=delete;
    uint64_t captureEpoch()const noexcept{return epoch;}
    void invalidate()noexcept{++epoch;buffer=nullptr;nextPlate=0;}
#ifdef _WIN32
    Result<BorrowedFrame> capture(Rect region);
#endif
    // Offline replays own their input pixels and explicitly start a new epoch.
    static LayoutProfile layoutFor(const Frame& f){
        auto owner=current(f);
        return owner?owner->profile:LayoutProfile::mixed();
    }
    static Rect safeArea(const Frame& f){
        auto owner=current(f);
        return owner && owner->safe.w?owner->safe:f.rect();
    }
    BorrowedFrame borrow(const OwnedFrame& source,LayoutProfile input={},Rect area={}){
        profile=input;
        safe=area;
        invalidate();
        BorrowedFrame f(source.w,source.h,source.pixels());
        f.content=source.content;
        f.hybridSubtitleMask=source.hybridSubtitleMask;
        attach(f);
        return f;
    }
    BorrowedFrame borrow(const OwnedFrame&&,LayoutProfile={},Rect={})=delete;
    template<class T,class Fn>
    static T get(const Frame& f,Rect view,Slot<T> FrameAnalysis::* field,Fn&& read){
        auto* owner=current(f);
        if(!owner)return read();
        auto& self=*owner;
        auto& slot=self.*field;
        if(!slot.current(self.epoch,view)){
            slot.value=read();
            slot.view=view;slot.stamp=self.epoch;
        }
        return slot.value;
    }
    // Large observations stay in place. Uncached frames use caller-local storage.
    static const MapHud& mapFor(const Frame&,Rect,std::optional<MapHud>&);
    static const BannerPage& bannerFor(const Frame&,Rect,std::optional<BannerPage>&);

    template<class Fn> static Rect plate(const Frame& frame,Rect view,Rect band,Fn&& read){
        int cy=band.y+band.h/2;
        auto* owner=current(frame);
        if(!owner){
            PlateProjection local(frame,view,cy);
            return read(local);
        }
        auto& self=*owner;
        for(const auto& entry:self.plates){
            if(entry.stamp!=self.epoch || entry.view!=view || entry.center!=cy)continue;
            auto r=entry.result;
            return r.w?Rect{r.x,band.y,r.w,band.h}:Rect{};
        }
        self.projection.measure(frame,view,cy);
        auto result=read(self.projection);
        self.plates[self.nextPlate++%self.plates.size()]={self.epoch,view,cy,result};
        return result;
    }
};
}
