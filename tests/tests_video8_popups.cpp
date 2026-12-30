#include "translation.h"
#include "video8.h"

namespace md {
namespace {
using Trigger=ScanState::ManualTrigger;
// A single weak tile is insufficient. Two neighboring patches of moving
// detail must not qualify by alternating between similar edge counts.
bool acquireMotion(const Frame& source,const Blocks& initial){
    auto f=scaled6(source,320);
    auto blank=f;
    fill8(blank,acquire8.pixels(f.rect()),0xff433b37);
    auto rows=scaledRows8(initial,source.rect(),f.rect());
    UiObserver snapshot;
    UiChangeSet snapshotChange;
    auto check=[&](const Frame& frame){
        return !(snapshotChange=snapshot.observe(frame,screen8(frame),UiPhase::displayed)).stale && !snapshotChange.popupAppeared;
    };
    auto one=f;
    fill8(one,{57,90,51,36},0xff433b37);
    snapshot.begin(blank,screen8(blank),rows);
    for(int i=0;i<6;++i)if(!check(one))return false;
    auto moving=f;
    for(int y=54;y<126;++y)for(int x=57;x<108;++x)
        moving.data[size_t(y)*320+x]=f.data[size_t(y)*320+164-x];
    snapshot.begin(blank,screen8(blank),rows);
    for(int i=0;i<24;++i)if(!check(i%2?moving:f))return false;
    return true;
}

enum class CoinRetry {
    Complete, OmitBody, Moved, MovedOmitBody, MovedBeforePoll, Replaced,
    TitleOnly, JitterOmitBody, JitterComplete, MixedOmission, MixedJitter, MixedReplacement,
    QuantityTypoOnly, TitleTypoOnly, MovedQuantityOnly, MovedTypo, MovedCorrected, NewCard, DifferentSlot,
    FirstLine, MovedFirstLine, LastLine, SplitParagraph, SplitFailure, CorrectParagraph,
    StaleLineBoxes, MovedLineOnly, BoxOnlySplit
};

bool coinCompleteness(const Frame& source,const Frame& baseline,const Blocks& initial,const Blocks& rows,int width,CoinRetry mode,
                      const Path& scratch){
    OwnedFrame reduced,mask,moved;
    if(width!=source.w){
        reduced=scaled6(source,width);
        mask=reduced;
        fill8(mask,coin8.pixels(mask.rect()),0xffaaa9aa);
    }
    const auto& f=reduced.w?reduced:source;
    const auto& blank=mask.w?mask:baseline;
    auto controls=scaledRows8(initial,source.rect(),f.rect());
    auto found=scaledRows8(rows,source.rect(),f.rect());
    auto missing=[&](const Block& b){return width==640?b.ja==L"A-Qチップ":b.ja.contains(L"キオク");};
    Cache cache(scratch/L"coin-retry.json");
    for(auto& b:controls)b.ko=L"기존";
    for(auto& b:found){
        b.ko.clear();
        if(mode==CoinRetry::MovedCorrected && b.ja==L"所持数")b.ja=L"所持個数";
        if(mode==CoinRetry::BoxOnlySplit && missing(b)){
            b.ja=L"主にキオクを強化する時な\nどに使用します。";
            b.lines.clear();
        }
        if(!missing(b))cache.set(L"ui|"+b.ja,L"번역");
    }
    auto waiting=std::make_unique<ScanState>();
    auto& s=*waiting;
    s.route=ScanRoute::Full;
    s.anchors.showingUi=true;
    s.anchors.ui.begin(blank,screen8(blank),controls);
    s.anchors.ui.published(controls);
    auto t=Clock::time_point{}+1s;
    auto hash=screen8(f);
    if((s.anchors.changes=s.anchors.ui.observe(f,hash,UiPhase::displayed)).stale || !(s.anchors.changes=s.anchors.ui.observe(f,hash,UiPhase::displayed)).stale ||
       !s.anchors.changes.popupAppeared || s.scheduleRefresh(t,false))return false;
    int paints=0;
    bool quantityOnly=mode==CoinRetry::QuantityTypoOnly || mode==CoinRetry::MovedQuantityOnly;
    bool titleOnly=mode==CoinRetry::TitleOnly || mode==CoinRetry::TitleTypoOnly;
    bool mixedOmission=mode==CoinRetry::MixedOmission || mode==CoinRetry::MixedJitter;
    bool omit=mode==CoinRetry::OmitBody || mode==CoinRetry::MovedOmitBody || titleOnly || quantityOnly ||
              mode==CoinRetry::JitterOmitBody || mixedOmission;
    bool truncated=mode==CoinRetry::FirstLine || mode==CoinRetry::MovedFirstLine || mode==CoinRetry::LastLine ||
                   mode==CoinRetry::StaleLineBoxes || mode==CoinRetry::MovedLineOnly;
    bool split=mode==CoinRetry::SplitParagraph || mode==CoinRetry::SplitFailure || mode==CoinRetry::BoxOnlySplit;
    bool publish=!omit && mode!=CoinRetry::DifferentSlot && !truncated && mode!=CoinRetry::SplitFailure;
    bool stationary=mode==CoinRetry::FirstLine || mode==CoinRetry::Complete || mode==CoinRetry::OmitBody ||
                    mode==CoinRetry::QuantityTypoOnly || mode==CoinRetry::TitleTypoOnly;
    for(int pass=0;pass<2;++pass){
        auto now=t+115ms+pass*170ms;
        if(!s.uiDue(now))return false;
        s.scheduler.automatic.cancel();
        if(pass){
            if((omit || mode==CoinRetry::NewCard) && !std::erase_if(found,missing))return false;
            if(titleOnly && !std::erase_if(found,[](const Block& b){return b.ja==L"所持数";}))return false;
            if(quantityOnly && !std::erase_if(found,[](const Block& b){return b.ja==L"A-Qチップ";}))return false;
            auto area=coin8.pixels(f.rect());
            if(!stationary){
                // Move the real card, leaving the underlying menu fixed.
                moved=blank.clone();
                for(int y=area.y;y<area.bottom();++y){
                    auto i=size_t(y)*f.w+area.x;
                    auto dest=moved.data.data()+i-80;
                    std::copy_n(source.pixels().data()+i,area.w,dest);
                    if(mode==CoinRetry::NewCard || (mode==CoinRetry::MixedReplacement && y<area.y+area.h*4/5))
                        std::reverse(dest,dest+area.w);
                }
                hash=screen8(moved);
            }
            for(auto& b:found)if(inside(b.box,area)){
                bool quantity=b.ja==L"所持数" || b.ja==L"所持個数";
                bool jitter=mode==CoinRetry::JitterOmitBody || mode==CoinRetry::JitterComplete;
                bool jittered=(quantity && jitter) || (mode==CoinRetry::MixedJitter && !quantity);
                int dx=stationary?0:-80+(jittered?11:0);
                if(mode==CoinRetry::NewCard)dx+=quantity?96:-45;
                b.box.x+=dx;
                for(auto& line:b.lines)line.x+=dx;
                b.ko.clear();
                if(mode==CoinRetry::Replaced || mode==CoinRetry::NewCard ||
                   (mode==CoinRetry::MixedReplacement && !quantity))b.ja=L"別の"+b.ja;
                if((quantityOnly || mixedOmission || mode==CoinRetry::MovedTypo) && quantity)b.ja=L"所持個数";
                if(mode==CoinRetry::MovedCorrected && quantity)b.ja=L"所持数";
                if(mode==CoinRetry::TitleTypoOnly)b.ja=L"A-Qチッブ";
                if(mode==CoinRetry::DifferentSlot && missing(b)){
                    // A newly recognized row between paragraph and footer
                    // cannot satisfy the omitted paragraph at the old slot.
                    b.ja=L"追加情報";
                    b.box.y=b.box.bottom()+4;
                    b.box.h/=2;
                    b.lines={b.box};
                }
            }
            if(truncated || split || mode==CoinRetry::CorrectParagraph){
                auto body=std::ranges::find_if(found,missing);
                if(body==found.end())return false;
                if(mode==CoinRetry::CorrectParagraph){
                    body->ja=L"主にキオクを強化する時\nなどに使用します。";
                }else{
                    // The 2000x1125 reference has ink at y=793..818 and
                    // 837..861 inside the 86 px paragraph. Supply either
                    // half, or the same two readings as separate blocks.
                    auto second=*body;
                    body->box={701-(stationary?0:80),785,362,43};
                    if(mode==CoinRetry::MovedLineOnly)body->box={621,793,362,26};
                    if(mode!=CoinRetry::StaleLineBoxes)body->lines={body->box};
                    body->ja=L"主にキオクを強化する時な";
                    second.box={body->box.x,828,230,43};
                    second.lines={second.box};
                    second.ja=L"どに使用します。";
                    if(mode==CoinRetry::LastLine)*body=std::move(second);
                    else if(split)found.push_back(std::move(second));
                    if(mode==CoinRetry::MovedLineOnly && std::erase_if(found,[](const Block& b){
                        return b.ja==L"A-Qチップ" || b.ja==L"所持数";
                    })!=2)return false;
                }
            }
            if(mode!=CoinRetry::MovedBeforePoll)
                for(int poll=0;poll<3;++poll)s.anchors.changes=s.anchors.ui.observe(moved.w?moved:f,hash,UiPhase::displayed);
        }
        const auto& current=moved.w?moved:f;
        if(s.deferPopup(found,now,Trigger::Popup,&current))return false;
        UiAttempt request(s.ticket(Trigger::Popup,false));
        request.candidate.begin(current,hash,found,&s.anchors.ui);
        int callbacks=0;
        auto result=translateUi(found,cache,[&](const Str& text,const Cancel&){
            if(!pass || (mode==CoinRetry::SplitFailure && text==L"どに使用します。"))
                throw std::runtime_error("transient card translation failure");
            return Str(L"복구");
        },[]{return false;},[&](const Blocks& translated){
            ++callbacks;
            if(!request.canPublish(s,found,translated))return;
            ++paints;
            request.commit(s);
        },1,true);
        if(!request.finish(s,found,now) || !s.anchors.showingUi || callbacks!=1)return false;
        if(!pass && (result || paints || !s.popupRetried() || s.uiDue(now+169ms)))return false;
        if(pass && (result.has_value()!=(mode!=CoinRetry::SplitFailure) || request.published!=publish))return false;
    }
    return paints==int(publish) && !s.popupRetried() && !s.uiDue(t+1s);
}

enum class ManualHover { Held, Independent, Failed, Published };

bool manualHover(const Frame& blank,const Frame& card,const Blocks& controls,ManualHover scenario){
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    auto t=Clock::time_point{}+10s;
    bool skip=false;
    s.route=ScanRoute::Full;
    s.anchors.screen=screen8(blank);
    s.observeUi(blank,blank.rect(),s.anchors.screen,t,false,skip);
    s.anchors.ui.begin(blank,s.anchors.screen,controls);
    s.initialized=s.anchors.showingUi=true;

    s.scheduler.scheduleManual(t+(scenario==ManualHover::Independent?250ms:400ms));
    if(scenario==ManualHover::Held)s.scheduler.consume();
    auto poll=[&](const Frame& frame,auto at){
        auto hash=screen8(frame);
        bool visual=s.observeUi(frame,frame.rect(),hash,at,false,skip);
        bool hard=s.discontinuity(frame,hash,false);
        s.anchors.screen=hash;
        return !hard && (!visual || !s.scheduleRefresh(at,false));
    };
    if(!poll(card,t+30ms) || !poll(card,t+60ms) || s.popupAt()!=t+175ms ||
       s.manualDue(t+120ms) || !s.manualDue(t+175ms))return false;
    if(scenario==ManualHover::Failed || scenario==ManualHover::Published){
        if(s.manualTrigger(t+175ms)!=Trigger::Popup || s.beginManual(t+175ms)!=Trigger::Popup || s.scheduler.manualStarted())return false;
        s.scheduler.automatic.start(t+175ms);
        if(scenario==ManualHover::Published){
            UiAttempt request;
            request.commit(s,true);
            return !s.popupPending() && s.scheduler.manualStarted() && !s.manualDue(t+400ms);
        }
        // A guides-only read uses the popup's retry, not the +400 ms request.
        if(!s.deferPopup(controls,t+175ms,Trigger::Popup) || !s.popupRetried() || s.popupAt()!=t+345ms)return false;
        return poll(blank,t+205ms) && s.popupPending() && poll(blank,t+235ms) &&
               !s.popupPending() && !s.manualDue(t+345ms) && !s.manualDue(t+399ms) &&
               s.manualTrigger(t+400ms)==Trigger::Ordinary && s.beginManual(t+400ms)==Trigger::Ordinary &&
               !s.manualDue(t+401ms) && s.anchors.showingUi && s.anchors.holdingMenu;
    }
    return poll(blank,t+90ms) && s.popupPending() && poll(blank,t+120ms) &&
           !s.popupPending() && !s.manualDue(t+120ms) && !s.manualDue(t+175ms) &&
           s.manualDue(t+250ms)==(scenario==ManualHover::Independent) && s.anchors.showingUi && s.anchors.holdingMenu && !s.scheduler.automatic.isPending();
}

// Validate the completion guard separately from scheduling. An obsolete
// result must not spend the retry even if it arrives after the deadline.
bool staleOrdinaryResult(const ScanState& confirmed,const Frame& card,const Blocks& controls,
                         Clock::time_point t,bool empty,bool late){
    auto state=std::make_unique<ScanState>(confirmed);
    auto& s=*state;
    if(!s.deferPopup(controls,t+175ms,Trigger::Popup,&card))return false;
    auto finished=late?t+360ms:t+250ms;
    if(!s.deferPopup(empty?Blocks{}:controls,finished,Trigger::Ordinary,&card))return false;
    return s.popupRetried() && s.popupAt()==t+345ms && s.scheduler.automatic.isPending() && s.anchors.showingUi &&
           s.anchors.holdingMenu && s.anchors.ui.hasArrival() && s.manualTrigger(t+345ms)==Trigger::Popup;
}

enum class ManualSchedule { Settle, Retry, Withdraw, Exhaust };

bool coalescedManual(const ScanState& confirmed,const Frame& blank,const Frame& card,const Blocks& controls,
                     Blocks complete,Clock::time_point t,ManualSchedule scenario,ScanState* rejected=nullptr){
    auto state=std::make_unique<ScanState>(confirmed);
    auto& s=*state;

    s.scheduler.scheduleManual(t+(scenario==ManualSchedule::Settle?120ms:250ms));
    if(s.beginManual(t+120ms)!=Trigger::None || s.scheduler.manualStarted())return false;
    auto first=s.beginManual(t+175ms);
    if(first!=Trigger::Popup || s.scheduler.manualStarted())return false;
    s.scheduler.automatic.cancel();
    auto partial=complete;
    bool exhaust=scenario==ManualSchedule::Exhaust;
    if(exhaust){
        if(!std::erase_if(partial,[](const Block& b){return b.ja.contains(L"キオク");}))return false;
        for(auto& b:partial)b.ko=L"번역";
        // Recognition saw all three rows, but the translation callback
        // supplied only the cached title and quantity.
        if(s.deferPopup(complete,t+175ms,first,&card))return false;
        UiAttempt attempt(s.ticket(first,true));
        if(attempt.canPublish(s,complete,partial) || !attempt.finish(s,complete,t+175ms))return false;
    }else if(!s.deferPopup(controls,t+175ms,first,&card))return false;
    if(!s.popupRetried() || s.popupAt()!=t+345ms)return false;
    // Selection happens before the synchronous OCR call. No capture is
    // authorized by the ordinary deadline during either settle interval.
    if(s.beginManual(t+250ms)!=Trigger::None || s.scheduler.manualStarted() || !s.scheduler.automatic.isPending() ||
       !s.anchors.showingUi || !s.anchors.holdingMenu || !s.anchors.ui.hasArrival())return false;
    if(scenario==ManualSchedule::Withdraw){
        bool skip=false;
        auto hash=screen8(blank);
        for(auto at:{t+255ms,t+270ms}){
            s.observeUi(blank,blank.rect(),hash,at,false,skip);
            s.anchors.screen=hash;
            if(at==t+255ms && (!s.popupPending() || s.manualDue(at)))return false;
        }
        return !s.popupPending() && !s.popupRetried() && s.beginManual(t+270ms)==Trigger::Ordinary &&
               s.scheduler.manualStarted() && !s.manualDue(t+345ms) && s.anchors.showingUi && s.anchors.holdingMenu;
    }
    if(s.manualDue(t+344ms) || !s.popupRetried() || s.popupAt()!=t+345ms)return false;
    auto next=t+345ms;
    auto retry=s.beginManual(next);
    if(exhaust){
        if(retry!=Trigger::Popup || s.deferPopup(partial,next,retry,&card))return false;
        UiAttempt omitted(s.ticket(retry,true));
        if(omitted.canPublish(s,partial,partial) || !omitted.finish(s,partial,next) ||
           s.popupPending() || s.popupRetried() || s.scheduler.automatic.isPending())return false;
        if(rejected)*rejected=s;
        auto observe=[&](const Frame& f,Clock::time_point at){
            bool skip=false;
            auto hash=screen8(f);
            if(s.observeUi(f,f.rect(),hash,at,false,skip))s.scheduleRefresh(at,false);
            s.anchors.screen=hash;
        };
        observe(card,t+370ms);
        if(s.beginManual(t+370ms)!=Trigger::None || !s.anchors.showingUi || !s.anchors.holdingMenu)return false;
        observe(blank,t+400ms);
        if(s.manualDue(t+400ms))return false;
        observe(blank,t+430ms);
        if(s.beginManual(t+430ms)!=Trigger::Ordinary || s.manualDue(t+431ms))return false;
        // A fresh hover can now complete, even after the rejected one.
        observe(card,t+460ms);
        observe(card,t+490ms);
        next=t+605ms;
        if(s.manualDue(next-1ms))return false;
        retry=s.beginManual(next);
    }
    if(retry!=Trigger::Popup || s.deferPopup(complete,next,retry,&card))return false;
    s.scheduler.automatic.cancel();
    UiAttempt request(s.ticket(retry,true));
    request.candidate.begin(card,screen8(card),complete,&s.anchors.ui);
    for(auto& row:complete)if(row.ko.empty())row.ko=L"복구";
    if(!request.canPublish(s,complete,complete))return false;
    request.commit(s,true);
    return request.finish(s,complete,next) && s.scheduler.manualStarted() && !s.popupPending() &&
           !s.popupRetried() && !s.manualDue(next+1s);
}

bool replaceRejectedWithModal(ScanState& s,const Frame& modal,TimedOcr& engine,const Config& cfg,Clock::time_point now){
    if(!s.anchors.showingUi || !s.anchors.ui.hasRejectedCard() || s.manualDue(now))return false;
    auto view=viewport(modal.w,modal.h);
    auto hash=screen8(modal);
    bool skip=false;
    bool changed=s.anchors.observePanel(modal,modal.speechPanel(view));
    s.observeUi(modal,view,hash,now,changed,skip);
    bool hard=s.discontinuity(modal,hash,false);
    bool newModal=s.anchors.ui.snapshot().newModal(modal);
    if(!hard || !newModal || !s.scheduleRefresh(now,hard,newModal) || s.anchors.ui.hasRejectedCard())return false;
    // Worker::clear(false) retires the old snapshot after scheduling the new one.
    s.clearUi();
    s.anchors.screen=hash;
    if(s.anchors.showingUi || s.anchors.holdingMenu || s.anchors.ui.snapshot().tracksLabels() || s.anchors.ui.hasArrival() || s.anchors.ui.hasRejectedCard() ||
       s.popupPending() || s.popupRetried() || !s.scheduler.automatic.due(now))return false;
    auto trigger=s.beginManual(now);
    if(trigger!=Trigger::Ordinary || s.manualDue(now))return false;
    s.scheduler.automatic.cancel();
    auto found=engine.scan(modal,view,storyLayout(cfg,modal,view),true).value();
    if(s.deferPopup(found,now,trigger,&modal) || std::ranges::find(found,L"敵情報",&Block::ja)==found.end() ||
       std::ranges::find(found,L"弱点属性",&Block::ja)==found.end())return false;
    UiAttempt request;
    request.candidate.begin(modal,hash,found,&s.anchors.ui);
    for(auto& row:found)if(row.ko.empty())row.ko=L"번역";
    if(!request.canPublish(s,found,found))return false;
    request.commit(s,true);
    s.anchors.ui.published(found);
    return request.finish(s,found,now) && s.anchors.showingUi && s.anchors.ui.snapshot().tracksLabels() &&
           !s.anchors.ui.snapshot().newModal(modal) && !s.anchors.ui.hasRejectedCard() && !s.manualDue(now+1s);
}

bool shiftedHover(const ScanState& confirmed,const Frame& source,const Frame& background,
                  const Blocks& controls,Clock::time_point t,int dx,int dy,bool withdraw){
    auto state=std::make_unique<ScanState>(confirmed);
    auto& s=*state;
    if(!s.deferPopup(controls,t+175ms,Trigger::Popup) || !s.deferPopup(controls,t+345ms,Trigger::Popup))return false;
    auto poll=[&](const Frame& frame){return (s.anchors.changes=s.anchors.ui.observe(frame,screen8(frame),UiPhase::displayed)).stale;};
    if(withdraw && (poll(background) || poll(background)))return false;
    auto moved=background.clone();
    auto area=acquire8.pixels(source.rect());
    for(int y=area.y;y<area.bottom();++y)
        std::copy_n(source.pixels().data()+size_t(y)*source.w+area.x,area.w,
                    moved.data.data()+size_t(y+dy)*moved.w+area.x+dx);
    return !poll(moved) && poll(moved) && s.anchors.changes.popupAppeared &&
           !s.scheduleRefresh(t+1s,false) && !s.popupRetried() && s.uiDue(t+1115ms);
}
}

void TestSuite::video8Popup(Sweeps8& sweeps,TimedOcr& engine,const Str& model,const Str& id,const Frame& f,const Blocks& rows){
    const auto folder=dir/L"v8_refs";
    const auto v=viewport(f.w,f.h);
    auto t=Clock::time_point{}+10s;
    auto verify=[&](bool ok,Str label){test(ok,L"V8 "+model+L" "+id+L" "+label);};
    auto find=[&](const Str& s)->const Block*{
        auto it=std::ranges::find(rows,s,&Block::ja);
        return it==rows.end()?nullptr:&*it;
    };
    auto contains=[&](std::wstring_view s){
        return std::ranges::any_of(rows,[&](const Block& b){return b.ja.contains(s);});
    };
    // The archive has only the settled frame. Mask the arriving panel
    // to reconstruct the baseline, retaining real guides and scenery.
    bool reveal=id.starts_with(L"20_"),coin=id.contains(L"coin");
    auto area=(reveal?Roi{0,.774,.34,.157}:coin?coin8:acquire8).pixels(v);
    auto before=f.clone();
    fill8(before,area,coin?0xffaaa9aa:reveal?0xffb885ae:0xff433b37);
    auto initial=rows;
    auto removed=std::erase_if(initial,[&](const Block& b){return inside(b.box,area);});
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    s.route=ScanRoute::Full;
    s.anchors.screen=screen8(before);
    bool skip=false;
    s.observeUi(before,v,s.anchors.screen,t,false,skip);
    s.anchors.ui.begin(before,s.anchors.screen,initial);
    s.initialized=s.anchors.showingUi=true;
    s.scheduler.automatic.start(t,AutoScan::Start::PreservePending);
    auto hash=screen8(f);
    bool inFlight=(s.anchors.changes=s.anchors.ui.observe(f,hash,UiPhase::autoRequest)).stale;
    bool first=s.observeUi(f,v,hash,t+30ms,false,skip);
    s.anchors.screen=hash;
    bool second=s.observeUi(f,v,hash,t+60ms,false,skip);
    bool cut=s.discontinuity(f,hash,false);
    verify(removed && !initial.empty() && !inFlight && !first && second && s.anchors.changes.popupAppeared &&
           !cut && !s.scheduleRefresh(t+60ms,cut) && s.uiDue(t+200ms) && s.anchors.showingUi,L"settled in-place refresh");
    if(!reveal){
        auto copyState=std::make_unique<ScanState>(s);
        auto& retry=*copyState;
        auto vacant=screen8(before);
        bool quiet=retry.deferPopup(initial,t+175ms,Trigger::Popup) && retry.uiDue(t+345ms) &&
                   retry.deferPopup(initial,t+345ms,Trigger::Popup) && retry.anchors.showingUi && !retry.uiDue(t+1s);
        for(int i=0;i<5;++i)quiet&=!(retry.anchors.changes=retry.anchors.ui.observe(f,hash,UiPhase::displayed)).stale;
        // A single dropped frame is not a confirmed withdrawal.
        quiet&=!(retry.anchors.changes=retry.anchors.ui.observe(before,vacant,UiPhase::displayed)).stale;
        for(int i=0;i<3;++i)quiet&=!(retry.anchors.changes=retry.anchors.ui.observe(f,hash,UiPhase::displayed)).stale;
        for(int i=0;i<2;++i)quiet&=!(retry.anchors.changes=retry.anchors.ui.observe(before,vacant,UiPhase::displayed)).stale;
        verify(quiet && !(retry.anchors.changes=retry.anchors.ui.observe(f,hash,UiPhase::displayed)).stale &&
               (retry.anchors.changes=retry.anchors.ui.observe(f,hash,UiPhase::displayed)).stale && retry.anchors.changes.popupAppeared &&
               !retry.scheduleRefresh(t+1s,false) && retry.uiDue(t+1115ms) &&
               !retry.popupRetried() && !retry.deferPopup(rows,t+1115ms,Trigger::Popup),
               L"P1-1 rejected card stays quiet until withdrawal then rearms on identical hover");
    }
    if(!reveal){
        sweeps.sources.at(id).hovers.push_back({model,initial,rows,reserveChecks(7)});
        verify(staleOrdinaryResult(s,f,initial,t,false,false),L"R8 P2-4 stale guides-only result preserves retry");
        verify(staleOrdinaryResult(s,f,initial,t,true,false),L"R8 P2-4 stale empty result preserves held layer");
        verify(staleOrdinaryResult(s,f,initial,t,false,true),L"R8 P2-4 stale late result cannot consume popup deadline");
        verify(coalescedManual(s,before,f,initial,rows,t,ManualSchedule::Settle),
               L"R9 P2-1 ordinary deadline during initial settle waits for the popup");
        verify(coalescedManual(s,before,f,initial,rows,t,ManualSchedule::Retry),
               L"R9 P2-1 no OCR at 250 ms and one successful 345 ms retry serves both requests");
        verify(coalescedManual(s,before,f,initial,rows,t,ManualSchedule::Withdraw),
               L"R9 P2-1 withdrawal at 270 ms releases the overdue ordinary request immediately");
        verify(manualHover(before,f,initial,ManualHover::Held),L"R6 P2-4 withdrawn manual popup does not scan at 120 ms");
        verify(manualHover(before,f,initial,ManualHover::Independent),L"R6 P2-4 independent manual deadline survives cancellation");
        verify(manualHover(before,f,initial,ManualHover::Failed),
               L"R7 P2-4 guides-only popup at 175 ms preserves independent 400 ms request");
        verify(manualHover(before,f,initial,ManualHover::Published),
               L"R7 P2-4 published manual replacement consumes the outstanding request");
    }
    if(coin){
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::FirstLine,scratch),
               L"R10 P1-A first line alone cannot replace a two-line paragraph");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::MovedFirstLine,scratch),
               L"R10 P1-A first line alone after an 80 px move is incomplete");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::LastLine,scratch),
               L"R10 P1-A second line alone cannot satisfy the missing first band");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::SplitParagraph,scratch),
               L"R10 P1-A two translated single-line blocks cover the original paragraph");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::SplitFailure,scratch),
               L"R10 P1-A split paragraph still needs both translations");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::StaleLineBoxes,scratch),
               L"R10 P1-A stale line coordinates outside a shortened box do not count");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::MovedLineOnly,scratch),
               L"R10 P1-A lone moved 26 px line registers without title or quantity");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::BoxOnlySplit,scratch),
               L"R10 P1-A explicit line breaks recover split rows without source rectangles");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::CorrectParagraph,scratch),
               L"R10 P1-A corrected full paragraph in registered slot publishes");
        auto rejected=std::make_unique<ScanState>();
        verify(coalescedManual(s,before,f,initial,rows,t,ManualSchedule::Exhaust,rejected.get()),
               L"R10 P1-B no third scan at 370 ms after exhaustion, withdrawal and re-hover recover");
        // Fork directly from the rejected +345 ms state, before any vacant poll.
        auto hidden=std::make_unique<ScanState>(*rejected);
        hidden->anchors.showingUi=false;
        verify(hidden->anchors.ui.hasRejectedCard() && hidden->manualTrigger(t+370ms)==Trigger::Ordinary,
               L"R11 hidden snapshot rejection cannot suppress an ordinary scan");
        hidden->clearUi();
        verify(!hidden->anchors.ui.hasRejectedCard() && !hidden->anchors.ui.hasArrival() && !hidden->anchors.ui.snapshot().tracksLabels() &&
               !hidden->anchors.holdingMenu && hidden->manualDue(t+370ms),
               L"R11 clearing a rejected snapshot retires its probes and keeps the ordinary deadline");
        auto pending=std::make_unique<ScanState>(s);
        pending->scheduler.scheduleManual(t+250ms);
        bool retryArmed=pending->deferPopup(initial,t+175ms,Trigger::Popup,&f) && pending->popupRetried();
        pending->clearUi();
        verify(retryArmed && !pending->popupPending() && !pending->popupRetried() && !pending->scheduler.automatic.isPending() &&
               !pending->anchors.ui.hasArrival() && !pending->anchors.changes.popupAppeared && !pending->manualDue(t+249ms) &&
               pending->manualTrigger(t+250ms)==Trigger::Ordinary,
               L"R11 clearing a pending retry cancels only its popup work");
        auto enemy=folder/L"11_enemy_info_boxwitch.jpg";
        if(hasFixture(enemy))verify(replaceRejectedWithModal(*rejected,*fixtureFrame(enemy),engine,cfg,t+370ms),
               L"R11 rejected coin at 345 ms switches directly to enemy modal OCR and publication at 370 ms");
        verify(coinCompleteness(f,before,initial,rows,320,CoinRetry::Complete,scratch),L"R5 P1-2 boundary paragraph at 320x180");
        verify(coinCompleteness(f,before,initial,rows,640,CoinRetry::Complete,scratch),L"R5 P1-2 neighboring title at 640x360");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::OmitBody,scratch),L"R5 P1-2 retry cannot omit outstanding paragraph");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::Moved,scratch),L"R6 P1-2 complete coin card moved 80 px left publishes on retry");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::MovedOmitBody,scratch),
               L"R7 P1-2 missing paragraph still blocks a coin retry moved 80 px left");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::MovedBeforePoll,scratch),
               L"R6 P1-2 coherent geometry recovers movement between polls");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::TitleOnly,scratch),
               L"R8 P1-2 shifted cached title cannot replace missing body and quantity");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::JitterOmitBody,scratch),
               L"R8 P1-2 shifted quantity jitter +11 cannot discard missing body");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::JitterComplete,scratch),
               L"R8 P1-2 complete shifted card with quantity jitter +11 publishes");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::MixedOmission,scratch),
               L"R8 P1-2 single shared anchor and aligned pixels preserve omitted paragraph");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::MixedJitter,scratch),
               L"R8 P1-2 visual registration tolerates +11 jitter on the only shared anchor");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::MixedReplacement,scratch),
               L"R8 P1-2 genuinely changed card with common quantity label publishes");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::Replaced,scratch),L"R6 P1-2 complete retranscription of a moved card");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::QuantityTypoOnly,scratch),
               L"R9 P1-1 stationary quantity typo without exact anchors keeps omitted rows");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::TitleTypoOnly,scratch),
               L"R9 P1-1 stationary title typo without exact anchors keeps omitted rows");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::MovedQuantityOnly,scratch),
               L"R9 P1-1 shifted quantity typo alone cannot replace the card");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::MovedTypo,scratch),
               L"R9 P1-2 shifted complete card updates quantity slot from 所持数 to 所持個数");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::MovedCorrected,scratch),
               L"R9 P1-2 shifted complete card updates quantity slot from 所持個数 to 所持数");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::DifferentSlot,scratch),
               L"R9 P1-2 a new third slot cannot fill the omitted paragraph");
        verify(coinCompleteness(f,before,initial,rows,f.w,CoinRetry::NewCard,scratch),
               L"R9 P1-2 different artwork and two new slots retire the previous three");
    }
    if(!coin && !reveal){
        verify(acquireMotion(f,initial),L"R5 P2-3 isolated tile and moving pair stay quiet");
        UiObserver disk;
        UiChangeSet diskChange;
        disk.begin(before,screen8(before),initial);
        bool ignored=true;
        for(int cx:{520,521,521}){
            auto moving=before;
            for(int y=492;y<=652;++y)for(int x=cx-80;x<=cx+80;++x)
                if((x-cx)*(x-cx)+(y-572)*(y-572)<=80*80)moving.data[size_t(y)*moving.w+x]=0xff919191;
            ignored&=!(diskChange=disk.observe(moving,screen8(moving),UiPhase::displayed)).stale && !diskChange.popupAppeared;
        }
        verify(ignored,L"R6 P2-3 solid radius 80 disk at x520 to x521 is not lettering");
        auto shifted=before;
        for(int y=342;y<802;++y)for(int x=450;x<490;++x)
            shifted.data[size_t(y)*f.w+x]+=0x323232;
        auto rejected=std::make_unique<ScanState>(s);
        auto& hover=*rejected;
        bool held=hover.deferPopup(initial,t+175ms,Trigger::Popup) && hover.deferPopup(initial,t+345ms,Trigger::Popup);
        auto quiet=[&](const Frame& frame){
            return !(hover.anchors.changes=hover.anchors.ui.observe(frame,screen8(frame),UiPhase::displayed)).stale;
        };
        held&=quiet(shifted) && quiet(f) && quiet(f) && quiet(f);
        verify(held,L"R5 P1-1 one changed-vacancy frame cannot rearm");
        auto blink=std::make_unique<ScanState>(s);
        bool coincident=blink->deferPopup(initial,t+175ms,Trigger::Popup) &&
            !(blink->anchors.changes=blink->anchors.ui.observe(shifted,screen8(shifted),UiPhase::displayed)).stale &&
            blink->deferPopup(initial,t+345ms,Trigger::Popup);
        for(int poll=0;poll<3;++poll)coincident&=!(blink->anchors.changes=blink->anchors.ui.observe(f,hash,UiPhase::displayed)).stale;
        verify(coincident,L"R5 P1-1 rejection during one blank retains the last confirmed card");
        verify(quiet(shifted) && quiet(shifted) && quiet(f) &&
               (hover.anchors.changes=hover.anchors.ui.observe(f,hash,UiPhase::displayed)).stale && hover.anchors.changes.popupAppeared &&
               !hover.scheduleRefresh(t+1s,false) && hover.uiDue(t+1115ms),
               L"R5 P1-1 +50 vertical band on withdrawal rearms identical acquire");
        auto graphic=before;
        for(int y=510;y<635;++y)for(int x=450;x<580;++x)
            graphic.data[size_t(y)*f.w+x]+=0x505050;
        auto retry=std::make_unique<ScanState>(s);
        auto steady=[&](const Frame& frame){
            return !(retry->anchors.changes=retry->anchors.ui.observe(frame,screen8(frame),UiPhase::displayed)).stale;
        };
        bool suppressed=retry->deferPopup(initial,t+175ms,Trigger::Popup) && retry->deferPopup(initial,t+345ms,Trigger::Popup) &&
                        steady(graphic) && steady(f) && steady(f) && steady(f);
        verify(suppressed && steady(graphic) && steady(graphic) && steady(f) &&
               (retry->anchors.changes=retry->anchors.ui.observe(f,hash,UiPhase::displayed)).stale && retry->anchors.changes.popupAppeared &&
               !retry->scheduleRefresh(t+1s,false) && retry->uiDue(t+1115ms),
               L"R6 P1-1 unrelated +80 rectangle loses original strokes and rearms");
        // Texture with more edges than the original card must
        // not impose an impossible positive edge-gain threshold.
        auto textured=before;
        for(int y=342;y<802;++y)for(int x=360;x<680;++x)
            if((x/72+y/72)%2)textured.data[size_t(y)*f.w+x]+=0x505050;
        *retry=s;
        bool rehover=retry->deferPopup(initial,t+175ms,Trigger::Popup) && retry->deferPopup(initial,t+345ms,Trigger::Popup) &&
                     steady(textured) && steady(textured) && steady(f) &&
                     (retry->anchors.changes=retry->anchors.ui.observe(f,hash,UiPhase::displayed)).stale && retry->anchors.changes.popupAppeared;
        if(!rehover){
            const auto& ui=retry->anchors.ui;
            logLine(std::format(L"Acquire {} growth={} popup={} rejected={} changed={}",
                                model,retry->anchors.changes.growth,retry->anchors.changes.popupAppeared,
                                ui.hasRejectedCard(),!retry->anchors.changes.changedLabels.empty()));
            for(const auto& b:initial)logLine(std::format(L"Control [{},{},{},{}] {}",
                                                          b.box.x,b.box.y,b.box.w,b.box.h,b.ja));
        }
        verify(rehover,L"R6 P1-1 re-hover survives a denser vacant texture");
        verify(shiftedHover(s,f,before,initial,t,-80,0,false),
               L"R7 P1-1 rejected acquire moves 80 px left without a blank frame");
        verify(shiftedHover(s,f,textured,initial,t,-2,0,true),
               L"R7 P1-1 dense withdrawal then 2 px left acquire");
        verify(shiftedHover(s,f,textured,initial,t,-80,0,true),
               L"R7 P1-1 large movement also reacquires after dense withdrawal");
        bool jitter=true;
        for(int dy=-4;dy<=4;++dy)for(int dx=-4;dx<=4;++dx)
            jitter&=shiftedHover(s,f,textured,initial,t,dx,dy,true);
        verify(jitter,L"R7 P1-1 dense withdrawal all 81 small displacement vectors");
        auto dim=before;
        for(int y=0;y<270;++y)for(int x=0;x<dim.w;++x){
            auto& pixel=dim.data[size_t(y)*dim.w+x];
            UINT32 out=0xff000000;
            for(int k:{0,8,16})out|=UINT32(std::max(0,int(pixel>>k&255)-65))<<k;
            pixel=out;
        }
        UiObserver concurrent;
        UiChangeSet concurrentChange;
        concurrent.begin(dim,screen8(dim),initial);
        verify(Frame::sceneCut(screen8(dim),hash,25) &&
               !(concurrentChange=concurrent.observe(f,hash,UiPhase::displayed)).stale &&
               (concurrentChange=concurrent.observe(f,hash,UiPhase::displayed)).stale && concurrentChange.popupAppeared &&
               !concurrent.coversArrival(initial) && concurrent.coversArrival(rows),
               L"P1-A acquire card simultaneous with upper 270-row pan");
        concurrent.begin(dim,screen8(dim),initial);
        verify(!(concurrentChange=concurrent.observe(before,screen8(before),UiPhase::displayed)).stale &&
               !(concurrentChange=concurrent.observe(before,screen8(before),UiPhase::displayed)).stale,
               L"P1-A upper pan alone stays quiet");
    }
    if(coin || reveal){
        auto pendingScan=std::make_unique<ScanState>(s);
        auto& waiting=*pendingScan;
        Cache cache(scratch/L"v8-arrival.json");
        for(const auto& b:initial)cache.set(L"ui|"+b.ja,L"가이드");
        if(coin){
            cache.set(L"ui|A-Qチップ",L"A-Q 칩");
            cache.set(L"ui|所持数",L"보유 수");
        }
        auto body=[](const Block& b){return b.ja.contains(L"キオク");};
        int paints=0;
        bool held=!coin || (find(L"A-Qチップ") && find(L"所持数") &&
                            std::ranges::any_of(rows,body));
        for(int attempt=0;attempt<2;++attempt){
            auto at=t+175ms+attempt*170ms;
            Blocks found=rows;
            for(auto& b:found)b.ko.clear();
            held&=waiting.uiDue(at);
            waiting.scheduler.automatic.cancel();
            held&=!waiting.deferPopup(found,at,Trigger::Popup) && waiting.popupAt()!=Clock::time_point{};
            UiAttempt request(waiting.ticket(Trigger::Popup,false));
            request.candidate.begin(f,hash,found,&waiting.anchors.ui);
            int callbacks=0;
            auto translated=translateUi(found,cache,[&](const Str& source,const Cancel&){
                if(!attempt && (!coin || source.contains(L"キオク")))
                    throw std::runtime_error("transient translation failure");
                return Str(coin?L"주로 키오쿠를 강화할 때 사용합니다.":L"마도카");
            },[]{return false;},[&](const Blocks& translatedRows){
                ++callbacks;
                if(coin){
                    held&=std::ranges::find(translatedRows,L"A-Qチップ",&Block::ja)!=translatedRows.end() &&
                          std::ranges::find(translatedRows,L"所持数",&Block::ja)!=translatedRows.end() &&
                          std::ranges::any_of(translatedRows,body)==(attempt!=0);
                }
                if(!request.canPublish(waiting,found,translatedRows))return;
                ++paints;
                request.commit(waiting);
            },1,true);
            held&=request.finish(waiting,found,at) && waiting.anchors.showingUi && callbacks==1;
            if(!attempt)held&=!translated && !paints && !request.published && waiting.popupRetried() &&
                !waiting.uiDue(at+169ms) && (waiting.anchors.changes=waiting.anchors.ui.observe(f,hash,UiPhase::displayed)).stale && waiting.anchors.changes.popupAppeared;
            else held&=translated.has_value() && request.published && paints==1 &&
                !waiting.popupRetried() && waiting.popupAt()==Clock::time_point{} &&
                !(waiting.anchors.changes=waiting.anchors.ui.observe(f,hash,UiPhase::displayed)).stale;
        }
        verify(held,coin?L"P1-2 cached A-Q title and quantity wait for translated body":
                         L"P1-B cached guides cannot commit until nameplate translation succeeds");
        auto budget=std::make_unique<ScanState>(s);
        UiAttempt failed(budget->ticket(Trigger::Popup,false));
        verify(budget->deferPopup(initial,t+175ms,Trigger::Popup) && !budget->deferPopup(rows,t+345ms,Trigger::Popup) &&
               !failed.canPublish(*budget,rows,initial) && failed.finish(*budget,rows,t+345ms) &&
               budget->anchors.showingUi && !budget->uiDue(t+1s) &&
               !(budget->anchors.changes=budget->anchors.ui.observe(f,hash,UiPhase::displayed)).stale &&
               !(budget->anchors.changes=budget->anchors.ui.observe(f,hash,UiPhase::displayed)).stale,L"P1-B one shared OCR and translation retry");
    }
    auto manualState=std::make_unique<ScanState>(s);
    auto& manual=*manualState;
    manual.scheduler.consume();
    manual.scheduleRefresh(t+60ms,false);
    verify(!s.uiDue(t+174ms) && !manual.manualDue(t+174ms) && manual.manualDue(t+175ms) &&
           manual.deferPopup({},t+175ms,Trigger::Popup) && manual.anchors.showingUi &&
           !manual.manualDue(t+344ms) && manual.manualDue(t+345ms) &&
           !manual.deferPopup({},t+345ms,Trigger::Popup),L"P1-4 manual replacement waits and retries once");
    verify(!s.anchors.ui.coversArrival(initial) && s.anchors.ui.coversArrival(rows) &&
           s.deferPopup(initial,t+175ms,Trigger::Popup) && s.anchors.showingUi && !s.uiDue(t+344ms) &&
           (s.anchors.changes=s.anchors.ui.observe(f,hash,UiPhase::displayed)).stale && s.anchors.changes.popupAppeared &&
           s.uiDue(t+345ms) && !s.deferPopup(rows,t+345ms,Trigger::Popup) && s.anchors.showingUi,
           L"P1-B old controls alone preserve arrival through retry");
    for(int steps:{coin?5:12,20,-20}){
        UiObserver gradual;
        UiChangeSet gradualChange;
        gradual.begin(before,screen8(before),initial);
        auto sample=before;
        bool detected=false;
        bool slide=steps<0;
        steps=abs(steps);
        for(int tick=1;tick<=steps+4;++tick){
            if(tick<=steps)for(int y=area.y;y<area.bottom();++y)for(int x=area.x;x<area.right();++x){
                size_t i=size_t(y)*f.w+x;
                if(slide){
                    int shift=area.w*(steps-tick)/steps;
                    sample.data[i]=x+shift<area.right()?f.pixels()[i+shift]:before.pixels()[i];
                }else{
                    UINT32 color=0xff000000;
                    for(int k:{0,8,16})color|=(((before.data[i]>>k&255)*(steps-tick)+
                                               (f.pixels()[i]>>k&255)*tick)/steps)<<k;
                    sample.data[i]=color;
                }
            }
            if((gradualChange=gradual.observe(sample,screen8(sample),UiPhase::displayed)).stale && tick>=steps)
                detected|=gradualChange.popupAppeared && gradual.coversArrival(rows);
        }
        verify(detected,(slide?L"P1-A slide over ":L"P1-A fade over ")+std::to_wstring(steps));
    }
    if(reveal){
        auto dim=before;
        for(int y=0;y<area.y;++y)for(int x=0;x<dim.w;++x){
            auto& pixel=dim.data[size_t(y)*dim.w+x];
            UINT32 out=0xff000000;
            for(int k:{0,8,16})out|=UINT32(std::max(0,int(pixel>>k&255)-65))<<k;
            pixel=out;
        }
        UiObserver rolling;
        UiChangeSet rollingChange;
        rolling.begin(dim,screen8(dim),initial);
        bool pan=(rollingChange=rolling.observe(before,screen8(before),UiPhase::displayed)).stale;
        bool arriving=(rollingChange=rolling.observe(f,hash,UiPhase::displayed)).stale;
        verify(Frame::sceneCut(screen8(dim),hash,25) && !pan && !arriving &&
               (rollingChange=rolling.observe(f,hash,UiPhase::displayed)).stale && rollingChange.popupAppeared,
               L"P1-3 localized nameplate survives 65-level background cut");
        rolling.begin(dim,screen8(dim),initial);
        verify(!(rollingChange=rolling.observe(f,hash,UiPhase::displayed)).stale &&
               (rollingChange=rolling.observe(f,hash,UiPhase::displayed)).stale && rollingChange.popupAppeared,
               L"P1-3 concurrent scene cut and nameplate");
        verify(contains(L"鹿目まどか") && std::ranges::all_of(initial,[&](const Block& b){return guideRow(b.box,v);}),
               L"guide-only to nameplate");
        if(hasFixture(folder/L"18_gacha_result_afterimage.jpg")){
            auto resultOwner=fixtureFrame(folder/L"18_gacha_result_afterimage.jpg");
            const auto& result=*resultOwner;
            UiObserver snap;
            UiChangeSet snapChange;
            snap.begin(f,hash,rows);
            verify((snapChange=snap.observe(result,screen8(result),UiPhase::displayed)).stale &&
                   (snapChange.replaced || snap.snapshot().newModal(result) || snap.snapshot().changedHud(result,UiPhase::displayed)),
                   L"18 reveal retires on result");
        }
    }else verify(contains(coin?L"A-Qチップ":L"称号"),L"hover OCR");

}
}
