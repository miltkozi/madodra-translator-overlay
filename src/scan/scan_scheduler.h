#pragma once
#include <variant>
#include "config.h"
#include "ui_snapshot.h"

namespace md {
inline auto captureDeadline(Clock::time_point started,int poll){
    return started+std::chrono::milliseconds(poll);
}

// Extra captures for erasure never advance classification or OCR timers.
struct CaptureCadence {
    Clock::time_point analysisAt{};
    bool due(Clock::time_point now)const{return now>=analysisAt;}
    struct Pass {
        bool analyze;
        Clock::time_point deadline;
        bool canCapture(Clock::time_point start,Clock::duration reserve=refreshBudget)const{
            // Leave room for the capture and validation as well as one
            // indivisible paint. A due analysis always takes precedence.
            return analyze || start+2*reserve<deadline;
        }
    };
    Pass begin(Clock::time_point started,int poll,int mode){
        const bool analyze=due(started);
        if(analyze)analysisAt=captureDeadline(started,poll);
        return {analyze,std::min(analysisAt,started+refreshInterval(mode))};
    }
    Clock::time_point wake(Clock::time_point started,int mode,bool visible,Clock::time_point attempted={})const{
        if(!visible || mode<=0)return analysisAt;
        auto next=attempted+refreshInterval(mode);
        // When the presenter owns the buffer, wait one cycle instead of
        // repeatedly retrying an already expired deadline.
        auto cap=std::min(analysisAt,started+refreshInterval(mode));
        return next>started?std::min(cap,next):cap;
    }
};
static_assert(std::is_trivially_copyable_v<CaptureCadence>);

// Desktop confirms interior-only cuts against the original baseline. With
// no published label geometry, a scrolling list also counts as motion.
struct UiMotion {
    const Frame::Hash& before;
    const Frame::Hash& current;

    bool moved(bool watchScroll)const{
        return Frame::changed(before,current,false) ||
               (watchScroll && Frame::panelChanged(before,current));
    }
    bool interior()const{return Frame::interiorChanged(before,current);}
    bool confirmInterior(std::optional<Frame::Hash>& baseline)const{
        if(baseline){
            const bool confirmed=UiMotion{*baseline,current}.interior();
            baseline.reset();
            return confirmed;
        }
        if(interior())baseline=before;
        return false;
    }
};

class AutoScan {
    Clock::time_point changedAt{}, lastStarted{}, firstChange{};
    bool pending = false, verified = false, urgent = false;

public:
    static constexpr auto settle = 115ms;
    bool isPending()const{return pending;}
    bool isUrgent()const{return urgent;}
    bool reachedCap(Clock::time_point now)const{return pending && now-firstChange>=600ms;}
    bool quietFor(Clock::time_point now,Clock::duration delay)const{return pending && now-changedAt>=delay;}
    void reset(){*this={};}
    void cancel(){pending=false;}
    void schedulePopupPending(){pending=true;}
    void resetCooldown(){lastStarted={};}
    enum class Start { Consume, PreservePending };
    void start(Clock::time_point now,Start action=Start::Consume){
        if(action==Start::Consume)cancel();
        lastStarted=now;
    }
    void request(Clock::time_point t, bool immediate = false) {
        if (!pending) firstChange = t;
        changedAt = t;
        pending = true;
        verified = false;
        urgent = immediate;
    }

    void scheduleEmptyFollowUp(Clock::time_point t) {
        urgent = false;
        if (!verified) {
            firstChange = changedAt = t;
            pending = true;
            verified = true;
        }
    }

    std::optional<Clock::time_point> nextDue(Clock::duration minimumQuiet={}) const {
        if(!pending)return {};
        const auto quiet=changedAt+minimumQuiet;
        if(urgent)return quiet;
        auto deadline=std::min(changedAt+(verified?170ms:settle),firstChange+600ms);
        if(lastStarted!=Clock::time_point{})deadline=std::max(deadline,lastStarted+900ms);
        return std::max(quiet,deadline);
    }
    bool due(Clock::time_point t,Clock::duration minimumQuiet={}) const {
        auto deadline=nextDue(minimumQuiet);
        return deadline && t>=*deadline;
    }
};

enum class ManualTrigger : uint8_t { None, Ordinary, Popup };
// Frozen at capture time. OCR completion can cross a deadline.
struct ScanTicket {
    ManualTrigger trigger;
    bool retry;
    bool manual;
    uint64_t capturedThrough;
};

class PopupLifecycle {
    struct Idle {};
    struct Settling { Clock::time_point due; };
    struct RetryPending { Clock::time_point due; };
    using PopupPhase=std::variant<Idle,Settling,RetryPending>;
    static_assert(sizeof(PopupPhase)<=16);
    static_assert(std::is_trivially_copyable_v<PopupPhase>);
    static_assert(std::is_nothrow_move_constructible_v<PopupPhase>);
    PopupPhase phase{Idle{}};
public:
    bool pending()const{return !std::holds_alternative<Idle>(phase);}
    bool retrying()const{return std::holds_alternative<RetryPending>(phase);}
    Clock::time_point deadline()const{
        if(auto* p=std::get_if<Settling>(&phase))return p->due;
        if(auto* p=std::get_if<RetryPending>(&phase))return p->due;
        return {};
    }
    void cancel(){phase=Idle{};}
    void schedule(Clock::time_point now){
        if(!pending())phase=Settling{now+AutoScan::settle};
    }
    // The deadline batches work. Each arrival owns its own retry.
    bool miss(Clock::time_point now,UiObserver& visible,const ScanTicket& request){
        if(visible.retryArrivals(request.capturedThrough)){phase=RetryPending{now+170ms};return true;}
        cancel();
        return false;
    }
};

class ScanScheduler {
    bool consumed=false;
    Clock::time_point ordinaryAt{};
public:
    AutoScan automatic;
    Clock::time_point retry{};
    bool manualStarted()const{return consumed;}
    void consume(){consumed=true;}
    void rearm(){consumed=false;}
    void scheduleManual(Clock::time_point when){ordinaryAt=when;rearm();}
    ManualTrigger select(Clock::time_point now,const PopupLifecycle& popup,
                         bool showing,const UiObserver& ui)const{
        // Keep an independent ordinary deadline through settle, retry and
        // rejection. Only publication or an ordinary read consumes it.
        if(showing && popup.pending())return now>=popup.deadline()?ManualTrigger::Popup:ManualTrigger::None;
        if(!consumed && now>=ordinaryAt && (!showing || !ui.hasRejectedCard()))return ManualTrigger::Ordinary;
        return ManualTrigger::None;
    }
};
}
