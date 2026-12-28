#include "tests.h"

namespace md {
namespace {
using Trigger=ScanState::ManualTrigger;
void fill8(Frame& f,Rect r,UINT32 color){
    for(int y=r.y;y<r.bottom();++y)
        std::fill_n(f.data.begin()+size_t(y)*f.w+r.x,r.w,color);
}
bool clear8(const Frame& f,Rect r){
    for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
        if(f.pixels()[size_t(y)*f.w+x])return false;
    return true;
}
Frame::Hash screen8(const Frame& f){return f.hash(f.rect(),false);}
Blocks scaledRows8(Blocks rows,Rect from,Rect to){
    for(auto& b:rows){
        b.box=Roi::ratio(b.box,from).pixels(to);
        for(auto& r:b.lines)r=Roi::ratio(r,from).pixels(to);
    }
    return rows;
}

constexpr Roi acquire8{.177,.287,.219,.538},coin8{.33,.394,.216,.534};

// Keep the real header and footer. Only remove the card and compare two
// observations at each height, with exact area resampling before masking.
void hoverSweep(TestSuite& suite,const Frame& source,const Blocks& initial,const Blocks& rows,const Str& model,bool coin){
    constexpr int first=180,last=2160;
    std::array<bool,last-first+1> errors{};
    std::atomic_int next=first;
    auto worker=[&]{
        for(;;){
            int h=next++;
            if(h>last)return;
            int w=MulDiv(h,16,9);
            auto f=scaled6(source,w,h);
            auto blank=f;
            fill8(blank,(coin?coin8:acquire8).pixels(f.rect()),coin?0xffaaa9aa:0xff433b37);
            UiSnapshot snapshot;
            snapshot.begin(blank,screen8(blank),scaledRows8(initial,source.rect(),f.rect()));
            auto hash=screen8(f);
            bool early=snapshot.stale(f,hash,UiPhase::displayed);
            errors[h-first]=early || !snapshot.stale(f,hash,UiPhase::displayed) || !snapshot.popupAppeared ||
                              !snapshot.coversArrival(scaledRows8(rows,source.rect(),f.rect()));
        }
    };
    {
        std::vector<std::jthread> pool;
        for(unsigned i=0;i<std::clamp(std::thread::hardware_concurrency(),1u,8u);++i)
            pool.emplace_back(worker);
    }
    auto count=std::ranges::count(errors,true);
    Str detail;
    for(int h=first;h<=last;++h)if(errors[h-first])detail+=L" "+std::to_wstring(h);
    auto label=L"V8 "+model+L" R6 P2-3 "+(coin?L"coin ":L"acquire ");
    suite.test(!count,label+L"misses "+std::to_wstring(count)+L"/1981"+detail);
    for(int h:{180,360,668,720,1080,2160})
        suite.test(!errors[h-first],label+std::to_wstring(MulDiv(h,16,9))+L"x"+std::to_wstring(h));
}

// A single weak tile is insufficient. Two neighboring patches of moving
// detail must not qualify by alternating between similar edge counts.
bool acquireMotion(const Frame& source,const Blocks& initial){
    auto f=scaled6(source,320);
    auto blank=f;
    fill8(blank,acquire8.pixels(f.rect()),0xff433b37);
    auto rows=scaledRows8(initial,source.rect(),f.rect());
    UiSnapshot snapshot;
    auto check=[&](const Frame& frame){
        return !snapshot.stale(frame,screen8(frame),UiPhase::displayed) && !snapshot.popupAppeared;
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

bool coinCompleteness(const Frame& source,const Blocks& initial,const Blocks& rows,int width,CoinRetry mode,
                      const Path& scratch){
    auto f=width==source.w?source:scaled6(source,width);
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
    auto blank=f;
    fill8(blank,coin8.pixels(f.rect()),0xffaaa9aa);
    auto waiting=std::make_unique<ScanState>();
    auto& s=*waiting;
    s.route=ScanRoute::Full;
    s.showingUi=true;
    s.ui.begin(blank,screen8(blank),controls);
    s.ui.published(controls);
    auto t=Clock::time_point{}+1s;
    auto hash=screen8(f);
    if(s.ui.stale(f,hash,UiPhase::displayed) || !s.ui.stale(f,hash,UiPhase::displayed) ||
       !s.ui.popupAppeared || s.scheduleRefresh(t,false))return false;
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
        s.automatic.pending=false;
        if(pass){
            if((omit || mode==CoinRetry::NewCard) && !std::erase_if(found,missing))return false;
            if(titleOnly && !std::erase_if(found,[](const Block& b){return b.ja==L"所持数";}))return false;
            if(quantityOnly && !std::erase_if(found,[](const Block& b){return b.ja==L"A-Qチップ";}))return false;
            auto area=coin8.pixels(f.rect());
            if(!stationary){
                // Move the real card, leaving the underlying menu fixed.
                f=blank;
                for(int y=area.y;y<area.bottom();++y){
                    auto i=size_t(y)*f.w+area.x;
                    auto dest=f.data.data()+i-80;
                    std::copy_n(source.data.data()+i,area.w,dest);
                    if(mode==CoinRetry::NewCard || (mode==CoinRetry::MixedReplacement && y<area.y+area.h*4/5))
                        std::reverse(dest,dest+area.w);
                }
                hash=screen8(f);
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
                for(int poll=0;poll<3;++poll)s.ui.stale(f,hash,UiPhase::displayed);
        }
        if(s.deferPopup(found,now,Trigger::Popup,&f))return false;
        UiAttempt request;
        request.candidate.begin(f,hash,found,&s.ui);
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
        if(!request.finish(s,found,now) || !s.showingUi || callbacks!=1)return false;
        if(!pass && (result || paints || !s.popupRetried || s.uiDue(now+169ms)))return false;
        if(pass && (result.has_value()!=(mode!=CoinRetry::SplitFailure) || request.published!=publish))return false;
    }
    return paints==int(publish) && !s.popupRetried && !s.uiDue(t+1s);
}

enum class ManualHover { Held, Independent, Failed, Published };

bool manualHover(const Frame& blank,const Frame& card,const Blocks& controls,ManualHover scenario){
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    auto t=Clock::time_point{}+10s;
    bool skip=false;
    s.route=ScanRoute::Full;
    s.screen=screen8(blank);
    s.observeUi(blank,blank.rect(),s.screen,t,false,skip);
    s.ui.begin(blank,s.screen,controls);
    s.initialized=s.showingUi=true;
    s.manualStarted=scenario==ManualHover::Held;
    s.manualRefreshAt=t+(scenario==ManualHover::Independent?250ms:400ms);
    auto poll=[&](const Frame& frame,auto at){
        auto hash=screen8(frame);
        bool visual=s.observeUi(frame,frame.rect(),hash,at,false,skip);
        bool hard=s.discontinuity(frame,hash,false);
        s.screen=hash;
        return !hard && (!visual || !s.scheduleRefresh(at,false));
    };
    if(!poll(card,t+30ms) || !poll(card,t+60ms) || s.popupAt!=t+175ms ||
       s.manualDue(t+120ms) || !s.manualDue(t+175ms))return false;
    if(scenario==ManualHover::Failed || scenario==ManualHover::Published){
        if(s.manualTrigger(t+175ms)!=Trigger::Popup || s.beginManual(t+175ms)!=Trigger::Popup || s.manualStarted)return false;
        s.automatic.pending=false;
        s.automatic.lastStarted=t+175ms;
        if(scenario==ManualHover::Published){
            UiAttempt request;
            request.commit(s,true);
            return !s.popupPending() && s.manualStarted && !s.manualDue(t+400ms);
        }
        // A guides-only read uses the popup's retry, not the +400 ms request.
        if(!s.deferPopup(controls,t+175ms,Trigger::Popup) || !s.popupRetried || s.popupAt!=t+345ms)return false;
        return poll(blank,t+205ms) && s.popupPending() && poll(blank,t+235ms) &&
               !s.popupPending() && !s.manualDue(t+345ms) && !s.manualDue(t+399ms) &&
               s.manualTrigger(t+400ms)==Trigger::Ordinary && s.beginManual(t+400ms)==Trigger::Ordinary &&
               !s.manualDue(t+401ms) && s.showingUi && s.holdingMenu;
    }
    return poll(blank,t+90ms) && s.popupPending() && poll(blank,t+120ms) &&
           !s.popupPending() && !s.manualDue(t+120ms) && !s.manualDue(t+175ms) &&
           s.manualDue(t+250ms)==(scenario==ManualHover::Independent) && s.showingUi && s.holdingMenu && !s.automatic.pending;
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
    return s.popupRetried && s.popupAt==t+345ms && s.automatic.pending && s.showingUi &&
           s.holdingMenu && s.ui.hasArrival() && s.manualTrigger(t+345ms)==Trigger::Popup;
}

enum class ManualSchedule { Settle, Retry, Withdraw, Exhaust };

bool coalescedManual(const ScanState& confirmed,const Frame& blank,const Frame& card,const Blocks& controls,
                     Blocks complete,Clock::time_point t,ManualSchedule scenario,ScanState* rejected=nullptr){
    auto state=std::make_unique<ScanState>(confirmed);
    auto& s=*state;
    s.manualStarted=false;
    s.manualRefreshAt=t+(scenario==ManualSchedule::Settle?120ms:250ms);
    if(s.beginManual(t+120ms)!=Trigger::None || s.manualStarted)return false;
    auto first=s.beginManual(t+175ms);
    if(first!=Trigger::Popup || s.manualStarted)return false;
    s.automatic.pending=false;
    auto partial=complete;
    bool exhaust=scenario==ManualSchedule::Exhaust;
    if(exhaust){
        if(!std::erase_if(partial,[](const Block& b){return b.ja.contains(L"キオク");}))return false;
        for(auto& b:partial)b.ko=L"번역";
        // Recognition saw all three rows, but the translation callback
        // supplied only the cached title and quantity.
        if(s.deferPopup(complete,t+175ms,first,&card))return false;
        UiAttempt attempt;
        if(attempt.canPublish(s,complete,partial) || !attempt.finish(s,complete,t+175ms))return false;
    }else if(!s.deferPopup(controls,t+175ms,first,&card))return false;
    if(!s.popupRetried || s.popupAt!=t+345ms)return false;
    // Selection happens before the synchronous OCR call. No capture is
    // authorized by the ordinary deadline during either settle interval.
    if(s.beginManual(t+250ms)!=Trigger::None || s.manualStarted || !s.automatic.pending ||
       !s.showingUi || !s.holdingMenu || !s.ui.hasArrival())return false;
    if(scenario==ManualSchedule::Withdraw){
        bool skip=false;
        auto hash=screen8(blank);
        for(auto at:{t+255ms,t+270ms}){
            s.observeUi(blank,blank.rect(),hash,at,false,skip);
            s.screen=hash;
            if(at==t+255ms && (!s.popupPending() || s.manualDue(at)))return false;
        }
        return !s.popupPending() && !s.popupRetried && s.beginManual(t+270ms)==Trigger::Ordinary &&
               s.manualStarted && !s.manualDue(t+345ms) && s.showingUi && s.holdingMenu;
    }
    if(s.manualDue(t+344ms) || !s.popupRetried || s.popupAt!=t+345ms)return false;
    auto next=t+345ms;
    auto retry=s.beginManual(next);
    if(exhaust){
        if(retry!=Trigger::Popup || s.deferPopup(partial,next,retry,&card))return false;
        UiAttempt omitted;
        if(omitted.canPublish(s,partial,partial) || !omitted.finish(s,partial,next) ||
           s.popupPending() || s.popupRetried || s.automatic.pending)return false;
        if(rejected)*rejected=s;
        auto observe=[&](const Frame& f,Clock::time_point at){
            bool skip=false;
            auto hash=screen8(f);
            if(s.observeUi(f,f.rect(),hash,at,false,skip))s.scheduleRefresh(at,false);
            s.screen=hash;
        };
        observe(card,t+370ms);
        if(s.beginManual(t+370ms)!=Trigger::None || !s.showingUi || !s.holdingMenu)return false;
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
    s.automatic.pending=false;
    UiAttempt request;
    request.candidate.begin(card,screen8(card),complete,&s.ui);
    for(auto& row:complete)if(row.ko.empty())row.ko=L"복구";
    if(!request.canPublish(s,complete,complete))return false;
    request.commit(s,true);
    return request.finish(s,complete,next) && s.manualStarted && !s.popupPending() &&
           !s.popupRetried && !s.manualDue(next+1s);
}

bool replaceRejectedWithModal(ScanState& s,const Frame& modal,Ocr& engine,const Config& cfg,Clock::time_point now){
    if(!s.showingUi || !s.ui.hasRejectedCard() || s.manualDue(now))return false;
    auto view=viewport(modal.w,modal.h);
    auto hash=screen8(modal);
    bool skip=false;
    bool changed=s.observePanel(modal,modal.speechPanel(view));
    s.observeUi(modal,view,hash,now,changed,skip);
    bool hard=s.discontinuity(modal,hash,false);
    bool newModal=s.ui.newModal(modal);
    if(!hard || !newModal || !s.scheduleRefresh(now,hard,newModal) || s.ui.hasRejectedCard())return false;
    // Worker::clear(false) retires the old snapshot after scheduling the new one.
    s.clearUi();
    s.screen=hash;
    if(s.showingUi || s.holdingMenu || s.ui.tracksLabels() || s.ui.hasArrival() || s.ui.hasRejectedCard() ||
       s.popupPending() || s.popupRetried || !s.automatic.due(now))return false;
    auto trigger=s.beginManual(now);
    if(trigger!=Trigger::Ordinary || s.manualDue(now))return false;
    s.automatic.pending=false;
    auto found=engine.scan(modal,view,storyLayout(cfg,modal,view),true).value();
    if(s.deferPopup(found,now,trigger,&modal) || std::ranges::find(found,L"敵情報",&Block::ja)==found.end() ||
       std::ranges::find(found,L"弱点属性",&Block::ja)==found.end())return false;
    UiAttempt request;
    request.candidate.begin(modal,hash,found,&s.ui);
    for(auto& row:found)if(row.ko.empty())row.ko=L"번역";
    if(!request.canPublish(s,found,found))return false;
    request.commit(s,true);
    s.ui.published(found);
    return request.finish(s,found,now) && s.showingUi && s.ui.tracksLabels() &&
           !s.ui.newModal(modal) && !s.ui.hasRejectedCard() && !s.manualDue(now+1s);
}

bool shiftedHover(const ScanState& confirmed,const Frame& source,const Frame& background,
                  const Blocks& controls,Clock::time_point t,int dx,int dy,bool withdraw){
    auto state=std::make_unique<ScanState>(confirmed);
    auto& s=*state;
    if(!s.deferPopup(controls,t+175ms,Trigger::Popup) || !s.deferPopup(controls,t+345ms,Trigger::Popup))return false;
    auto poll=[&](const Frame& frame){return s.ui.stale(frame,screen8(frame),UiPhase::displayed);};
    if(withdraw && (poll(background) || poll(background)))return false;
    auto moved=background;
    auto area=acquire8.pixels(source.rect());
    for(int y=area.y;y<area.bottom();++y)
        std::copy_n(source.data.data()+size_t(y)*source.w+area.x,area.w,
                    moved.data.data()+size_t(y+dy)*moved.w+area.x+dx);
    return !poll(moved) && poll(moved) && s.ui.popupAppeared &&
           !s.scheduleRefresh(t+1s,false) && !s.popupRetried && s.uiDue(t+1115ms);
}

bool premultiplied(const Frame& f){
    return std::ranges::all_of(f.data,[](UINT32 p){
        return std::max({p&255,p>>8&255,p>>16&255})<=(p>>24);
    });
}
bool closePixels(const Frame& a,const Frame& b){
    if(a.w!=b.w || a.h!=b.h)return false;
    for(size_t i=0;i<a.data.size();++i)
        for(int c:{0,8,16,24})
            if(abs(int(a.data[i]>>c&255)-int(b.data[i]>>c&255))>2)return false;
    return true;
}

// Exercise the actual classifier on area-averaged frames. Generate width
// from each integral height: deriving height from width loses some rows.
void playerSweep(TestSuite& suite,const Frame& source,bool player,const Str& id){
    constexpr int first=180,last=1080;
    std::array<bool,last-first+1> errors{};
    std::atomic_int height=first;
    auto worker=[&]{
        for(;;){
            int h=height++;
            if(h>last)return;
            auto f=scaled6(source,MulDiv(h,16,9),h);
            errors[h-first]=(foreground(f,f.rect()).reward==RewardPanel::Player)!=player;
        }
    };
    {
        std::vector<std::jthread> pool;
        for(unsigned i=0;i<std::clamp(std::thread::hardware_concurrency(),1u,12u);++i)
            pool.emplace_back(worker);
    }
    auto count=std::ranges::count(errors,true);
    Str detail;
    for(int h=first;h<=last;++h)if(errors[h-first])detail+=L" "+std::to_wstring(h);
    suite.test(!count,L"V8 P2-1 "+id+(player?L" missed ":L" false positive ")+
               std::to_wstring(count)+L"/901"+detail);
}

// Hold the detected word constant while jittering the merged OCR endpoint.
// Test every small integral height, including widths which round off 16:9.
bool mouseSweep(const Frame& source){
    for(int h=180;h<=360;++h){
        int w=MulDiv(h,16,9);
        auto f=scaled6(source,w,h);
        int top=h*guideInkTop/1000,bottom=h*guideInkEnd/1000;
        int last=-1;
        for(int x=w*605/1000;x<w*636/1000;++x)for(int y=top;y<bottom;++y)
            if(luminance(f.data[size_t(y)*w+x])>=199)last=x;
        if(last<0)return false;
        int left=MulDiv(w,542,1000);
        for(int delta=-10;delta<=2;++delta){
            int end=MulDiv(w,724,1000)+delta;
            Blocks merged{{3,{left,top,end-left,bottom-top},L"クエスト選択",{}}};
            splitGuides(f,f.rect(),merged);
            if(merged.size()!=1 || merged.front().box.x<=last)return false;
        }
    }
    return true;
}

// Drive the worker's capture deadline, classification, snapshot and shared
// presentation path with recorded 4K frames. Frame loading is outside the
// timed loop. The source copy stands in for capture, not publication.
void benchmarkRefresh(TestSuite& suite,Ocr& engine,const Str& tier){
    auto folder=suite.dir/L"v6-C07";
    std::vector<Frame> sequence;
    for(int id:{46,51,57,62,67,72}){
        auto file=folder/(std::to_wstring(id)+L".png");
        if(!fs::exists(file)){suite.recordSkip(L"4K benchmark missing "+file.wstring());return;}
        sequence.push_back(Frame::load(file));
    }
    auto& first=sequence.front();
    auto v=first.rect();
    Config opt;
    opt.bgRefresh=2;
    auto rows=engine.scan(first,v,opt,true).value();
    for(auto& row:rows)if(row.ko.empty())row.ko=L"테스트";
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    s.route=ScanRoute::Full;
    s.screen=screen8(first);
    bool skip=false;
    auto start=Clock::now();
    s.observeUi(first,v,s.screen,start,false,skip);
    s.ui.begin(first,s.screen,rows);
    s.initialized=s.showingUi=true;
    SceneRouter router;
    router.open(root/L"ocr_gpu");
    RefreshLayer layer;
    require(!rows.empty() && drawCached(layer,first,rows,opt),"Benchmark render failed");
    const auto* storage=layer.composite->data.data();
    size_t copies=0;
    Frame captured(first.w,first.h);
    std::vector<double> gaps,updates;
    std::mutex lock;
    std::condition_variable wake;
    std::unique_lock guard(lock);
    constexpr int polls=120;
    auto last=Clock::now();
    int deadlineMisses=0;
    for(int i=0;i<polls;++i){
        auto began=Clock::now();
        if(i)gaps.push_back(ms(last));
        last=began;
        auto deadline=captureDeadline(began,opt.pollMs(true));
        const auto& input=sequence[size_t(i)%sequence.size()];
        std::ranges::copy(input.data,captured.data.begin());
        auto now=Clock::now();
        router.classify(captured,v);
        auto hash=screen8(captured);
        auto changed=s.observePanel(captured,captured.speechPanel(v));
        s.observeUi(captured,v,hash,now,changed,skip);
        s.screen=hash;
        auto before=Clock::now();
        if(auto frame=s.refreshFrame(layer,captured,false,now,deadline)){
            Reply reply{1,v,std::move(frame),false,true};
            copies+=reply.layer->data.data()!=storage;
            updates.push_back(ms(before));
        }
        deadlineMisses+=Clock::now()>deadline;
        wake.wait_until(guard,deadline,[]{return false;});
    }
    auto stats=[](std::vector<double>& vals){
        if(vals.empty())return Str(L"no samples");
        std::ranges::sort(vals);
        double total=0;
        for(auto value:vals)total+=value;
        return std::to_wstring(total/double(vals.size()))+L"/"+
               std::to_wstring(vals[vals.size()*95/100])+L"/"+std::to_wstring(vals.back());
    };
    output(L"BENCH  4K "+tier+L" 120 polls, avg/p95/max ms cadence "+stats(gaps)+
           L" refresh "+stats(updates)+L" publications "+std::to_wstring(updates.size())+
           L" deadline misses "+std::to_wstring(deadlineMisses)+L" frame copies "+std::to_wstring(copies));
    suite.test(v.w==3840 && v.h==2160 && copies==0 && updates.size()>=15 && gaps[gaps.size()/2]<45.,
               L"V8 P1-2 sustained animated 4K cadence and shared publication "+tier);
}
}

void TestSuite::video8(){
    auto check=[&](bool ok,Str label){test(ok,L"V8 "+label);};
    auto t=Clock::time_point{}+10s;
    {
        auto instance=GetModuleHandleW(nullptr);
        bool loaded=LoadIconW(instance,MAKEINTRESOURCEW(1))!=nullptr;
        for(int size:{16,24,32,48,64,128,256}){
            auto icon=static_cast<HICON>(LoadImageW(instance,MAKEINTRESOURCEW(1),IMAGE_ICON,size,size,0));
            loaded&=icon!=nullptr;
            if(icon)DestroyIcon(icon);
        }
        check(fs::is_regular_file(root/L"src/app/madodra.ico") && loaded,L"Celestial Prism source and resource 1");
    }
    {
        Str a=L"全体防御カダウン",b=L"魔女タワイ開催中",c=L"ディリー",d=L"ディリー版";
        repairLabel(a);repairLabel(b);repairLabel(c);repairLabel(d);
        check(a==L"全体防御力ダウン" && b==L"魔女タワー開催中" && c==L"デイリー" && d==L"ディリー版",
              L"3/4/13 targeted OCR repairs");
        check(attempt([]{validateEndpoint(L"http://127.0.0.1:18082");}) &&
              !attempt([]{validateEndpoint(L"http://127.0.0.1:18083");}),L"loopback port allowlist");
    }
    {
        Frame f(960,540);
        fill8(f,f.rect(),0xff1e1e1e);
        Rect r{300,290,192,48};
        auto dark=f;
        // Exactly 40/576 sampled pixels, balanced across the four quarters.
        for(int i=0;i<40;++i)fill8(f,{r.x+4*(i%4*12+i/4),r.y+4*(i/4),4,4},0xfffafafa);
        UiSnapshot snap;
        snap.begin(f,screen8(f),{{3,r,L"美国織莉子",{}}});
        auto dust=f;
        fill8(dust,{r.x+40,r.y+40,8,4},0xffffffff);
        check(!snap.stale(f,screen8(f),UiPhase::displayed) && !snap.stale(dust,screen8(dust),UiPhase::displayed),
              L"18 stationary thin ink and dust");
        check(snap.stale(dark,screen8(dark),UiPhase::displayed) && snap.replaced,L"18 dark-to-dark loss of 6.94% ink");
        auto uniform=dark;
        fill8(uniform,r,0xff787878u);
        check(snap.stale(uniform,screen8(uniform),UiPhase::displayed),L"P2-2 thin white text to uniform 120");
        auto glint=dark;
        fill8(glint,{r.x,r.y,12,16},0xfffafafau);
        UiSnapshot spark;
        spark.begin(glint,screen8(glint),{{3,r,L"小さな光",{}}});
        check(!spark.stale(dark,screen8(dark),UiPhase::displayed),L"P2-2 localized sparkle is not distributed ink");
        auto state=std::make_unique<ScanState>();
        auto& s=*state;
        s.route=ScanRoute::Map;
        s.panel=r;
        s.dualPanel=true;
        for(auto dt=0ms;dt<600ms;dt+=30ms)s.automatic.changed(t+dt);
        check(!s.uiDue(t+599ms) && s.uiDue(t+600ms),L"10 moving bubble deadline");
        s.dualPanel=false;
        check(!s.uiDue(t+600ms) && s.uiDue(t+735ms),L"10 single panel still waits for typing");
        auto reads=[&](Str clock){
            auto rows=narration({{1,{380,152,200,26},L"9月16日",{}},{1,{426,198,108,26},clock,{}},
                                 {1,{380,244,200,26},L"月軌道上",{}}},f.rect());
            return !rows.empty() && rows.front().lines.size()==3;
        };
        check(reads(L"0:00") && reads(L"9：59") && reads(L"23:59") && !reads(L"9:60") &&
              !reads(L"24:00") && !reads(L"9:3"),L"16 clock ranges");
        Blocks ordinary{{3,{44,22,170,27},L"ミッション",{}}, {3,{61,220,97,27},L"チャレンジ",{}},
                        {3,{489,220,84,24},L"推奨",{}},{3,{256,192,140,30},L"メインクエスト",{}}};
        arrangeUi(f,f.rect(),ordinary);
        auto same=[&](Str ja,int x){
            auto it=std::ranges::find(ordinary,ja,&Block::ja);
            return it!=ordinary.end() && it->box.x==x;
        };
        check(same(L"推奨",489) && same(L"チャレンジ",61) && same(L"メインクエスト",256) &&
              std::ranges::none_of(ordinary,&Block::noErase),L"8/9/13 no carousel or sword clipping without anchors");
        Blocks unrecognized{{3,{8,8,200,30},L"らメインクエスト",{}},{3,{310,143,250,40},L"UNKNOWN",{}}};
        arrangeUi(f,f.rect(),unrecognized);
        check(unrecognized.size()==1 && unrecognized.front().ja==L"メインクエスト" &&
              unrecognized.front().clipped && !unrecognized.front().noErase,L"8/22 unknown logo and arrow prefix");
    }
    {
        Frame base(960,540);
        fill8(base,base.rect(),0xff1f1f1fu);
        Frame pan=base;
        fill8(pan,pan.rect(),0xff676767u);
        Config opt;
        Rect r{246,438,468,42};
        Blocks words{{1,r,L"変わらない台詞",L"같은 대사",{r}}};
        auto state=std::make_unique<ScanState>();
        auto& s=*state;
        s.route=ScanRoute::Dialogue;
        s.display.commit(StoryDisplay::identity(words),t);
        s.initialized=true;
        s.screen=screen8(base);
        bool skip=false;
        auto hash=screen8(pan);
        bool motion=s.observeUi(pan,pan.rect(),hash,t,false,skip);
        RefreshLayer layer;
        bool ok=drawCached(layer,base,words,opt);
        auto now=layer.lastRefresh+100ms;
        s.automatic.pending=true;
        auto shown=s.refreshFrame(layer,pan,true,now,Clock::now()+25ms);
        check(ok && Frame::changed(s.screen,hash,false) && !motion && shown &&
              !s.backgroundReady(false),L"P1-1 pan keeps unchanged story refreshed despite pending UI");
        s.storyPending=true;
        check(!s.backgroundReady(true) && !refreshBackground(layer,base,now+100ms),
              L"P1-2 published buffer remains immutable during presentation");
        shown.reset();
        check(!refreshBackground(layer,base,now+100ms,Clock::now()-1ms),L"P1-2 exhausted capture budget skips work");
        fill8(base,base.rect(),0xff686868u);
        check(!refreshBackground(layer,base,now+200ms),L"P1-2 one-bit bucket crossing stays quiet");
        fill8(base,base.rect(),0xfffafafau);
        bool refreshed=refreshBackground(layer,base,now+300ms);
        check(refreshed && !layer.patches.front().lines.empty() &&
              layer.patches.front().lines.front().protectedInk,L"P1-8 white text preserves dark backing");
        Rect narrow{438,438,84,42};
        Blocks wide{{1,narrow,L"台詞",L"같은 대사가 계속 보입니다\n두 번째 줄도 선명합니다",{narrow}}};
        Config translucent;
        translucent.opacity=.1;
        auto composite=[](Frame background,const Frame& overlay){
            for(size_t i=0;i<background.data.size();++i){
                auto over=overlay.data[i];
                int inv=255-int(over>>24);
                UINT32 color=0xff000000;
                for(int k:{0,8,16})color|=std::min(255u,(over>>k&255)+((background.data[i]>>k&255)*inv+127)/255)<<k;
                background.data[i]=color;
            }
            return background;
        };
        for(bool light:{true,false}){
            Frame source(960,540),reverse(960,540);
            fill8(source,source.rect(),light?0xff151515:0xfffafafa);
            fill8(reverse,reverse.rect(),light?0xfffafafa:0xff151515);
            RefreshLayer local;
            auto patchFrame=source;
            Rect patchArea{320,432,76,13};
            fill8(patchFrame,patchArea,light?0xfffafafa:0xff151515);
            bool detected=drawCached(local,source,wide,translucent) &&
                          refreshBackground(local,patchFrame,local.lastRefresh+1s);
            auto& firstLine=local.patches.front().lines.front();
            int affected=0;
            for(auto offset:firstLine.glyphs){
                int x=int(offset)%source.w,y=int(offset)/source.w;
                affected+=x>=patchArea.x && x<patchArea.right() && y>=patchArea.y && y<patchArea.bottom();
            }
            composite(patchFrame,*local.composite).save(scratch/(light?L"v8-local.png":L"v8-local-dark.png"));
            check(detected && affected>=50 && firstLine.protectedInk &&
                  !local.patches.front().lines.back().protectedInk &&
                  refreshBackground(local,source,local.lastRefresh+1s) && !firstLine.protectedInk,
                  light?L"P1-E localized white reversal under light glyphs":L"P1-E localized black reversal under dark glyphs");
            RefreshLayer cache;
            bool covered=drawCached(cache,source,wide,translucent) &&
                         refreshBackground(cache,reverse,cache.lastRefresh+1s);
            const auto& patch=cache.patches.front();
            int extended=0;
            auto preview=composite(reverse,*cache.composite);
            for(int y=0;y<source.h;++y)for(int x=0;x<source.w;++x){
                size_t i=size_t(y)*source.w+x;
                if(!(cache.textLayer.data[i]>>24))continue;
                extended+=x<narrow.x || x>=narrow.right();
                covered&=std::ranges::any_of(patch.lines,[&](const auto& line){
                    auto a=line.box;
                    return line.protectedInk && x>=a.x && x<a.right() && y>=a.y && y<a.bottom();
                });
            }
            for(auto& line:patch.lines){
                auto i=size_t(line.box.y)*source.w+line.box.x;
                int gap=luminance(patch.ink.color)-luminance(preview.data[i]);
                covered&=(light?gap:-gap)>=105 && (cache.composite->data[i]>>24)<255;
            }
            check(covered && extended>200 && patch.lines.size()>=2 && premultiplied(*cache.composite),
                  light?L"P1-E wide wrapped light ink on white":L"P1-E wide wrapped dark ink on black");
            preview.save(scratch/(light?L"v8-contrast.png":L"v8-contrast-dark.png"));
        }
        fill8(base,base.rect(),0xff7d7d7d);
        fill8(pan,pan.rect(),0xff858585);
        RefreshLayer subtle;
        check(drawCached(subtle,base,wide,translucent) && refreshBackground(subtle,pan,subtle.lastRefresh+1s) &&
              std::ranges::none_of(subtle.patches.front().lines,[](const auto& line){return line.protectedInk;}) &&
              (subtle.composite->data[size_t(narrow.y+4)*base.w+narrow.x+4]>>24)<=26,
              L"P2-I low opacity 125 to 133 never snaps to opaque");
        // A stationary Japanese stroke directly under a Korean glyph
        // must be treated identically on first draw and first refresh.
        auto stroke=std::ranges::find_if(subtle.patches.front().lines.front().glyphs,[&](uint32_t i){
            int x=int(i)%base.w,y=int(i)/base.w;
            return x>=narrow.x+4 && x<narrow.right()-4 && y>=narrow.y+2 && y<narrow.bottom()-3;
        });
        bool consistent=stroke!=subtle.patches.front().lines.front().glyphs.end();
        if(consistent){
            Rect line{int(*stroke)%base.w,int(*stroke)/base.w,2,3};
            fill8(base,line,0xfffafafa);
            fill8(pan,line,0xfffafafa);
            RefreshLayer initial,repaint;
            Frame plain(base.w,base.h);
            consistent=drawCached(initial,base,wide,translucent) && draw(plain,base,wide,translucent) &&
                       plain.data==initial.composite->data && drawCached(repaint,pan,wide,translucent);
            auto start=*initial.composite;
            consistent&=initial.patches.front().lines.front().protectedInk &&
                        refreshBackground(initial,pan,initial.lastRefresh+1s) &&
                        initial.composite->data==repaint.composite->data;
            for(size_t i=0;i<start.data.size();++i)
                consistent&=abs(int(start.data[i]>>24)-int(initial.composite->data[i]>>24))<=3;
        }
        check(consistent,L"P2-I stationary stroke keeps initial and refreshed alpha consistent");
        Rect left{60,100,128,32},right{602,100,128,32};
        Blocks group(10,Block{3,left,L"共有",L"공유",{left}});
        group.push_back({3,right,L"別",L"별도",{right}});
        RefreshLayer fair;
        bool drawn=drawCached(fair,base,group,opt);
        fair.budget=0ms;
        auto last=fair.patches.back().samples;
        bool deferred=refreshBackground(fair,pan,fair.lastRefresh+1s,Clock::now()+1s) &&
                      fair.cursor==10 && fair.patches.back().samples==last;
        fill8(pan,pan.rect(),0xff656565);
        check(drawn && deferred && refreshBackground(fair,pan,fair.lastRefresh+1s,Clock::now()+1s) &&
              fair.cursor==0 && fair.patches.back().samples!=last,L"P2-A deferred component first next pass");
        auto dialogue=words.front();
        dialogue.box={210,378,540,32};dialogue.lines={dialogue.box};
        opt.regions[1]={.18,.70,.64,.06};opt.original=true;
        Frame layer73(960,540);
        check(draw(layer73,pan,{dialogue},opt) && clear8(layer73,{0,0,960,355}) &&
              !clear8(layer73,dialogue.box) && captionStyle(dialogue,pan,pan.rect(),opt)==TextStyle::Dialogue,
              L"P2-7 original dialogue centered at 73 percent stays in custom ROI");
        auto nar=narration({{1,{340,192,280,32},L"一行目",{}},{1,{340,270,280,32},L"二行目",{}}},pan.rect());
        nar.front().ko=L"하나\n둘\n셋";
        Frame mismatch(960,540);
        check(nar.front().narration && draw(mismatch,pan,nar,cfg) && clear8(mismatch,{0,400,960,140}),
              L"P2-7 narration with a different translation line count fits the band");
        for(Str title:{L"コラボガチャ",L"らミッション"}){
            Blocks header{{3,{12,12,210,32},title,{}}};
            arrangeUi(pan,pan.rect(),header);
            check(header.size()==1 && header.front().ja==(title.starts_with(L"ら")?L"ミッション":title),
                  L"P2-9 preserve legitimate header prefixes "+title);
        }
        for(Str title:{L"START",L"TART MAGICA"}){
            Blocks logo{{3,{66,11,163,32},L"メインクエスト",{}},{3,{360,126,240,44},title,{}}};
            filterForeground(pan,pan.rect(),logo);
            check(std::ranges::any_of(logo,&Block::noErase)==title.starts_with(L"TART"),L"P2-8 whole series token "+title);
        }
    }
    {
        Frame wide(1920,1080);
        fill8(wide,wide.rect(),0xff353535u);
        Frame narrow=wide;
        Rect plate{742,790,436,60};
        for(int x:{779,1140})for(int d=-7;d<=7;++d){
            wide.data[820*wide.w+x+d]=0xffb4b4b4;
            wide.data[(820+d)*wide.w+x]=0xffb4b4b4;
        }
        RefreshLayer layer;
        Block name{0,plate,L"テスト",L"아주 긴 이름의 마법소녀",{plate}};
        bool ok=drawCached(layer,wide,{name},cfg);
        auto old=layer.patches.front().bounds;
        bool changed=refreshBackground(layer,narrow,layer.lastRefresh+100ms);
        auto cur=layer.patches.front().bounds;
        check(ok && changed && old.w>cur.w && clear8(*layer.composite,{old.x,old.y,cur.x-old.x,old.h}),
              L"P2-6 narrower speaker erases previous footprint");
        auto fits=[&](Rect r){
            return !clear8(layer.textLayer,r) && clear8(layer.textLayer,{0,0,r.x,wide.h}) &&
                   clear8(layer.textLayer,{r.right(),0,wide.w-r.right(),wide.h}) &&
                   clear8(layer.textLayer,{0,0,wide.w,r.y}) && clear8(layer.textLayer,{0,r.bottom(),wide.w,wide.h-r.bottom()});
        };
        check(fits(cur) && refreshBackground(layer,wide,layer.lastRefresh+1s) && fits(old) &&
              !clear8(layer.textLayer,{old.x,old.y,cur.x-old.x,old.h}),L"P2-G speaker refits after contraction and expansion");
    }
    for(int mode:{0,1,2}){
        Config opt;
        opt.bgRefresh=mode;
        opt.opacity=.68;
        auto file=scratch/L"refresh.json";
        opt.save(file);
        Config loaded;
        loaded.load(file);
        Frame f(640,360);
        fill8(f,f.rect(),0xff344658);
        Rect a{170,110,186,38},b{180,132,168,35};
        Blocks captions{{3,a,L"推奨",L"추천",{a}},{3,b,L"パーティ",L"파티",{b}}};
        RefreshLayer layer;
        Frame direct(f.w,f.h);
        bool ok=drawCached(layer,f,captions,loaded) && draw(direct,f,captions,loaded);
        check(ok && loaded.bgRefresh==mode && premultiplied(layer.textLayer) && premultiplied(*layer.composite) &&
              closePixels(*layer.composite,direct),L"12 PBGRA overlapping feather and D2D "+std::to_wstring(mode));
        auto start=layer.lastRefresh;
        auto next=f;
        fill8(next,{138,92,248,91},0xff614223);
        for(int x=200;x<315;x+=12)fill8(next,{x,128,4,26},0xffeeeeee);
        auto interval=mode==2?33ms:66ms;
        bool early=refreshBackground(layer,next,start+interval-1ms);
        bool changed=refreshBackground(layer,next,start+interval);
        RefreshLayer fresh;
        check(!early && changed==(mode!=0) && !refreshBackground(layer,next,start+interval*2) &&
              !refreshBackground(layer,Frame(320,180),start+1s) &&
              drawCached(fresh,mode?next:f,captions,loaded) && premultiplied(*layer.composite) &&
              layer.composite->data==fresh.composite->data,L"12 partial refresh equals fresh ink mask "+std::to_wstring(mode));
    }
    if(fs::exists(dir/L"v6-C07/46.png") && fs::exists(dir/L"v6-C07/72.png")){
        auto base=Frame::load(dir/L"v6-C07/46.png");
        auto next=Frame::load(dir/L"v6-C07/72.png");
        Rect name{1692,1458,552,84};
        Blocks grid{{3,name,L"エンハンスグロウ",L"인핸스 글로우",{name}},
                    {3,{260,33,218,80},L"交換所",{}},{3,{170,1833,483,96},L"まとめて交換",{}}};
        UiSnapshot snap;
        snap.begin(base,screen8(base),grid);
        bool stable=!snap.stale(next,screen8(next),UiPhase::displayed);
        fill8(next,{name.x,name.y,name.w/4,name.h},0xff302820);
        check(stable && snap.stale(next,screen8(next),UiPhase::displayed),
              L"11 exchange art shifts under fixed letters but missing glyphs still retire");
    }
    else recordSkip(L"V8 C07 Exchange timing fixtures");
    video8Frames();
}

void TestSuite::video8Frames(){
    auto check=[&](bool ok,Str label){test(ok,L"V8 "+label);};
    auto t=Clock::time_point{}+10s;
    auto folder=dir/L"v8_refs";
    if(!fs::is_directory(folder)){recordSkip(L"V8 reference folder missing");return;}
    TestSuite coverage;
    coverage.skipped=1;
    check(coverage.failed(true) && !coverage.failed(false),L"P2-11 strict verification rejects skipped coverage");
    constexpr const wchar_t* references[]{
        L"05_acquire_hover_tooltip.jpg",
        L"05_result_coin_hover_tooltip.jpg",
        L"06_nodemap_guide_kanji.jpg",
        L"07_result_left_align.jpg",
        L"08_mainquest_madoka_side_sorana.jpg",
        L"08_mainquest_sorana_side_madoka.jpg",
        L"09_quest_panel_swords_divider.jpg",
        L"10_boxwitch_dualbubble.jpg",
        L"11_enemy_info_boxwitch.jpg",
        L"13_mission_challenge_selected.jpg",
        L"14_player_lvup_4row_snow.jpg",
        L"15_narration_6line.jpg",
        L"16_narration_clock_933.jpg",
        L"17_gacha_banner_overflow.jpg",
        L"18_gacha_result_afterimage.jpg",
        L"19_gacha_scroll_crop.jpg",
        L"19_gacha_scroll_full.jpg",
        L"20_gacha_reveal_madoka.jpg",
        L"21_home_bright_cathedral.jpg",
        L"22_scratch_back_arrow.jpg",
        L"22_scratch_back_arrow_crop.png",
    };
    if(!fs::exists(root/L"ocr_gpu/madodra_ocr_gpu.dll") || ocrChoices().size()<=2){
        recordSkip(L"V8 GPU and OCR runtime unavailable");
        return;
    }
    Ocr engine;
    for(Str model:{L"5s",L"v6m"}){
        if(!fs::is_directory(root/L"ocr_gpu"/(model==L"5s"?L"models_5s":L"models_v6_medium"))){
            recordSkip(L"V8 missing model "+model);
            continue;
        }
        engine.prepare(L"auto",root/L"ocr_gpu",model);
        if(!engine.accelerated() || engine.tier!=(model==L"5s"?L"5S":L"v6M")){
            recordSkip(L"V8 failed to load "+model);
            continue;
        }
        benchmarkRefresh(*this,engine,model);
        // Use a real replacement candidate, distinct from the old snapshot.
        // Only the button is removed. Reappearance can be offset by a few
        // pixels, as in the right-hand Home animation in V5 C02.
        auto collectionCycle=[&](const Frame& present,const Frame& restored,Rect box,bool previous){
            auto view=present.rect();
            auto blank=present;
            fill8(blank,box,0xff303030);
            Blocks button{{3,box,L"受取",L"수령",{box}}};
            UiSnapshot old;
            old.begin(present,screen8(present),button);
            old.published(button);
            auto gone=screen8(blank);
            if(!old.stale(blank,gone,UiPhase::displayed) || !old.collectionMoved || !old.retireChanged())return false;
            UiSnapshot next;
            next.begin(blank,gone,{},previous?&old:nullptr);
            if(next.stale(blank,gone,UiPhase::displayed))return false;
            auto hash=screen8(restored);
            return guideLayout(restored,view)==GuideLayout::Home &&
                   !next.stale(restored,hash,UiPhase::displayed) &&
                   next.stale(restored,hash,UiPhase::displayed) && next.popupAppeared && next.coversArrival(button);
        };
        auto rightHome=dir/L"v5-replay/c02_008.png",rightShift=dir/L"v5-replay/c02_012.png";
        if(hasFixture(rightHome) && hasFixture(rightShift)){
            auto right=Frame::load(rightHome),shifted=Frame::load(rightShift);
            Rect box{3629,1129,108,51};
            check(collectionCycle(right,right,box,false) &&
                  collectionCycle(shifted,shifted,{3644,1134,108,51},false),model+L" P1-D right Home anchors");
            check(collectionCycle(right,shifted,box,true),model+L" P1-D right Home restored with 15px shift");
            // Move the control away from either fallback to prove that
            // the previous observed rectangle crosses the scan boundary.
            auto other=right;
            for(int y=box.y;y<box.bottom();++y)
                std::copy_n(right.data.data()+size_t(y)*right.w+box.x,box.w,
                            other.data.data()+size_t(y)*right.w+box.x-640);
            box.x-=640;
            check(collectionCycle(other,other,box,true) && !collectionCycle(other,other,box,false),
                  model+L" P1-D restore at previous nonstandard location");
        }
        for(auto name:references){
            auto file=folder/name;
            if(!fs::is_regular_file(file)){recordSkip(L"V8 missing "+file.filename().wstring());continue;}
            Str id=file.stem().wstring();
            auto f=Frame::load(file);
            auto v=viewport(f.w,f.h);
            auto front=foreground(f,v);
            auto verify=[&](bool ok,Str label){check(ok,model+L" "+id+L" "+label);};
            verify((front.reward==RewardPanel::Player)==id.starts_with(L"14_"),L"14 player rails");
            // Pixel classification is independent of the OCR tier.
            if(model==L"5s")playerSweep(*this,f,id.starts_with(L"14_"),id);
            if(id.ends_with(L"_crop"))continue;
            if(!id.starts_with(L"14_")){
                bool rejected=true;
                for(int width:{320,336,352,368,384,432,656,720,864}){
                    auto reduced=scaled6(f,width);
                    rejected&=foreground(reduced,reduced.rect()).reward!=RewardPanel::Player;
                }
                verify(rejected,L"P2-D reject non-Player at intermediate scales");
            }
            bool story=id.starts_with(L"15_") || id.starts_with(L"16_");
            auto rows=engine.scan(f,v,storyLayout(cfg,f,v),!story).value();
            verify(engine.accelerated() && engine.tier==(model==L"5s"?L"5S":L"v6M"),L"P2-11 active model");
            if(!story)splitResultLabels(f,v,rows);
            auto find=[&](const Str& s)->const Block*{
                auto it=std::ranges::find(rows,s,&Block::ja);
                return it==rows.end()?nullptr:&*it;
            };
            auto contains=[&](std::wstring_view s){
                return std::ranges::any_of(rows,[&](const Block& b){return b.ja.contains(s);});
            };
            auto render=[&]{
                auto captions=rows;
                for(auto& row:captions)if(row.ko.empty())row.ko=L"번역";
                Frame layer(f.w,f.h);
                verify(draw(layer,f,captions,cfg,v),L"fit");
                return layer;
            };
            if(id.starts_with(L"05_") || id.starts_with(L"20_")){
                // The archive has only the settled frame. Mask the arriving panel
                // to reconstruct the baseline, retaining real guides and scenery.
                bool reveal=id.starts_with(L"20_"),coin=id.contains(L"coin");
                auto area=(reveal?Roi{0,.774,.34,.157}:coin?coin8:acquire8).pixels(v);
                auto before=f;
                fill8(before,area,coin?0xffaaa9aa:reveal?0xffb885ae:0xff433b37);
                auto initial=rows;
                auto removed=std::erase_if(initial,[&](const Block& b){return inside(b.box,area);});
                auto state=std::make_unique<ScanState>();
                auto& s=*state;
                s.route=ScanRoute::Full;
                s.screen=screen8(before);
                bool skip=false;
                s.observeUi(before,v,s.screen,t,false,skip);
                s.ui.begin(before,s.screen,initial);
                s.initialized=s.showingUi=true;
                s.automatic.lastStarted=t;
                auto hash=screen8(f);
                bool inFlight=s.ui.stale(f,hash,UiPhase::autoRequest);
                bool first=s.observeUi(f,v,hash,t+30ms,false,skip);
                s.screen=hash;
                bool second=s.observeUi(f,v,hash,t+60ms,false,skip);
                bool cut=s.discontinuity(f,hash,false);
                verify(removed && !initial.empty() && !inFlight && !first && second && s.ui.popupAppeared &&
                       !cut && !s.scheduleRefresh(t+60ms,cut) && s.uiDue(t+200ms) && s.showingUi,L"settled in-place refresh");
                if(!reveal){
                    auto copyState=std::make_unique<ScanState>(s);
                    auto& retry=*copyState;
                    auto vacant=screen8(before);
                    bool quiet=retry.deferPopup(initial,t+175ms,Trigger::Popup) && retry.uiDue(t+345ms) &&
                               retry.deferPopup(initial,t+345ms,Trigger::Popup) && retry.showingUi && !retry.uiDue(t+1s);
                    for(int i=0;i<5;++i)quiet&=!retry.ui.stale(f,hash,UiPhase::displayed);
                    // A single dropped frame is not a confirmed withdrawal.
                    quiet&=!retry.ui.stale(before,vacant,UiPhase::displayed);
                    for(int i=0;i<3;++i)quiet&=!retry.ui.stale(f,hash,UiPhase::displayed);
                    for(int i=0;i<2;++i)quiet&=!retry.ui.stale(before,vacant,UiPhase::displayed);
                    verify(quiet && !retry.ui.stale(f,hash,UiPhase::displayed) &&
                           retry.ui.stale(f,hash,UiPhase::displayed) && retry.ui.popupAppeared &&
                           !retry.scheduleRefresh(t+1s,false) && retry.uiDue(t+1115ms) &&
                           !retry.popupRetried && !retry.deferPopup(rows,t+1115ms,Trigger::Popup),
                           L"P1-1 rejected card stays quiet until withdrawal then rearms on identical hover");
                }
                if(!reveal){
                    hoverSweep(*this,f,initial,rows,model,coin);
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
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::FirstLine,scratch),
                           L"R10 P1-A first line alone cannot replace a two-line paragraph");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::MovedFirstLine,scratch),
                           L"R10 P1-A first line alone after an 80 px move is incomplete");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::LastLine,scratch),
                           L"R10 P1-A second line alone cannot satisfy the missing first band");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::SplitParagraph,scratch),
                           L"R10 P1-A two translated single-line blocks cover the original paragraph");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::SplitFailure,scratch),
                           L"R10 P1-A split paragraph still needs both translations");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::StaleLineBoxes,scratch),
                           L"R10 P1-A stale line coordinates outside a shortened box do not count");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::MovedLineOnly,scratch),
                           L"R10 P1-A lone moved 26 px line registers without title or quantity");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::BoxOnlySplit,scratch),
                           L"R10 P1-A explicit line breaks recover split rows without source rectangles");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::CorrectParagraph,scratch),
                           L"R10 P1-A corrected full paragraph in registered slot publishes");
                    auto rejected=std::make_unique<ScanState>();
                    verify(coalescedManual(s,before,f,initial,rows,t,ManualSchedule::Exhaust,rejected.get()),
                           L"R10 P1-B no third scan at 370 ms after exhaustion, withdrawal and re-hover recover");
                    // Fork directly from the rejected +345 ms state, before any vacant poll.
                    auto hidden=std::make_unique<ScanState>(*rejected);
                    hidden->showingUi=false;
                    verify(hidden->ui.hasRejectedCard() && hidden->manualTrigger(t+370ms)==Trigger::Ordinary,
                           L"R11 hidden snapshot rejection cannot suppress an ordinary scan");
                    hidden->clearUi();
                    verify(!hidden->ui.hasRejectedCard() && !hidden->ui.hasArrival() && !hidden->ui.tracksLabels() &&
                           !hidden->holdingMenu && hidden->manualDue(t+370ms),
                           L"R11 clearing a rejected snapshot retires its probes and keeps the ordinary deadline");
                    auto pending=std::make_unique<ScanState>(s);
                    pending->manualRefreshAt=t+250ms;
                    bool retryArmed=pending->deferPopup(initial,t+175ms,Trigger::Popup,&f) && pending->popupRetried;
                    pending->clearUi();
                    verify(retryArmed && !pending->popupPending() && !pending->popupRetried && !pending->automatic.pending &&
                           !pending->ui.hasArrival() && !pending->ui.popupAppeared && !pending->manualDue(t+249ms) &&
                           pending->manualTrigger(t+250ms)==Trigger::Ordinary,
                           L"R11 clearing a pending retry cancels only its popup work");
                    auto enemy=folder/L"11_enemy_info_boxwitch.jpg";
                    if(hasFixture(enemy))verify(replaceRejectedWithModal(*rejected,Frame::load(enemy),engine,cfg,t+370ms),
                           L"R11 rejected coin at 345 ms switches directly to enemy modal OCR and publication at 370 ms");
                    verify(coinCompleteness(f,initial,rows,320,CoinRetry::Complete,scratch),L"R5 P1-2 boundary paragraph at 320x180");
                    verify(coinCompleteness(f,initial,rows,640,CoinRetry::Complete,scratch),L"R5 P1-2 neighboring title at 640x360");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::OmitBody,scratch),L"R5 P1-2 retry cannot omit outstanding paragraph");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::Moved,scratch),L"R6 P1-2 complete coin card moved 80 px left publishes on retry");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::MovedOmitBody,scratch),
                           L"R7 P1-2 missing paragraph still blocks a coin retry moved 80 px left");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::MovedBeforePoll,scratch),
                           L"R6 P1-2 coherent geometry recovers movement between polls");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::TitleOnly,scratch),
                           L"R8 P1-2 shifted cached title cannot replace missing body and quantity");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::JitterOmitBody,scratch),
                           L"R8 P1-2 shifted quantity jitter +11 cannot discard missing body");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::JitterComplete,scratch),
                           L"R8 P1-2 complete shifted card with quantity jitter +11 publishes");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::MixedOmission,scratch),
                           L"R8 P1-2 single shared anchor and aligned pixels preserve omitted paragraph");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::MixedJitter,scratch),
                           L"R8 P1-2 visual registration tolerates +11 jitter on the only shared anchor");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::MixedReplacement,scratch),
                           L"R8 P1-2 genuinely changed card with common quantity label publishes");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::Replaced,scratch),L"R6 P1-2 complete retranscription of a moved card");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::QuantityTypoOnly,scratch),
                           L"R9 P1-1 stationary quantity typo without exact anchors keeps omitted rows");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::TitleTypoOnly,scratch),
                           L"R9 P1-1 stationary title typo without exact anchors keeps omitted rows");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::MovedQuantityOnly,scratch),
                           L"R9 P1-1 shifted quantity typo alone cannot replace the card");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::MovedTypo,scratch),
                           L"R9 P1-2 shifted complete card updates quantity slot from 所持数 to 所持個数");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::MovedCorrected,scratch),
                           L"R9 P1-2 shifted complete card updates quantity slot from 所持個数 to 所持数");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::DifferentSlot,scratch),
                           L"R9 P1-2 a new third slot cannot fill the omitted paragraph");
                    verify(coinCompleteness(f,initial,rows,f.w,CoinRetry::NewCard,scratch),
                           L"R9 P1-2 different artwork and two new slots retire the previous three");
                }
                if(!coin && !reveal){
                    verify(acquireMotion(f,initial),L"R5 P2-3 isolated tile and moving pair stay quiet");
                    UiSnapshot disk;
                    disk.begin(before,screen8(before),initial);
                    bool ignored=true;
                    for(int cx:{520,521,521}){
                        auto moving=before;
                        for(int y=492;y<=652;++y)for(int x=cx-80;x<=cx+80;++x)
                            if((x-cx)*(x-cx)+(y-572)*(y-572)<=80*80)moving.data[size_t(y)*moving.w+x]=0xff919191;
                        ignored&=!disk.stale(moving,screen8(moving),UiPhase::displayed) && !disk.popupAppeared;
                    }
                    verify(ignored,L"R6 P2-3 solid radius 80 disk at x520 to x521 is not lettering");
                    auto shifted=before;
                    for(int y=342;y<802;++y)for(int x=450;x<490;++x)
                        shifted.data[size_t(y)*f.w+x]+=0x323232;
                    auto rejected=std::make_unique<ScanState>(s);
                    auto& hover=*rejected;
                    bool held=hover.deferPopup(initial,t+175ms,Trigger::Popup) && hover.deferPopup(initial,t+345ms,Trigger::Popup);
                    auto quiet=[&](const Frame& frame){
                        return !hover.ui.stale(frame,screen8(frame),UiPhase::displayed);
                    };
                    held&=quiet(shifted) && quiet(f) && quiet(f) && quiet(f);
                    verify(held,L"R5 P1-1 one changed-vacancy frame cannot rearm");
                    auto blink=std::make_unique<ScanState>(s);
                    bool coincident=blink->deferPopup(initial,t+175ms,Trigger::Popup) &&
                        !blink->ui.stale(shifted,screen8(shifted),UiPhase::displayed) &&
                        blink->deferPopup(initial,t+345ms,Trigger::Popup);
                    for(int poll=0;poll<3;++poll)coincident&=!blink->ui.stale(f,hash,UiPhase::displayed);
                    verify(coincident,L"R5 P1-1 rejection during one blank retains the last confirmed card");
                    verify(quiet(shifted) && quiet(shifted) && quiet(f) &&
                           hover.ui.stale(f,hash,UiPhase::displayed) && hover.ui.popupAppeared &&
                           !hover.scheduleRefresh(t+1s,false) && hover.uiDue(t+1115ms),
                           L"R5 P1-1 +50 vertical band on withdrawal rearms identical acquire");
                    auto graphic=before;
                    for(int y=510;y<635;++y)for(int x=450;x<580;++x)
                        graphic.data[size_t(y)*f.w+x]+=0x505050;
                    auto retry=std::make_unique<ScanState>(s);
                    auto steady=[&](const Frame& frame){
                        return !retry->ui.stale(frame,screen8(frame),UiPhase::displayed);
                    };
                    bool suppressed=retry->deferPopup(initial,t+175ms,Trigger::Popup) && retry->deferPopup(initial,t+345ms,Trigger::Popup) &&
                                    steady(graphic) && steady(f) && steady(f) && steady(f);
                    verify(suppressed && steady(graphic) && steady(graphic) && steady(f) &&
                           retry->ui.stale(f,hash,UiPhase::displayed) && retry->ui.popupAppeared &&
                           !retry->scheduleRefresh(t+1s,false) && retry->uiDue(t+1115ms),
                           L"R6 P1-1 unrelated +80 rectangle loses original strokes and rearms");
                    // Texture with more edges than the original card must
                    // not impose an impossible positive edge-gain threshold.
                    auto textured=before;
                    for(int y=342;y<802;++y)for(int x=360;x<680;++x)
                        if((x/72+y/72)%2)textured.data[size_t(y)*f.w+x]+=0x505050;
                    *retry=s;
                    verify(retry->deferPopup(initial,t+175ms,Trigger::Popup) && retry->deferPopup(initial,t+345ms,Trigger::Popup) &&
                           steady(textured) && steady(textured) && steady(f) &&
                           retry->ui.stale(f,hash,UiPhase::displayed) && retry->ui.popupAppeared,
                           L"R6 P1-1 re-hover survives a denser vacant texture");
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
                    UiSnapshot concurrent;
                    concurrent.begin(dim,screen8(dim),initial);
                    verify(Frame::sceneCut(screen8(dim),hash,25) &&
                           !concurrent.stale(f,hash,UiPhase::displayed) &&
                           concurrent.stale(f,hash,UiPhase::displayed) && concurrent.popupAppeared &&
                           !concurrent.coversArrival(initial) && concurrent.coversArrival(rows),
                           L"P1-A acquire card simultaneous with upper 270-row pan");
                    concurrent.begin(dim,screen8(dim),initial);
                    verify(!concurrent.stale(before,screen8(before),UiPhase::displayed) &&
                           !concurrent.stale(before,screen8(before),UiPhase::displayed),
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
                        waiting.automatic.pending=false;
                        held&=!waiting.deferPopup(found,at,Trigger::Popup) && waiting.popupAt!=Clock::time_point{};
                        UiAttempt request;
                        request.candidate.begin(f,hash,found,&waiting.ui);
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
                        held&=request.finish(waiting,found,at) && waiting.showingUi && callbacks==1;
                        if(!attempt)held&=!translated && !paints && !request.published && waiting.popupRetried &&
                            !waiting.uiDue(at+169ms) && waiting.ui.stale(f,hash,UiPhase::displayed) && waiting.ui.popupAppeared;
                        else held&=translated.has_value() && request.published && paints==1 &&
                            !waiting.popupRetried && waiting.popupAt==Clock::time_point{} &&
                            !waiting.ui.stale(f,hash,UiPhase::displayed);
                    }
                    verify(held,coin?L"P1-2 cached A-Q title and quantity wait for translated body":
                                     L"P1-B cached guides cannot commit until nameplate translation succeeds");
                    auto budget=std::make_unique<ScanState>(s);
                    UiAttempt failed;
                    verify(budget->deferPopup(initial,t+175ms,Trigger::Popup) && !budget->deferPopup(rows,t+345ms,Trigger::Popup) &&
                           !failed.canPublish(*budget,rows,initial) && failed.finish(*budget,rows,t+345ms) &&
                           budget->showingUi && !budget->uiDue(t+1s) &&
                           !budget->ui.stale(f,hash,UiPhase::displayed) &&
                           !budget->ui.stale(f,hash,UiPhase::displayed),L"P1-B one shared OCR and translation retry");
                }
                auto manualState=std::make_unique<ScanState>(s);
                auto& manual=*manualState;
                manual.manualStarted=true;
                manual.scheduleRefresh(t+60ms,false);
                verify(!s.uiDue(t+174ms) && !manual.manualDue(t+174ms) && manual.manualDue(t+175ms) &&
                       manual.deferPopup({},t+175ms,Trigger::Popup) && manual.showingUi &&
                       !manual.manualDue(t+344ms) && manual.manualDue(t+345ms) &&
                       !manual.deferPopup({},t+345ms,Trigger::Popup),L"P1-4 manual replacement waits and retries once");
                verify(!s.ui.coversArrival(initial) && s.ui.coversArrival(rows) &&
                       s.deferPopup(initial,t+175ms,Trigger::Popup) && s.showingUi && !s.uiDue(t+344ms) &&
                       s.ui.stale(f,hash,UiPhase::displayed) && s.ui.popupAppeared &&
                       s.uiDue(t+345ms) && !s.deferPopup(rows,t+345ms,Trigger::Popup) && s.showingUi,
                       L"P1-B old controls alone preserve arrival through retry");
                for(int steps:{coin?5:12,20,-20}){
                    UiSnapshot gradual;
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
                                sample.data[i]=x+shift<area.right()?f.data[i+shift]:before.data[i];
                            }else{
                                UINT32 color=0xff000000;
                                for(int k:{0,8,16})color|=(((before.data[i]>>k&255)*(steps-tick)+
                                                           (f.data[i]>>k&255)*tick)/steps)<<k;
                                sample.data[i]=color;
                            }
                        }
                        if(gradual.stale(sample,screen8(sample),UiPhase::displayed) && tick>=steps)
                            detected|=gradual.popupAppeared && gradual.coversArrival(rows);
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
                    UiSnapshot rolling;
                    rolling.begin(dim,screen8(dim),initial);
                    bool pan=rolling.stale(before,screen8(before),UiPhase::displayed);
                    bool arriving=rolling.stale(f,hash,UiPhase::displayed);
                    verify(Frame::sceneCut(screen8(dim),hash,25) && !pan && !arriving &&
                           rolling.stale(f,hash,UiPhase::displayed) && rolling.popupAppeared,
                           L"P1-3 localized nameplate survives 65-level background cut");
                    rolling.begin(dim,screen8(dim),initial);
                    verify(!rolling.stale(f,hash,UiPhase::displayed) &&
                           rolling.stale(f,hash,UiPhase::displayed) && rolling.popupAppeared,
                           L"P1-3 concurrent scene cut and nameplate");
                    verify(contains(L"鹿目まどか") && std::ranges::all_of(initial,[&](const Block& b){return guideRow(b.box,v);}),
                           L"guide-only to nameplate");
                    if(hasFixture(folder/L"18_gacha_result_afterimage.jpg")){
                        auto result=Frame::load(folder/L"18_gacha_result_afterimage.jpg");
                        UiSnapshot snap;
                        snap.begin(f,hash,rows);
                        verify(snap.stale(result,screen8(result),UiPhase::displayed) &&
                               (snap.replaced || snap.newModal(result) || snap.changedHud(result,UiPhase::displayed)),
                               L"18 reveal retires on result");
                    }
                }else verify(contains(coin?L"A-Qチップ":L"称号"),L"hover OCR");
            }
            if(id.starts_with(L"06_")){
                auto smallFrame=scaled6(f,400);
                Blocks previous{{3,{138,213,54,10},L"前のポイント",{}}};
                splitGuides(smallFrame,smallFrame.rect(),previous);
                int lost=0;
                if(previous.size()==1){
                    auto box=previous.front().box;
                    for(int y=213;y<223;++y)for(int x=159;x<192;++x)
                        if(luminance(smallFrame.data[size_t(y)*400+x])>=155)
                            lost+=x<box.x || x>=box.right() || y<box.y || y>=box.bottom();
                }
                verify(previous.size()==1 && previous.front().box.x<=159 && previous.front().box.right()>=192 && !lost,
                       L"P2-2 node-map validated caption loses zero lit pixels");
                auto layer=render();
                for(auto [ja,x,w]:std::initializer_list<std::tuple<Str,int,int>>{
                    {L"前のポイント",793,167},{L"階層移動",1082,117},{L"記憶の光詳細",1278,173}}){
                    auto b=find(ja);
                    verify(b && b->box.x<=x+6 && b->box.right()>=x+w-6 &&
                           coveredGlyphs(f,layer,{x,1074,w,39}) && clear8(layer,{x-62,1070,57,44}),L"6 "+ja);
                }
            }
            if(id.starts_with(L"07_")){
                int count=0;
                for(const auto& b:rows)if(b.box.x>v.w/2 && b.box.y<v.h*8/10 &&
                    captionStyle(b,f,v,cfg)==TextStyle::Leading && b.lines.size()==1)++count;
                Blocks titles;
                for(size_t index=0;index+1<rows.size() && rows[index].leading;index+=2){
                    const auto& b=rows[index];
                    titles.push_back(b);
                    titles.back().leading=false;
                    titles.back().singleLine=true;
                }
                splitResultLabels(f,v,titles);
                verify(titles.size()==5 && std::ranges::all_of(titles,&Block::leading),L"P2-F standalone roster titles");
                auto standalone=rows;
                std::ranges::reverse(standalone);
                for(auto& b:standalone){b.leading=false;b.singleLine=true;}
                splitResultLabels(f,v,standalone);
                verify(std::ranges::count(standalone,true,&Block::leading)==10 &&
                       std::ranges::all_of(standalone,[](const Block& b){return b.leading==(b.ja!=L"次へ");}),
                       L"P2-F all ten standalone titles and names align independent of detection order");
                verify(count==10 && find(L"次へ") && !find(L"次へ")->leading,L"7 five leading title/name pairs only");
            }
            if(id.starts_with(L"08_") || id.starts_with(L"13_") || id.starts_with(L"22_")){
                auto layer=render();
                auto header=find(id.starts_with(L"08_")?L"メインクエスト":id.starts_with(L"13_")?L"ミッション":L"スクラッチ");
                verify(header && header->box.x>=128 && clear8(layer,{30,18,91,70}),L"22 arrow and divider untouched");
                if(id.starts_with(L"08_")){
                    Str title=id.starts_with(L"08_mainquest_madoka")?L"마법소녀 마도카☆마기카":L"마법소녀 소라나☆마기카";
                    auto sub=std::ranges::find(rows,title,&Block::ko);
                    verify(sub!=rows.end() && sub->noErase && !clear8(layer,sub->box) && clear8(layer,{0,204,2000,272}) &&
                           !contains(L"房法") && !contains(L"麦が"),L"8 single subtitle below uncovered carousel");
                    if(sub!=rows.end()){
                        int width=0;
                        int y=sub->box.y+sub->box.h/2;
                        for(int x=0;x<f.w;++x)width+=layer.data[size_t(y)*f.w+x]!=0;
                        verify(width>155 && width<360,L"Polish B measured subtitle padding");
                    }
                    if(model==L"5s")verify(mouseSweep(f),L"P2-2 full mouse sweep 181 heights x 13 endpoints");
                    auto tiny=scaled6(f,320);
                    Blocks merged{{3,{173,171,59,7},L"クエスト選択",{}}};
                    splitGuides(tiny,tiny.rect(),merged);
                    verify(merged.size()==1 && merged.front().box.x>=203 && merged.front().box.right()>=229,
                           L"P2-4 low-resolution independent mouse component");
                    Blocks equal{{3,{173,171,54,7},L"クエスト選択",{}}};
                    splitGuides(tiny,tiny.rect(),equal);
                    verify(equal.size()==1 && equal.front().box.x>=203 && equal.front().box.right()>=227,
                           L"P2-E equality at mouse left edge protects x196 through x202");
                    for(int width:{320,384}){
                        auto reduced=scaled6(f,width);
                        int x=width==320?173:208;
                        int y=reduced.h*guideInkTop/1000,endY=reduced.h*guideInkEnd/1000;
                        int mouse=width==320?196:234,afterMouse=width==320?203:243;
                        int first=width==320?222:278,last=width==320?234:278;
                        int clipped=0,observed=0;
                        bool caption=true;
                        for(int end=first;end<=last;++end){
                            Blocks group{{3,{x,y,end-x,endY-y},L"クエスト選択",{}}};
                            splitGuides(reduced,reduced.rect(),group);
                            if(group.size()!=1){caption=false;continue;}
                            auto box=group.front().box;
                            caption&=box.x>=afterMouse && box.x<=afterMouse+6 && box.right()>=end-2;
                            for(int j=y;j<endY;++j)for(int i=mouse;i<afterMouse;++i){
                                if(luminance(reduced.data[size_t(j)*width+i])<199)continue;
                                ++observed;
                                clipped+=i>=box.x && i<box.right();
                            }
                        }
                        verify(caption && observed>0 && clipped==0,L"P2-2 mouse pixels clipped "+
                               std::to_wstring(clipped)+L"/"+std::to_wstring(observed)+L" at "+std::to_wstring(width));
                    }
                    verify(find(L"クエスト選択") && clear8(layer,{1210,1070,61,45}),L"6 mouse glyph");
                }else if(id.starts_with(L"13_")){
                    auto tab=find(L"期間限定");
                    verify(tab && tab->box.x>=100 && clear8(layer,{35,590,60,79}) && find(L"チャレンジ") &&
                           find(L"デイリー") && !contains(L"ディリー"),L"13 sidebar and star");
                    verify(find(L"あと2日23時間") && find(L"挑戦") && !contains(L"挑戦\n"),L"13 independent countdown");
                }
            }
            if(id.starts_with(L"09_")){
                auto layer=render();
                auto attr=find(L"推奨属性");
                verify(find(L"パーティ") && find(L"推奨") && attr && attr->ko==L"추천 속성" && attr->box.x>=1428 &&
                       clear8(layer,{1030,457,54,166}) && clear8(layer,{1290,460,135,165}),L"9 swords, values and dividers");
            }
            if(id.starts_with(L"10_")){
                auto panel=f.dualBubble(v);
                auto ink=f.speechInkBounds(panel);
                auto moving=f;
                fill8(moving,{1240,148,152,143},0xff101020);
                auto state=std::make_unique<ScanState>();
                auto& s=*state;
                s.observePanel(f,panel);
                UiSnapshot snap;
                snap.begin(f,screen8(f),rows);
                verify(panel.w && ink.x>=panel.x && ink.right()<=panel.right() && !s.observePanel(moving,moving.speechPanel(v)) &&
                       !snap.grew(moving) && !snap.grew(moving) && contains(L"なんの話"),L"10 moving wall outside dual speech ink");
                auto jitter=f;
                fill8(jitter,{panel.x-10,164,11,120},0xfff8eee2);
                verify(jitter.dualBubble(v)!=panel && !snap.grew(jitter),L"10 one-step panel jitter");
                bool jitterFree=true;
                for(int i=0;i<20;++i){
                    auto& sample=i%2?f:jitter;
                    jitterFree&=!s.observePanel(sample,sample.speechPanel(v));
                }
                verify(jitterFree,L"P2-1 alternating panel keeps fixed hash grid");
                auto contracted=f;
                fill8(contracted,{panel.x,panel.y,30,panel.h},0xff302030);
                auto inner=contracted.dualBubble(v);
                verify(inner.x-panel.x==30 && !s.observePanel(contracted,inner) && !snap.grew(contracted) &&
                       !s.observePanel(f,panel),L"P2-C 30px contraction keeps common interior");
                fill8(jitter,panel,0xff141414);
                verify(snap.grew(jitter),L"10 actual panel loss");
            }
            if(id.starts_with(L"14_")){
                for(int width:{320,333,336,352,363,368,369,384,432,443,640,656,720,800,864,1024,1280,1920,3840}){
                    auto smallFrame=scaled6(f,width);
                    verify(foreground(smallFrame,smallFrame.rect()).reward==RewardPanel::Player,
                           L"P2-D scaled snowy rails "+std::to_wstring(width));
                }
            }
            if(id.starts_with(L"11_") || id.starts_with(L"17_")){
                auto centered=[&](Str text){
                    auto b=find(text);
                    if(!b || b->leading)return false;
                    auto word=*b;
                    word.ko=L"가";
                    RefreshLayer layer;
                    if(!drawCached(layer,f,{word},cfg))return false;
                    auto r=word.box;
                    int left=r.right(),right=r.x;
                    for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
                        if((layer.textLayer.data[size_t(y)*f.w+x]>>24)>160){left=std::min(left,x);right=std::max(right,x);}
                    return left<right && abs(left+right-r.x-r.right())<r.w/4;
                };
                verify(id.starts_with(L"11_")?centered(L"詳細"):centered(L"1回引く") && centered(L"10回引く"),
                       L"P2-5 non-roster gold labels stay centered");
            }
            if(id.starts_with(L"11_") || id.starts_with(L"21_")){
                bool home=id.starts_with(L"21_");
                auto label=find(home?L"受取":L"弱点属性");
                verify(home?(guideLayout(f,v)==GuideLayout::Home && !contains(L"ほどかマキカ")):front.close,L"11/21 anchor");
                if(!label){verify(false,L"tracked ink missing");continue;}
                UiSnapshot snap;
                snap.begin(f,screen8(f),rows);
                bool stable=true;
                for(int i=0;i<6;++i){
                    auto moving=f;
                    auto r=label->box;
                    // Change the background under a fixed glyph without touching
                    // the bright cores, then sweep a high-contrast patch nearby.
                    for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x){
                        auto& p=moving.data[size_t(y)*f.w+x];
                        if(luminance(p)<125 && x%3==0)p+=0x444444;
                    }
                    for(int x=640;x<1020;x+=8+i*2)fill8(moving,{x,445,5,140},0xffeeeeee);
                    stable&=!snap.stale(moving,screen8(moving),UiPhase::autoRequest) && !snap.popupAppeared;
                    stable&=!snap.stale(moving,screen8(moving),UiPhase::displayed) && !snap.popupAppeared && !snap.collectionMoved;
                }
                verify(stable,L"11/21 stable ink through animated background");
                if(!home){
                    auto falsePanel=f;
                    fill8(falsePanel,{266,167,288,127},0xfff6eedd);
                    auto scanned=engine.scan(falsePanel,v,storyLayout(cfg,falsePanel,v),true).value();
                    UiSnapshot modal;
                    modal.begin(falsePanel,screen8(falsePanel),rows);
                    auto observer=std::make_unique<ScanState>();
                    verify(!observer->observePanel(falsePanel,{224,141,326,159}) && foreground(falsePanel,v).close && !falsePanel.dualBubble(v).w && !falsePanel.speechPanel(v).w &&
                           !snap.grew(falsePanel) && !modal.grew(f) &&
                           !snap.stale(falsePanel,screen8(falsePanel),UiPhase::autoRequest) &&
                           std::ranges::find(scanned,L"敵情報",&Block::ja)!=scanned.end() &&
                           std::ranges::find(scanned,L"弱点属性",&Block::ja)!=scanned.end(),
                           L"P1-C modal owns pale speech-like patch and full OCR");
                    bool held=true;
                    for(int phase=0;phase<8;++phase){
                        auto stripes=f;
                        for(int y=993;y<1042;++y)for(int x=270;x<319;++x)
                            stripes.data[size_t(y)*f.w+x]=((x+phase*4)%8)<4?0xfffafafa:0xff222222;
                        held&=!snap.stale(stripes,screen8(stripes),UiPhase::autoRequest);
                    }
                    verify(held,L"P1-5 periodic stripes beside enemy caption cannot cancel");
                }else{
                    for(int width:{320,368,432}){
                        auto reduced=scaled6(f,width);
                        auto slot=Roi{.123,.507,.033,.039}.pixels(reduced.rect());
                        verify(collectionCycle(reduced,reduced,slot,false) && collectionCycle(reduced,reduced,slot,true),
                               L"P1-D averaged left Home reacquires "+std::to_wstring(width));
                    }
                    auto chapter=find(L"3章スタート");
                    auto layer=render();
                    verify(chapter && chapter->box.right()>=1778 && coveredGlyphs(f,layer,{1694,383,84,26}),
                           L"Polish A full chapter link including tail and chevron");
                    auto bright=f;
                    auto area=label->box;
                    for(int y=area.y;y<area.bottom();++y)for(int x=area.x;x<area.right();++x){
                        auto& p=bright.data[size_t(y)*f.w+x];
                        if(luminance(p)<125)p+=0x464646;
                    }
                    auto homeScan=std::make_unique<ScanState>();
                    auto& homeState=*homeScan;
                    homeState.route=ScanRoute::Full;
                    homeState.screen=screen8(f);
                    bool skip=false;
                    homeState.observeUi(f,v,homeState.screen,t,false,skip);
                    homeState.initialized=homeState.showingUi=true;
                    homeState.ui.begin(f,homeState.screen,rows);
                    auto shown=rows;
                    for(auto& b:shown)if(b.ko.empty())b.ko=L"번역";
                    homeState.ui.published(shown);
                    verify(!homeState.observeUi(bright,v,screen8(bright),t+25ms,false,skip) &&
                           !homeState.discontinuity(bright,screen8(bright),false),L"P1-6 Home background +70 preserves cores");
                    fill8(bright,area,0xff191919);
                    auto hash=screen8(bright);
                    bool change=homeState.observeUi(bright,v,hash,t+50ms,false,skip);
                    bool hard=homeState.discontinuity(bright,hash,false);
                    auto kept=homeState.ui.retireChanged();
                    verify(change && !hard && kept && kept->size()+1==rows.size() &&
                           std::ranges::find(*kept,L"受取",&Block::ja)==kept->end(),L"P1-6 retire only collection label");
                    if(kept){
                        homeState.ui.begin(bright,hash,*kept);
                        homeState.screen=hash;
                        fill8(bright,area,0xff5f5f5f);
                        bool quiet=true;
                        for(int n=0;n<4;++n)quiet&=!homeState.observeUi(bright,v,screen8(bright),t+100ms,false,skip);
                        auto restored=screen8(f);
                        verify(quiet && !homeState.observeUi(f,v,restored,t+125ms,false,skip) &&
                               homeState.observeUi(f,v,restored,t+150ms,false,skip) && homeState.ui.popupAppeared &&
                               homeState.ui.coversArrival(rows) && !homeState.ui.coversArrival(*kept) &&
                               !homeState.discontinuity(f,restored,false) && !homeState.scheduleRefresh(t+150ms,false) &&
                               homeState.uiDue(t+300ms),L"P1-D Home reappears after replacement without background trigger");
                        UiSnapshot missed;
                        missed.begin(f,restored,*kept);
                        verify(!missed.stale(f,restored,UiPhase::displayed) && !missed.stale(f,restored,UiPhase::displayed),
                               L"P1-D unchanged slot cannot schedule an endless OCR loop");
                        homeState.ui.begin(f,restored,rows);
                        verify(!homeState.ui.stale(f,restored,UiPhase::displayed),L"P1-D collection reacquired");
                    }
                }
                auto gone=f;
                fill8(gone,label->box,0xff151515);
                verify(snap.stale(gone,screen8(gone),UiPhase::autoRequest) && (!home || snap.collectionMoved),L"11/21 real loss");
            }
            if(story){
                bool six=id.starts_with(L"15_");
                auto body=std::ranges::find(rows,1,&Block::kind);
                verify(body!=rows.end() && body->lines.size()==(six?6u:4u) &&
                       (six?(contains(L"9月16日") && contains(L"シュガースター船内")):contains(L"\n9:33\n")),L"15/16 all source lines");
                if(body==rows.end())continue;
                body->ko=six?L"9월 16일\n10:45\n엔젤 래더\n고도 5만 킬로미터 지점\n고궤도 정거장 달행 출발 게이트\n슈가스타 선내":
                             L"9월 18일\n9:33\n달 궤도상\n고도 500킬로미터 지점";
                RefreshLayer layer;
                bool spaced=drawCached(layer,f,{*body},cfg);
                int previous=0;
                for(auto r:body->lines){
                    int y=r.y+r.h/2;
                    spaced&=y-previous>60 && !clear8(layer.textLayer,{700,y-15,600,30}) &&
                            clear8(layer.textLayer,{700,y-42,600,9});
                    previous=y;
                }
                // The screen capture includes a bright mouse pointer beside the
                // text. It must survive, unlike every high-luminance glyph core.
                auto cursor=six?Rect{1436,542,21,28}:Rect{1166,530,19,26};
                verify(clear8(*layer.composite,cursor),L"15/16 mouse pointer untouched");
                auto band=narrationBand.pixels(v);
                bool erased=true;
                for(int y=band.y;y<band.bottom();++y)for(int x=band.x;x<band.right();++x){
                    if(x>=cursor.x && x<cursor.right() && y>=cursor.y && y<cursor.bottom())continue;
                    auto i=size_t(y)*f.w+x;
                    if(luminance(f.data[i])>=199 && (layer.composite->data[i]>>24)<250)erased=false;
                }
                verify(spaced,L"15/16 original pitch");
                verify(erased,L"15/16 complete erasure");
            }
            if(id.starts_with(L"17_") || id.starts_with(L"19_")){
                auto desc=std::ranges::find_if(rows,[](const Block& b){return b.ja.contains(L"開催期間");});
                bool first=id.starts_with(L"17_");
                verify(desc!=rows.end() && desc->box.bottom()<=bannerBody.pixels(v).bottom() &&
                       !desc->ja.contains(L"60%") && find(L"10回引く") && find(L"ガチャの切替") &&
                       (first?(find(L"★4以上1体確定") && find(L"選択したキオク獲得まで") && contains(L"5確率60%")):
                              bool(find(L"ピックアップ獲得まで"))),L"17 separate badges, header, guide and buttons");
                if(first){
                    auto layer=render();
                    verify(contains(L"ボーナスガチャ") && !clear8(layer,{1146,363,39,25}),L"17 bright promo prefix");
                    continue;
                }
                auto badge=find(L"PU率60%");
                verify(badge && badge->ko==L"픽업 60%" && badge->clipped && badge->singleLine,
                       L"17 pickup rate occupies its own badge");
                auto page=BannerPage::read(f,v);
                auto on=std::ranges::count_if(page.scroll,[](int n){return n>=30;});
                auto flash=f;
                fill8(flash,{1090,306,697,121},0xfffafafa);
                fill8(flash,{1804,306,120,121},0xffd9bd70);
                auto next=BannerPage::read(flash,v);
                verify(on>=10 && on<=15 && !page.changed(next) && page.scroll==next.scroll,L"19 isolated gold thumb, promo flash");
                auto moved=f;
                for(int y=305;y<345;++y)for(int x=1796;x<1802;++x)
                    std::swap(moved.data[size_t(y)*f.w+x],moved.data[size_t(y+42)*f.w+x]);
                auto flare=f;
                fill8(flare,{1796,357,6,12},0xfff1b555);
                auto flooded=f;
                fill8(flooded,{1796,305,6,83},0xfff1b555);
                verify(!page.scrollChanged(BannerPage::read(flare,v)) &&
                       !page.scrollChanged(BannerPage::read(flooded,v)),L"P1-7 warm promo on rail is not displacement");
                auto nudged=f;
                for(int y=305;y<351;++y)for(int x=1796;x<1802;++x)
                    nudged.data[size_t(y)*f.w+x]=f.data[size_t(y<311?y+40:y-6)*f.w+x];
                for(int width:{320,329,338,352,640}){
                    auto a=scaled6(f,width),b=scaled6(moved,width);
                    auto before=BannerPage::read(a,a.rect()),after=BannerPage::read(b,b.rect());
                    auto warm=scaled6(flare,width);
                    verify(!before.scrollChanged(BannerPage::read(warm,warm.rect())),
                           L"P2-B scaled flash rejected "+std::to_wstring(width));
                    if(width==320 || width==338 || width==352){
                        auto smallMove=scaled6(nudged,width);
                        auto shifted=BannerPage::read(smallMove,a.rect());
                        UiSnapshot compact;
                        compact.begin(a,screen8(a),{});
                        verify(before.scrollShift(shifted)==2 && compact.isBanner() &&
                               !compact.stale(smallMove,screen8(smallMove),UiPhase::displayed) &&
                               compact.stale(smallMove,screen8(smallMove),UiPhase::displayed) && !compact.replaced,
                               L"P2-B confirm subpixel thumb after two observations "+std::to_wstring(width));
                        compact.begin(a,screen8(a),{});
                        verify(!compact.stale(smallMove,screen8(smallMove),UiPhase::displayed) &&
                               !compact.stale(a,screen8(a),UiPhase::displayed) &&
                               !compact.stale(warm,screen8(warm),UiPhase::displayed) &&
                               !compact.stale(warm,screen8(warm),UiPhase::displayed),
                               L"P2-B transient shift and warm glint stay quiet "+std::to_wstring(width));
                    }
                    verify(before.bins>0 && before.bins<=28 && before.scrollChanged(after),
                           L"P1-7 scaled thumb displacement "+std::to_wstring(width));
                }
                UiSnapshot snap;
                snap.begin(f,screen8(f),rows);
                verify(!snap.stale(flash,screen8(flash),UiPhase::autoRequest) &&
                       snap.stale(moved,screen8(moved),UiPhase::autoRequest) && !snap.replaced,
                       L"19 discard in-flight scroll only");
                verify(page.scrollChanged(BannerPage::read(moved,v)) && snap.isBanner() &&
                       snap.stale(moved,screen8(moved),UiPhase::displayed) && !snap.replaced,L"19 scroll refresh without blank");
            }
        }
    }
}
}
