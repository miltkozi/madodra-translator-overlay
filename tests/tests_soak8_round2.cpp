#include "video8.h"

namespace md {
namespace {
constexpr auto start=Clock::time_point{}+10s;
constexpr int widths[]={3840,1920,1280,960,640,320};
Block label(Rect box,Str text){return {BlockKind::Ui,box,std::move(text),L"번역",{box}};}

void publish(ScanState& s,const Frame& f,const Blocks& rows,Clock::time_point now){
    auto h=screen8(f);
    UiAttempt scan(s.ticket(ManualTrigger::Ordinary,false));
    scan.candidate.begin(f,h,rows,&s.anchors.ui);
    require(!scan.candidate.stale(f,h,UiPhase::autoRequest,s.route==ScanRoute::Skills) &&
            scan.canPublish(s,rows,rows),"unpublishable soak fixture");
    scan.commit(s,rows,rows,f.rect(),now);
    scan.finish(s,rows,now);
    s.initialized=true;
    s.anchors.screen=h;
}

void skillBands(TestSuite& suite){
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    s.route=ScanRoute::Skills;
    auto fOwner=load8(52457);
    const auto& f=*fOwner;
    auto v=f.rect();
    auto& watch=s.anchors.skills;
    auto upper=label({1660,365,517,66},L"隣接光ダメージ[強]");
    auto lower=label({2714,1811,810,83},L"隣接呪い[強]");
    Blocks rows{upper};
    s.scheduler.automatic.changed(start,true);
    bool ok=true;
    int publishes=0;
    for(int i=0;i<3;++i){
        auto t=start+180ms*i;
        ok&=s.uiDue(t);
        watch.started(t);
        s.scheduler.automatic.pending=false;
        if(i==1)rows.push_back(lower);
        if(watch.needsConfirmation(rows,v,t)){
            ok&=i<2;
            s.scheduler.automatic.changed(t);
        }else{
            publish(s,f,rows,t);
            ++publishes;
        }
    }
    suite.test(ok && publishes==1 && watch.banner.displayed && watch.ultimate.displayed &&
               !watch.banner.provisional && !watch.ultimate.provisional,L"R2 P1-1 A, A+B, A+B commits both on poll three");
    s.reset(false);
    s.route=ScanRoute::Skills;
    rows={upper};
    auto pending=[&](int n){return watch.needsConfirmation(rows,v,start+n*1ms);};
    bool expired=pending(0) && pending(601) && !pending(781);
    rows.front().box.x+=120;
    expired&=pending(790);
    s.clearAfterScan(true,start+800ms);
    bool empty=pending(810);
    watch.retryMissingTitle({label({2766,2050,243,96},L"スキップ")},v);
    bool absent=pending(820);
    watch.detached(start+830ms);
    suite.test(expired && empty && absent && pending(840) && !pending(1020),
               L"R2 P2-1 elapsed lifetime, relocation, empty OCR, guides and detachment invalidate provisional reads");
}

void slowSkillPolls(TestSuite& suite){
    auto f=*load8(52457);
    auto v=f.rect();
    auto upper=label({1660,365,517,66},L"隣接光ダメージ[強]");
    auto lower=label({2714,1811,810,83},L"隣接呪い[強]");
    auto run=[&](int poll,bool two,bool delayed){
        auto state=std::make_unique<ScanState>();
        auto& s=*state;
        auto& watch=s.anchors.skills;
        s.route=ScanRoute::Skills;
        s.scheduler.automatic.changed(start,true);
        CaptureCadence cadence;
        auto t=start;
        Blocks rows{upper};
        for(int n=0;n<4;++n){
            auto pass=cadence.begin(t,poll,0);
            bool skip=false;
            s.observeUi(f,v,screen8(f),t,false,skip);
            if(!pass.analyze || !s.uiDue(t) || !s.canScanUi(f,v,t))return false;
            watch.started(t);
            s.scheduler.automatic.pending=false;
            if(two && n==1)rows.push_back(lower);
            if(!watch.needsConfirmation(rows,v,t)){
                if(n!=(two?2:1))return false;
                publish(s,f,rows,t);
                return watch.banner.displayed && watch.ultimate.displayed.has_value()==two &&
                       watch.confirmationWake(t,cadence.analysisAt)==t+poll*1ms;
            }
            s.scheduler.automatic.changed(t);
            cadence.analysisAt=watch.confirmationWake(t,cadence.analysisAt);
            if(cadence.wake(t,0,false)!=t+180ms || s.uiDue(t+179ms))return false;
            t=delayed?t+poll*1ms:cadence.analysisAt;
        }
        return false;
    };
    suite.test(run(400,true,false) && run(400,true,true),L"R3 P1-1 400 ms two bands, including delayed 0/400/800 ms polls");
    suite.test(run(700,false,false) && run(2000,false,false),L"R3 P1-1 single unknown confirms at +180 ms under 700/2000 ms polling");

    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    s.route=ScanRoute::Skills;
    auto& watch=s.anchors.skills;
    auto old=label({2706,1803,822,99},L"インフィニットチアーズ");
    watch.changed(f,v,start);
    watch.started(start);
    publish(s,f,{old},start);
    auto brightOwner=load8(52460);
    const auto& bright=*brightOwner;
    auto copy=watch;
    Blocks part{label({2757,1809,763,91},L"フィニットチアーズ")};
    bool recovered=copy.needsConfirmation(part,v,start+490ms) && part.front().ja==old.ja;
    suite.test(recovered && copy.flashRegion(bright,v,start+499ms)==old.box &&
               !copy.flashRegion(bright,v,start+501ms).w,L"R3 P2-3 fragment at +490 ms cannot renew exposure");
    fill8(f,old.box,0xff121212);
    Rect r{2320,1803,350,99};
    fill8(f,r,0xff141414);
    for(int x=r.x+10;x<r.right()-10;x+=20)fill8(f,{x,r.y+20,8,52},0xfffafafa);
    Blocks rows{label(r,L"隣接呪い[強]")};
    auto see=[&](Clock::time_point t){
        bool skip=false;
        auto h=screen8(f);
        if(s.observeUi(f,v,h,t,false,skip))s.scheduleRefresh(t,false);
        s.anchors.screen=h;
        return s.uiDue(t);
    };
    auto at=start+40ms;
    bool consumed=see(at) && watch.titleGone && !watch.ultimate.displayed;
    watch.started(at);
    bool waiting=watch.needsConfirmation(rows,v,at);
    s.scheduler.automatic.changed(at);
    bool quiet=!s.uiDue(at+1ms) && !see(at+25ms) && !watch.titleGone && !see(at+179ms);
    bool ready=see(at+180ms);
    watch.started(at+180ms);
    if(ready && !watch.needsConfirmation(rows,v,at+180ms))publish(s,f,rows,at+180ms);
    suite.test(consumed && waiting && quiet && watch.ultimate.displayed && watch.ultimate.displayed->box==r,
               L"R3 P1-2 F52457 old x2706 disappears once, stable x2320 confirms after 180 ms");
}

void retireCinematicPlate(TestSuite& suite){
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    auto f=*load8(52457);
    auto v=f.rect();
    s.route=ScanRoute::Skills;
    auto& watch=s.anchors.skills;
    auto old=label({2706,1803,822,99},L"インフィニットチアーズ");
    auto upper=label({1660,365,517,66},L"隣接光ダメージ[強]");
    auto skip=label({2766,2050,243,96},L"スキップ");
    auto pause=label({3572,2050,236,96},L"一時停止");
    Blocks shown{old,upper,skip,pause};
    Config cfg;
    RefreshLayer layer;
    bool ok=drawCached(layer,f,shown,cfg) && !clear8(*layer.image(),old.box);
    watch.changed(f,v,start);
    watch.started(start);
    publish(s,f,shown,start);
    fill8(f,old.box,0xff121212);
    Rect replacement{2320,1803,350,99};
    for(int x=replacement.x+10;x<replacement.right()-10;x+=20)
        fill8(f,{x,replacement.y+20,8,52},0xfffafafa);
    int publications=0;
    bool skipUi=false;
    for(int poll=0;poll<5;++poll){
        auto at=start+40ms+poll*180ms;
        auto h=screen8(f);
        bool visual=s.observeUi(f,v,h,at,false,skipUi);
        bool cut=s.discontinuity(f,h,false);
        // Worker::classifyFrame publishes the retired layer before processUi
        // can return early on an inconclusive replacement.
        if(!cut)if(auto kept=s.retireLabels()){
            ++publications;
            RefreshLayer staged;
            ok&=kept->size()==3 && drawCached(staged,f,*kept,cfg);
            layer=std::move(staged);
        }
        if(visual || cut)s.scheduleRefresh(at,cut);
        s.anchors.screen=h;
        ok&=!cut && s.uiDue(at);
        watch.started(at);
        Blocks found{upper,skip,pause,label(replacement,poll%2?L"隣接呪い[強]":L"隣接暗闇[強]")};
        ok&=watch.needsConfirmation(found,v,at);
        s.scheduler.automatic.changed(at);
        auto pixels=layer.snapshot();
        ok&=pixels && clear8(*pixels,old.box) && clear8(*pixels,replacement) &&
            !clear8(*pixels,upper.box) && !clear8(*pixels,skip.box) && !clear8(*pixels,pause.box);
    }
    suite.test(ok && publications==1 && !watch.ultimate.displayed && watch.banner.displayed,
               L"R4 P1-3 F52457 pruned pixels preserve guides and upper skill through five unconfirmed replacements");
}

void battleFlash(TestSuite& suite){
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    s.route=ScanRoute::Skills;
    auto baseOwner=load8(52457);
    const auto& base=*baseOwner;
    auto v=base.rect();
    Blocks rows{label({2706,1803,822,99},L"インフィニットチアーズ"),
                label({2766,2050,243,96},L"スキップ"),label({3572,2050,236,96},L"一時停止")};
    Config cfg;
    cfg.bgRefresh=2;
    RefreshLayer layer;
    bool ok=drawCached(layer,base,rows,cfg);
    auto t=layer.refreshedAt();
    bool skip=false;
    s.observeUi(base,v,screen8(base),t,false,skip);
    publish(s,base,rows,t);
    auto last=layer.regions().front().samples;
    for(int id:{52458,52459,52460}){
        auto fOwner=load8(id);
        const auto& f=*fOwner;
        auto at=t+(id-52457)*33ms;
        auto hash=screen8(f);
        bool visual=s.observeUi(f,v,hash,at,false,skip);
        bool cut=s.discontinuity(f,hash,false);
        if(visual || cut)s.scheduleRefresh(at,cut);
        s.anchors.screen=hash;
        auto painted=s.refreshFrame(layer,f,false,at,Clock::time_point::max());
        auto& current=layer.regions().front().samples;
        suite.test(ok && !cut && !s.anchors.skills.titleGone && painted && current!=last &&
                   layer.refreshedAt()==at,L"R2 P1-5 live battle flash repaint F"+std::to_wstring(id));
        last=current;
    }
    auto dismissed=base;
    fill8(dismissed,rows.front().box,0xff151515);
    auto brightOwner=load8(52460);
    const auto& bright=*brightOwner;
    suite.test(!s.refreshFrame(layer,dismissed,false,t+132ms,Clock::time_point::max()) &&
               !s.refreshFrame(layer,bright,false,t+600ms,Clock::time_point::max()),
               L"R2 P1-5 dismissed or expired skill cannot borrow flash protection");
}

// Keep the original publication for the duration of each short slide.
// Includes the other command and guide boxes from the same OCR capture.
void movingPlate(TestSuite& suite,int width,int first){
    const bool cinema=first==52445;
    const int last=cinema?52448:52267;
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    s.route=ScanRoute::Skills;
    auto frame=[&](int id){return scaled8(load8(id),width);};
    auto baseOwner=frame(first);
    const auto& base=*baseOwner;
    auto v=base.rect();
    auto rows=cinema?Blocks{
        {BlockKind::Ui,{2722,1810,810,87},L"インフィニットチアーズ",L"인피니트 치어스"},
        {BlockKind::Ui,{2766,2050,243,96},L"スキップ",L"건너뛰기"},
        {BlockKind::Ui,{3572,2050,236,96},L"一時停止",L"일시 정지"}}:Blocks{
        {BlockKind::Ui,{1593,358,630,67},L"フローズントライデント",L"프로즌 트라이던트"},
        {BlockKind::Ui,{3071,1841,185,60},L"通常攻撃",L"일반 공격"},
        {BlockKind::Ui,{3451,1661,202,58},L"戦闘スキル",L"전투 스킬"},
        {BlockKind::Ui,{3301,2050,126,96},L"倍速",L"배속"},
        {BlockKind::Ui,{3572,2050,236,96},L"一時停止",L"일시 정지"}};
    for(auto& b:rows)b.lines={b.box};
    auto shown=scaledRows8(std::move(rows),{0,0,3840,2160},v);
    auto original=shown.front().box;
    Config cfg;
    cfg.bgRefresh=2;
    RefreshLayer layer;
    require(drawCached(layer,base,shown,cfg),"moving plate render");
    auto t=layer.refreshedAt();
    bool skip=false;
    s.observeUi(base,v,screen8(base),t,false,skip);
    s.anchors.skills.started(t);
    publish(s,base,shown,t);
    auto samples=layer.regions().front().samples;
    for(int id=first+1;id<=last;++id){
        auto fOwner=frame(id);
        const auto& f=*fOwner;
        auto at=t+(id-first)*1000ms/30;
        auto h=screen8(f);
        bool visual=s.observeUi(f,v,h,at,false,skip);
        bool cut=s.discontinuity(f,h,false);
        if(visual || cut)s.scheduleRefresh(at,cut);
        s.anchors.screen=h;
        auto plate=s.anchors.skills.activePlate(f,v,at);
        bool retained=!cut && !s.retireLabels() && plate==original && s.anchors.ui.canRepaint(f,plate);
        auto painted=s.refreshFrame(layer,f,false,at,Clock::time_point::max());
        auto& current=layer.regions().front().samples;
        auto name=L" F"+std::to_wstring(first)+L" to F"+std::to_wstring(id)+L" "+std::to_wstring(width)+L"w";
        suite.test(retained && painted && current!=samples && layer.refreshedAt()==at,
                   L"R7 P2-1 moving plate repaints"+name);
        samples=current;
        int x=original.x+original.w*5/6;
        auto clipped=f;
        fill8(clipped,{x,original.y,original.right()-x,original.h},0xff404040);
        suite.test(!s.anchors.ui.canRepaint(clipped,plate),L"R7 P2-1 moving plate missing suffix veto"+name);
    }
}

// The fragment read during the flash never owns the layer. Exercise both
// analysis and refresh against the original F52468 publication throughout.
void retainedFlash(TestSuite& suite,int width){
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    s.route=ScanRoute::Skills;
    auto& watch=s.anchors.skills;
    auto frame=[&](int id){return scaled8(load8(id),width);};
    auto baseOwner=frame(52468);
    const auto& base=*baseOwner;
    auto v=base.rect();
    auto read=[&](Rect r,Str name){
        return scaledRows8({label(r,std::move(name)),label({2766,2050,243,96},L"スキップ"),
                            label({3572,2050,236,96},L"一時停止")},{0,0,3840,2160},v);
    };
    auto shown=read({2713,1810,808,87},L"インフィニットチアーズ");
    shown[0].ko=L"인피니트 치어스";
    shown[1].ko=L"스킵";
    shown[2].ko=L"일시 정지";
    auto original=shown.front().box;
    require(width!=320 || original==Rect{226,151,67,7},"Unexpected small plate registration");
    Config cfg;
    cfg.bgRefresh=2;
    RefreshLayer layer;
    require(drawCached(layer,base,shown,cfg),"F52468 render");
    auto t=layer.refreshedAt();
    bool skip=false;
    s.observeUi(base,v,screen8(base),t,false,skip);
    watch.started(t);
    publish(s,base,shown,t);
    auto samples=layer.regions().front().samples;
    bool provisional=false,confirmed=false,erased=false;
    Str missed,retired,suffix;
    for(int id=52469;id<=52480;++id){
        auto fOwner=frame(id);
        const auto& f=*fOwner;
        auto at=t+(id-52468)*1000ms/30;
        if(id==52478){
            auto removed=std::make_unique<ScanState>(s);
            auto gone=f;
            fill8(gone,original,0xff404040);
            bool blocked=!removed->anchors.ui.canRepaint(gone,original);
            removed->observeUi(gone,v,screen8(gone),at,false,skip);
            auto kept=removed->retireLabels();
            erased=blocked && removed->anchors.skills.titleGone==original && !removed->anchors.skills.ultimate.displayed &&
                   kept && kept->size()==2 && std::ranges::all_of(*kept,[&](const Block& b){return guideRow(b.box,v);});
        }
        auto h=screen8(f);
        bool visual=s.observeUi(f,v,h,at,false,skip);
        bool cut=s.discontinuity(f,h,false);
        if(visual || cut)s.scheduleRefresh(at,cut);
        s.anchors.screen=h;
        auto plate=watch.activePlate(f,v,at);
        if(cut || watch.titleGone || s.retireLabels() || plate!=original || watch.ultimate.confirmedAt!=t ||
           !s.anchors.ui.canRepaint(f,plate))retired+=L" "+std::to_wstring(id);
        auto painted=s.refreshFrame(layer,f,false,at,Clock::time_point::max());
        const auto& next=layer.regions().front().samples;
        if(id>=52472 && id<=52478){
            if(!painted || next==samples || layer.refreshedAt()!=at)missed+=L" "+std::to_wstring(id);
            int x=original.x+original.w*5/6;
            auto clipped=f;
            fill8(clipped,{x,original.y,original.right()-x,original.h},0xff404040);
            if(width==3840)fill8(clipped,{3412,1836,5,10},0xfff5f5f5);
            if(s.anchors.ui.canRepaint(clipped,plate))suffix+=L" "+std::to_wstring(id);
        }
        samples=next;
        if(id==52474){
            bool due=s.uiDue(at);
            s.scheduler.automatic.pending=false;
            watch.started(at);
            auto partial=read({2836,1805,578,100},L"フニトチア");
            partial.front().ko.clear();
            provisional=due && watch.needsConfirmation(partial,v,at) && watch.ultimate.provisional &&
                        watch.ultimate.displayed && watch.ultimate.displayed->box==original &&
                        std::ranges::find(partial,original,&Block::box)!=partial.end();
            s.scheduler.automatic.changed(at);
        }
        if(id==52480){
            bool due=s.uiDue(at);
            watch.started(at);
            auto complete=read({2716,1813,801,80},L"インフィニットチアーズ");
            if(due && !watch.needsConfirmation(complete,v,at)){
                publish(s,f,complete,at);
                confirmed=watch.ultimate.confirmedAt==at && !watch.ultimate.provisional;
            }
        }
    }
    auto size=L" "+std::to_wstring(width)+L"w";
    suite.test(provisional && confirmed && retired.empty(),L"R6 F52468 held across F52474 until F52480"+size+
               (retired.empty()?L"":L" blocked"+retired));
    suite.test(missed.empty(),L"R6 P2-1 retained snapshot repaints F52472-78"+size+(missed.empty()?L"":L" missed"+missed));
    suite.test(suffix.empty(),L"R6 P2-1 erased suffix stays blocked"+size+(suffix.empty()?L"":L" accepted"+suffix));
    suite.test(erased,L"R6 P2-2 genuine F52478 title removal keeps guides"+size);
}

void lateBody(TestSuite& suite){
    for(auto [first,last]:{std::pair{22691,22706},std::pair{20138,20220}}){
        auto beforeOwner=load8(first),afterOwner=load8(last);
        const auto& before=*beforeOwner;
        Blocks rows{label({2370,756,840,72},L"開催期間")};
        if(first==20138)rows.push_back(label({2166,653,1248,72},L"秋野かえで＆水波レナの新限定キオが封入＆提"));
        for(int w:widths){
            auto initial=scaled8(beforeOwner,w),settled=scaled8(afterOwner,w);
            const auto& a=*initial,&b=*settled;
            auto v=a.rect();
            auto state=std::make_unique<ScanState>();
            auto& s=*state;
            bool skip=false;
            s.observeUi(a,v,screen8(a),start,false,skip);
            publish(s,a,scaledRows8(rows,before.rect(),v),start);
            s.scheduler.automatic={};
            s.scheduler.automatic.lastStarted=start;
            const auto hash=screen8(b);
            auto see=[&](Clock::time_point t){
                if(s.observeUi(b,v,hash,t,false,skip))s.scheduleRefresh(t,false);
                s.anchors.screen=hash;
                return s.anchors.ui.bodyArrived();
            };
            bool held=!see(start+33ms) && !see(start+66ms) && see(start+133ms);
            suite.test(held && s.uiDue(start+133ms) && s.canScanUi(b,v,start+133ms),
                       L"R2 P1-3 settled description F"+std::to_wstring(first)+L" "+std::to_wstring(w)+
                       L"w banner="+std::to_wstring(s.anchors.ui.isBanner())+L" held="+std::to_wstring(held));
        }
    }
}

OwnedFrame highlight(const OwnedFrame& base,Rect area,int offset,int samples){
    auto f=base;
    for(int j=2;j<10;++j)for(int i=offset;i<offset+32;i+=4)for(int sample=0;sample<samples;++sample){
        int y=area.y+(4*j+1+2*(sample/2))*area.h/96;
        int x=area.x+(4*i+1+2*(sample%2))*area.w/384;
        f.data[size_t(y)*f.w+x]=0xffffffff;
    }
    return f;
}

void recoveryEvidence(TestSuite& suite){
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    bool skip=false;
    auto commit=[&](const Frame& f,const Blocks& rows,int elapsed){
        auto t=start+elapsed*1ms;
        if(elapsed==0){
            s.reset(false);
            s.observeUi(f,f.rect(),screen8(f),t,false,skip);
            s.scheduler.automatic={};
        }
        s.scheduler.automatic.pending=false;
        s.scheduler.automatic.lastStarted=t;
        publish(s,f,rows,t);
    };
    auto poll=[&](const Frame& f,int elapsed){
        auto t=start+elapsed*1ms;
        auto h=screen8(f);
        if(s.observeUi(f,f.rect(),h,t,false,skip))s.scheduleRefresh(t,false);
        s.anchors.screen=h;
        return s.anchors.ui.bodyArrived() && s.uiDue(t) && s.canScanUi(f,f.rect(),t);
    };
    {
        Blocks dates{label({2370,756,840,72},L"開催期間")};
        commit(*load8(22691),dates,0);
        auto rejectedOwner=load8(22700);
        const auto& rejected=*rejectedOwner;
        bool first=!poll(*load8(22698),235) && poll(rejected,335);
        commit(rejected,dates,335);
        auto finalFrameOwner=load8(22706);
        const auto& finalFrame=*finalFrameOwner;
        bool quiet=!poll(*load8(22704),435) && !poll(finalFrame,500) && !poll(finalFrame,589);
        bool confirmed=poll(finalFrame,600);
        suite.test(first && quiet && confirmed,L"R5 P1-1 F22698/F22700 rejected, F22704 replaced by held F22706");
    }
    {
        auto baseOwner=load8(9629);
        const auto& base=*baseOwner;
        auto area=hudBox(base.rect(),2120,305,3590,1690);
        Blocks guides{label({3172,2050,236,96},L"閉じる"),label({2770,2050,200,96},L"決定")};
        auto left=highlight(base,area,2,2),right=highlight(base,area,50,2);
        auto bodyOwner=load8(9647);
        const auto& body=*bodyOwner;
        auto total=[&](const Frame& f){
            int signal=0;
            for(int n:f.hash(area,true))signal+=n;
            return signal;
        };
        commit(base,guides,0);
        bool first=!poll(left,100) && poll(left,200);
        commit(left,guides,200);
        bool quiet=!poll(right,300) && !poll(right,400) && !poll(right,500);
        bool recovered=!poll(body,600) && poll(body,700);
        suite.test(first && quiet && recovered && total(left)==16402 && total(right)==16402 && total(body)==23645,
                   L"R5 P1-3 equal 64-cell highlights cannot consume F9647 recovery");
    }
    {
        auto base=*load8(22691);
        auto area=hudBox(base.rect(),2170,580,3400,745);
        fill8(base,area,0xff141414);
        auto left=highlight(base,area,2,1),right=highlight(base,area,50,1);
        auto stronger=highlight(base,area,2,2);
        auto rows=[](int height){return Blocks{label({2166,653,1248,height},L"限定キオク"),
                                               label({2370,756,840,72},L"開催期間")};};
        commit(base,rows(58),0);
        int triggered=0;
        for(int cycle=0;cycle<12;++cycle){
            auto& f=cycle%2?right:(cycle?stronger:left);
            int t=cycle*200;
            if(poll(f,t+100) || poll(f,t+200))++triggered;
            // External refreshes also republish the same incomplete page.
            // Re-covering cells 769..960 must never look like progress.
            commit(f,rows(cycle%2?58:72),t+200);
        }
        suite.test(triggered==3,L"R5 P2-4 alternating 58/72 px OCR height grants coverage progress only once, scans="+
                   std::to_wstring(triggered));
    }
}

void retryBudget(TestSuite& suite,int first,int last,bool original=false){
    auto native=load8(first);
    auto v=native->rect();
    auto area=first==9629?hudBox(v,2120,305,3590,1690):
              first==22691?hudBox(v,2170,580,3400,745):hudBox(v,2750,1840,2970,1990);
    OwnedFrame flat;
    if(!original){flat=*native;fill8(flat,area,0xff141414);}
    const auto& base=original?*native:flat;
    auto left=highlight(base,area,2,1),right=highlight(base,area,50,1);
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    bool skip=false;
    Blocks rows{label({3172,2050,236,96},L"閉じる"),label({2770,2050,200,96},L"決定")};
    if(first==22691)rows={label({2370,756,840,72},L"開催期間")};
    if(first==3054){
        rows={label({510,930,220,72},L"鹿目まどか"),label({1130,930,220,72},L"暁美ほむら"),
              label({1750,930,220,72},L"巴マミ")};
        for(auto& b:rows)b.leading=true;
    }
    s.observeUi(base,v,screen8(base),start,false,skip);
    publish(s,base,rows,start);
    s.scheduler.automatic={};
    int attempts=0;
    const auto leftHash=screen8(left),rightHash=screen8(right);
    for(int n=0;n<20;++n){
        const auto& f=n%4<2?left:right;
        auto t=start+100ms*(n+1);
        const auto& h=n%4<2?leftHash:rightHash;
        if(s.observeUi(f,v,h,t,false,skip))s.scheduleRefresh(t,false);
        s.anchors.screen=h;
        if(!s.uiDue(t))continue;
        ++attempts;
        s.scheduler.automatic.pending=false;
        s.scheduler.automatic.lastStarted=t;
        std::ranges::reverse(rows);
        if(first==22691)rows.front().ja=attempts%2?L"開催期問":L"開催期間";
        publish(s,f,rows,t);
    }
    auto name=L" F"+std::to_wstring(first)+(original?L" original":L"");
    if(first==22691)suite.test(attempts==1 && rows.front().ja==L"開催期問",
                              L"R4 P2-4 開催期間 vs 開催期問 cannot renew a banner budget");
    suite.test(attempts==1,L"R3 P2-1 alternating 64-cell patterns through equivalent publications"+name+
               L" attempts="+std::to_wstring(attempts));
    auto realOwner=load8(last);
    const auto& real=*realOwner;
    auto observe=[&](const Frame& f,Clock::time_point at){
        auto h=screen8(f);
        if(s.observeUi(f,v,h,at,false,skip))s.scheduleRefresh(at,false);
        s.anchors.screen=h;
        return s.anchors.ui.bodyArrived() && s.uiDue(at);
    };
    bool settled=!observe(real,start+2100ms) && observe(real,start+2200ms);
    if(original){
        auto rejected=left.hash(area,true);
        auto actual=real.hash(area,true);
        int gain=0,occupied=0;
        for(size_t i=0;i<actual.size();++i){
            gain+=actual[i]-rejected[i];
            occupied+=actual[i]>=rejected[i]+60;
        }
        suite.test(settled && gain<0 && occupied>=50,L"R4 P1-1 F9640 after unflattened grid held="+
                   std::to_wstring(occupied)+L" net="+std::to_wstring(gain));
    }
    suite.test(settled,L"R3 P1-3/P2-1 genuine body recovers after rejected pattern"+name+L" to F"+std::to_wstring(last));
    s.scheduler.automatic.pending=false;
    publish(s,real,rows,start+2200ms);
    auto noise=right;
    for(int j=0;j<24;++j)for(int i=0;i<96;++i){
        int y=area.y+(4*j+1)*area.h/96;
        int x=area.x+(4*i+1)*area.w/384;
        noise.data[size_t(y)*v.w+x]=0xffffffff;
    }
    suite.test(!observe(noise,start+2300ms) && !observe(noise,start+2400ms),
               L"R3 P1-3/P2-1 failed recovery cap holds"+name);
}

void quest(TestSuite& suite){
    {
        auto fOwner=load8(6570);
        const auto& f=*fOwner;
        Blocks clean{label({2085,897,142,84},L"推奨"),label({2085,1106,224,87},L"パーティ"),
                     label({3257,1780,198,113},L"挑戦"),label({2542,899,441,92},L"推奨属性")};
        arrangeUi(f,f.rect(),clean);
        auto has=[&](std::wstring_view name,int x){
            auto b=std::ranges::find(clean,name,&Block::ja);
            return b!=clean.end() && b->clipped && b->box.x==x;
        };
        suite.test(has(L"推奨",2085) && has(L"パーティ",2085) && has(L"推奨属性",2746),
                   L"R3 P2-2 F06570 clean boxes without condition use physical divider at x2724");
    }
    for(int id:{18363,18446}){
        auto fOwner=load8(id);
        const auto& f=*fOwner;
        Blocks rows{label(id==18363?Rect{1045,1756,478,89}:Rect{1045,1744,482,89},L"推奨2,530"),
                    label(id==18363?Rect{2249,1756,542,90}:Rect{2245,1740,542,90},L"推奨5,270～")};
        if(id==18363)rows.push_back(label({246,49,548,100},L"メインクエスト"));
        arrangeUi(f,f.rect(),rows);
        bool captions=std::ranges::count_if(rows,[](const Block& b){
            return b.ja==L"推奨" && b.clipped && b.box.w<=156;
        })==2;
        suite.test(captions,L"R2 P2-4 carousel numeric-only power F"+std::to_wstring(id));
    }
    for(int id:{6558,6563}){
        auto sourceFrameOwner=load8(id);
        const auto& sourceFrame=*sourceFrameOwner;
        bool moving=id==6558;
        Blocks rows=moving?Blocks{
            label({3019,487,278,86},L"初回報酬"),label({3024,897,212,84},L"推奨"),
            label({3022,1106,316,87},L"パーティ"),label({3127,1699,546,80},L"条件パーティ2,670"),
            label({3229,1784,346,105},L"スキップ")} : Blocks{
            label({2191,487,278,86},L"初回報酬"),label({2200,897,208,84},L"推奨"),
            label({2742,899,441,92},L"推奨属性"),label({2201,1112,310,79},L"パーティ"),
            label({2741,1111,474,85},L"パーティ3"),label({3690,1102,150,95},L"編成"),
            label({2302,1706,540,71},L"条件パーティ2,670"),label({2405,1784,346,105},L"スキップ"),
            label({3457,1780,198,113},L"挑戦")};
        for(int w:widths){
            auto scaledFrame=scaled8(sourceFrameOwner,w);
            const auto& f=*scaledFrame;
            auto v=f.rect();
            auto scaled=scaledRows8(rows,sourceFrame.rect(),v);
            arrangeUi(f,v,scaled);
            splitResultLabels(f,v,scaled);
            int divider=MulDiv(moving?3751:2926,w,3840);
            bool safe=true;
            int protectedRows=0;
            for(const auto& b:scaled){
                if(b.box.y<v.h*6/10 && (b.ja==L"推奨" || b.ja==L"パーティ")){
                    safe&=b.clipped && abs(b.box.x+MulDiv(642,w,3840)-divider)<=w/640;
                    ++protectedRows;
                }
                if(b.ja==L"推奨属性" || b.ja==L"パーティ3")safe&=b.clipped && b.box.x>=divider;
            }
            suite.test(safe && protectedRows==2 && std::ranges::count(scaled,L"条件",&Block::ja)==1 &&
                       std::ranges::count(scaled,L"パーティ",&Block::ja)==2,
                       L"R2 P2-5 sword and shifted power columns F"+std::to_wstring(id)+L" "+std::to_wstring(w));
        }
    }
    auto missionOwner=load8(11160);
    const auto& mission=*missionOwner;
    for(int w:{320,640}){
        auto f=scaled6(mission,w);
        Blocks rows{label(hudBox(f.rect(),60,43,661,152),L"ミッション")};
        arrangeUi(f,f.rect(),rows);
        suite.test(rows.size()==1 && rows.front().clipped && rows.front().box.x>=MulDiv(238,w,3840) &&
                   rows.front().box.x<=MulDiv(266,w,3840),L"R2 P2-6 F11160 mission arrow "+std::to_wstring(w));
    }
}
}
void roundTwoSoak8(TestSuite& suite){
    skillBands(suite);
    slowSkillPolls(suite);
    retireCinematicPlate(suite);
    battleFlash(suite);
    for(int width:{3840,1920})for(int first:{52445,52262})movingPlate(suite,width,first);
    for(int width:widths)retainedFlash(suite,width);
    lateBody(suite);
    recoveryEvidence(suite);
    retryBudget(suite,9629,9640);
    retryBudget(suite,9629,9640,true);
    retryBudget(suite,22691,22706);
    retryBudget(suite,3054,3075);
    quest(suite);
}
}

