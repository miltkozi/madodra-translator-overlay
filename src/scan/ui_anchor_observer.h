#pragma once
#include "ui_snapshot.h"

namespace md {
struct SkillBanner {
    std::optional<Block> displayed;
    Clock::time_point expires{};
    void remember(const Blocks&, Rect, bool ultimate = false);

    void detached(Clock::time_point now) {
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
    bool titleGone=false,compact=false;
    bool changed(const Frame&, Rect, Clock::time_point);

    void started(Clock::time_point now) { next = now + 180ms; }

    bool retryMissingTitle(const Blocks&,Rect);
    void remember(const Blocks&, Rect);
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
    UiSnapshot ui;
    std::optional<BannerPage> banner;
    bool interiorRefresh=false, holdingMenu=false;
    bool observePanel(const Frame&,Rect);
    void clear(){
        showingUi=holdingMenu=interiorRefresh=false;
        interiorBefore.reset();
        ui={};
    }
};
}
