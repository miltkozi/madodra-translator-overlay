#pragma once
#include <type_traits>
#include "route_policy.h"
#include "scan_scheduler.h"
#include "ui_anchor_observer.h"

namespace md {
class RefreshLayer;

struct FlashGate {
    bool paused = false;

    template <class Clear> bool suppress(bool white, Clear clear) {
        if (white && !paused) clear();
        paused = white;
        return paused;
    }
};

class ScanState {
    friend struct UiAttempt;
    PopupLifecycle popup;
    enum class RouteChange { Classified, MovieGap, Modal };
    bool transitionTo(ScanRoute,RouteChange,Clock::time_point,bool filmEnded=false);
public:
    using ManualTrigger=md::ManualTrigger;
    RoutePolicy routing;
    ScanRoute route=ScanRoute::Full;
    bool initialized=false;
    FlashGate flash;
    StoryTracker dialogue;
    UiAnchorObserver anchors;
    ScanScheduler scheduler;

    bool rejectMixedMenu(const Blocks&,Rect,Clock::time_point);
    bool canScanUi(const Frame&,Rect,Clock::time_point) const;
    void filterFadingNotice(Blocks&,Rect,Clock::time_point) const;
    bool selectRoute(SceneKind, bool provisional, bool manual,const Frame* live=nullptr,
                     Clock::time_point now=Clock::now(),bool filmEnded=false);
    bool observeUi(const Frame&, Rect, const Frame::Hash&, Clock::time_point, bool panelChange, bool& skipUi);
    bool scheduleRefresh(Clock::time_point, bool interrupted, bool retryNow = false);
    bool discontinuity(const Frame&, const Frame::Hash&, bool switched, UiPhase phase = UiPhase::displayed,
                       const UiObserver* candidate = nullptr,const UiChangeSet& request = {}) const;
    bool uiDue(Clock::time_point now) const;
    std::optional<Blocks> retireLabels();
    void clearUi();
    bool clearAfterScan(bool empty, Clock::time_point);
    template <class Clear> bool dismissForModal(SceneKind hud, Clock::time_point now, Clear clear) {
        if (route != ScanRoute::Dialogue || hud != SceneKind::MenuPopup) return false;
        transitionTo(ScanRoute::Full,RouteChange::Modal,now);
        clear();
        return true;
    }
#ifdef _WIN32
    bool acceptStory(const Result<void>&) const;
#endif
    void retirePopups();
    bool popupMiss(Clock::time_point now,const ScanTicket&);
    bool deferPopup(const Blocks&,Clock::time_point,const ScanTicket&,const Frame*);
    bool deferPopup(const Blocks& rows,Clock::time_point now,ManualTrigger trigger,const Frame* frame=nullptr){
        return deferPopup(rows,now,ticket(trigger,false),frame);
    }

    bool popupPending() const {return popup.pending();}
    bool popupRetried() const {return popup.retrying();}
    Clock::time_point popupAt() const {return popup.deadline();}
    ManualTrigger manualTrigger(Clock::time_point now)const{
        return scheduler.select(now,popup,anchors.showingUi,anchors.ui);
    }
    bool manualDue(Clock::time_point now)const{return manualTrigger(now)!=ManualTrigger::None;}
    ManualTrigger beginManual(Clock::time_point now){
        auto trigger=manualTrigger(now);
        if(trigger==ManualTrigger::Ordinary)scheduler.consume();
        return trigger;
    }
    ScanTicket ticket(ManualTrigger trigger,bool manual)const{
        return {trigger,trigger==ManualTrigger::Popup && popup.retrying(),manual,anchors.ui.arrivalGeneration()};
    }
#ifdef _WIN32
    std::shared_ptr<const OwnedFrame> refreshFrame(RefreshLayer& layer,const Frame& frame,bool storyMode,
                                              Clock::time_point now,Clock::time_point deadline)const;
#endif

    bool backgroundReady(bool storyMode)const{
        if(!dialogue.guides.empty())return true;
        return storyMode ? !dialogue.display.layer.empty() || dialogue.ready() : anchors.showingUi;
    }
    void reset(bool same = true) {
        dialogue.display.reset(same, Clock::now());
        auto ended = dialogue.display.storyEndedAt;
        *this = {};
        dialogue.display.storyEndedAt = ended;
    }
};

static_assert(!std::is_polymorphic_v<ScanState>);

// While a replacement is in flight, the visible layer still owns its baselines.
struct UiAttempt {
    const ScanTicket ticket;
    explicit UiAttempt(ScanTicket request={}) : ticket(request) {}
    UiObserver candidate;
    bool published = false;

    UiObserver& current(ScanState& state) { return published ? state.anchors.ui : candidate; }

    bool canPublish(const ScanState& state,const Blocks& found,const Blocks& translated)const{
        return !state.popupPending() || state.anchors.ui.coversArrival(found,&translated,ticket.capturedThrough) ||
               state.anchors.ui.remoteUpdate(found,&translated);
    }

    void commit(ScanState& state){commit(state,ticket.manual);}
    void commit(ScanState& state,const Blocks& found,const Blocks& rendered,Rect view,Clock::time_point now){
        // Compare all detected rows with the rendered subset when inheriting
        // arrivals. Keep their original indices for subsequent retirement.
        if(state.route==ScanRoute::Full || state.route==ScanRoute::Skills)current(state).published(found);
        commit(state,ticket.manual,rendered);
        if(state.route==ScanRoute::Skills)state.anchors.skills.remember(rendered,view,now);
    }
    void commit(ScanState& state,bool manual,std::span<const Block> rendered={}) {
        if(manual)state.scheduler.consume();
        if(!published){
            // An untimed publication check can discover a new arrival
            // before any analysis tick has scheduled its first read.
            if(!candidate.inheritArrival(state.anchors.ui,ticket.capturedThrough,rendered))state.popup.cancel();
            state.anchors.changes={};
            state.anchors.ui=std::move(candidate);
        }
        published = state.anchors.showingUi = true;
    }

    bool finish(ScanState& state, const Blocks& found, Clock::time_point now) {
        if (published){
            state.anchors.ui.retainTranslated(found);
            if(state.popupPending())state.popupMiss(now,ticket);
            else if(state.anchors.ui.hasArrival()){
                state.popup.schedule(now);
                state.scheduler.automatic.schedulePopupPending();
            }
        }
        else if(state.popupPending()){
            // A replacement can finish with only the old cached guides,
            // or without a render callback when every request failed.
            state.popupMiss(now,ticket);
            return true; // keep the previous presentation
        }else state.scheduler.automatic.scheduleEmptyFollowUp(now);
        return published;
    }
};
}
