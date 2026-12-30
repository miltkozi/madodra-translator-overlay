#pragma once
#include "ui_snapshot.h"

namespace md {
struct SkillBanner {
    struct Reading {Str text;Rect box;Clock::time_point at;};
    std::optional<Reading> provisional;
    std::optional<Block> displayed;
    Clock::time_point confirmedAt{},expires{};
    bool restored=false;
    void remember(const Blocks&,Rect,bool ultimate=false,Clock::time_point now=Clock::now());
    bool needsConfirmation(Blocks&,Rect,Clock::time_point,bool ultimate=false);

    void detached(Clock::time_point now) {
        provisional.reset();
        if (displayed) expires = now + 1500ms;
    }

    bool restore(Blocks&, Rect, Clock::time_point, bool ultimate = false);
};

struct SkillWatch {
    std::array<Frame::Hash, skillAreas.size()> baseline{};
    bool seeded = false, emptyOnce = false;
    Clock::time_point next{};
    SkillBanner banner, ultimate;
    GuideLayout strip=GuideLayout::None;
    std::optional<Rect> titleGone;
    bool compact=false;
    bool changed(const Frame&,Rect,Clock::time_point,const UiSnapshot* visible=nullptr);
    Rect activePlate(const Frame&,Rect,Clock::time_point)const;
    Rect flashRegion(const Frame&,Rect,Clock::time_point)const;

    void started(Clock::time_point now) { next = now + 180ms; }
    Clock::time_point confirmationWake(Clock::time_point observed,Clock::time_point regular)const{
        return (banner.provisional || ultimate.provisional) && next>observed ? std::min(next,regular) : regular;
    }
    void absent(){banner.provisional.reset();ultimate.provisional.reset();}

    bool retryMissingTitle(const Blocks&,Rect);
    void remember(const Blocks&,Rect,Clock::time_point now=Clock::now());
    bool needsConfirmation(Blocks&,Rect,Clock::time_point);
    void restore(Blocks&, Rect, Clock::time_point);

    void detached(Clock::time_point now) {
        banner.detached(now);
        ultimate.detached(now);
    }
};

class UiAnchorObserver {
    friend class ScanState;
    CommandSelection command=CommandSelection::None;
    Clock::time_point commandSettle{};
    GuideLayout lastStrip=GuideLayout::None;
    Frame::Hash panelInk{};
    std::optional<Frame::Hash> interiorBefore;
public:
    SkillWatch skills;
    MapHud map{};
    Foreground front{};
    Clock::time_point noticeFadeUntil{};
    bool hudChanged=false,showingUi=false;
    Frame::Hash screen{};
    Rect panel{};
    bool dualPanel=false;
    UiObserver ui;
    UiChangeSet changes;
    std::optional<BannerPage> banner;
    bool interiorRefresh=false, holdingMenu=false;
    bool observePanel(const Frame&,Rect);
    void clear(){
        showingUi=holdingMenu=interiorRefresh=false;
        interiorBefore.reset();
        ui={};
        changes={};
    }
};
}
