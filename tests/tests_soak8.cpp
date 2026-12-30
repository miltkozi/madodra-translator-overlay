#include "video8.h"

namespace md {
namespace {
constexpr auto start=Clock::time_point{}+10s;
bool has(const Blocks& rows,std::wstring_view text){
    return std::ranges::any_of(rows,[&](const Block& b){return b.ja.contains(text);});
}
Blocks readUi(TimedOcr& engine,const Frame& f){
    auto rows=engine.scan(f,f.rect(),Config{},true).value();
    splitResultLabels(f,f.rect(),rows);
    for(auto& b:rows)if(b.ko.empty())b.ko=L"번역";
    return rows;
}
void prime(ScanState& s,const Frame& f,const Blocks& rows){
    auto h=screen8(f);
    bool skip=false;
    s.anchors.screen=h;
    s.observeUi(f,f.rect(),h,start,false,skip);
    s.anchors.ui.begin(f,h,rows);
    s.anchors.ui.published(rows);
    s.initialized=s.anchors.showingUi=true;
    s.scheduler.automatic={};
    s.scheduler.automatic.start(start,AutoScan::Start::PreservePending);
}
bool observe(ScanState& s,const Frame& f,Clock::time_point t){
    auto h=screen8(f);
    bool skip=false;
    auto v=f.rect();
    bool panel=s.anchors.observePanel(f,f.speechPanel(v));
    bool change=s.observeUi(f,v,h,t,panel,skip);
    bool cut=s.anchors.showingUi && s.discontinuity(f,h,false);
    if(change || cut)s.scheduleRefresh(t,cut);
    s.anchors.screen=h;
    return cut;
}

// A tile in the upper left schedules the full read. The modified label
// sits outside its cluster. Drive the same ticket and publication gates.
bool popup(Blocks before,Blocks rows,bool remote=true,bool simultaneous=false){
    OwnedFrame f(960,540);
    fill8(f,f.rect(),0xff333333);
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    prime(s,f,before);
    for(int y=62;y<152;++y)for(int x=26;x<163;++x)
        if((x/7+y/6)%3==0)f.data[size_t(y)*f.w+x]=0xfff4f4f4u;
    if(simultaneous)for(int y=62;y<152;++y)for(int x=791;x<928;++x)
        if((x/7+y/6)%3==0)f.data[size_t(y)*f.w+x]=0xfff4f4f4u;
    observe(s,f,start+30ms);
    observe(s,f,start+60ms);
    if(!s.popupPending() || !s.uiDue(start+175ms))return false;
    auto ticket=s.ticket(ManualTrigger::Popup,false);
    s.anchors.ui.snapshot().reconcile(f,rows);
    if(simultaneous && !s.anchors.ui.coversArrival(rows))return false;
    if(s.deferPopup(rows,start+175ms,ticket,&f))return false;
    UiAttempt scan(ticket);
    scan.candidate.begin(f,screen8(f),rows,&s.anchors.ui);
    if(scan.canPublish(s,rows,before) || !scan.canPublish(s,rows,rows))return false;
    scan.commit(s);
    s.anchors.ui.published(rows);
    auto finish=start+175ms;
    if(!scan.finish(s,rows,finish) || !s.anchors.showingUi)return false;
    if(!remote)return !s.popupPending();
    if(!s.popupRetried() || !s.anchors.ui.hasArrival())return false;
    if(simultaneous && s.anchors.ui.coversArrival({{BlockKind::Ui,{802,82,96,22},L"別の項目",L"다른 항목"}}))return false;
    // The distant update is now displayed. Its source must not become
    // the vacant baseline of the still unexplained, upper-left tile.
    auto retry=finish+170ms;
    observe(s,f,finish+30ms);
    if(s.uiDue(retry-1ms) || !s.uiDue(retry))return false;
    auto card=rows;
    card.push_back({BlockKind::Ui,{41,78,94,24},L"所持数",L"보유 수"});
    auto next=s.ticket(ManualTrigger::Popup,false);
    if(s.deferPopup(card,retry,next,&f))return false;
    UiAttempt second(next);
    second.candidate.begin(f,screen8(f),card,&s.anchors.ui);
    if(second.canPublish(s,card,rows) || !second.canPublish(s,card,card))return false;
    second.commit(s);
    s.anchors.ui.published(card);
    return second.finish(s,card,retry) && !s.popupPending() && s.anchors.showingUi;
}

// The second tooltip arrives either while A is waiting for its retry or
// while the worker is validating A's OCR result against fresher captures.
bool staggeredCards(bool duringValidation,bool exhaust,bool missFirstB=false){
    OwnedFrame f(960,540);
    fill8(f,f.rect(),0xff333333);
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    Blocks guides{{BlockKind::Ui,{800,514,72,20},L"次へ",L"다음"}};
    prime(s,f,guides);
    auto draw=[&](int offset){
        for(int y=62;y<152;++y)for(int x=26+offset;x<163+offset;++x)
            if((x/7+y/6)%3==0)f.data[size_t(y)*f.w+x]=0xfff4f4f4u;
    };
    draw(0);
    observe(s,f,start+30ms);
    observe(s,f,start+60ms);
    if(!s.uiDue(start+175ms) || !s.deferPopup(guides,start+175ms,s.ticket(ManualTrigger::Popup,false),&f) ||
       !s.popupRetried() || s.popupAt()!=start+345ms)return false;
    if(!duringValidation){
        draw(765);
        observe(s,f,start+205ms);
        observe(s,f,start+235ms);
    }
    auto at=start+345ms;
    auto first=guides;
    first.push_back({BlockKind::Ui,{41,78,94,24},L"所持数",L"보유 수"});
    UiAttempt scan(s.ticket(ManualTrigger::Popup,false));
    if(!s.uiDue(at) || s.deferPopup(first,at,scan.ticket,&f))return false;
    scan.candidate.begin(f,screen8(f),first,&s.anchors.ui);
    if(duringValidation){
        draw(765);
        for(int i=0;i<2;++i){
            at+=20ms;
            auto h=screen8(f);
            if(scan.current(s).observe(f,h,UiPhase::autoRequest).stale)return false;
            s.anchors.changes=s.anchors.ui.observe(f,h,UiPhase::displayed);
        }
    }
    if(!scan.canPublish(s,first,first))return false;
    scan.commit(s);
    s.anchors.ui.published(first);
    if(!scan.finish(s,first,at) || !s.popupRetried() || s.uiDue(at+169ms) || !s.uiDue(at+170ms))return false;
    at+=170ms;
    if(missFirstB){
        auto ticket=s.ticket(ManualTrigger::Popup,false);
        if(at!=start+555ms || ticket.capturedThrough<=scan.ticket.capturedThrough ||
           !s.deferPopup(first,at,ticket,&f) || s.anchors.ui.hasRejectedCard() ||
           s.uiDue(start+724ms) || !s.uiDue(start+725ms))return false;
        if(s.anchors.ui.coversArrival({{BlockKind::Ui,{41,78,94,24},L"別の項目",L"다른 항목"}}))return false;
        at+=170ms;
    }
    UiAttempt second(s.ticket(ManualTrigger::Popup,false));
    if(exhaust){
        if(!s.deferPopup(first,at,second.ticket,&f) || s.popupPending() || !s.anchors.ui.hasRejectedCard())return false;
        for(int n=1;n<=8;++n)observe(s,f,at+n*50ms);
        return !s.popupPending() && !s.anchors.ui.hasArrival();
    }
    auto both=first;
    both.push_back({BlockKind::Ui,{802,82,96,22},L"装備中",L"장착 중"});
    if(s.deferPopup(both,at,second.ticket,&f) || second.canPublish(s,both,first) || !second.canPublish(s,both,both))return false;
    second.candidate.begin(f,screen8(f),both,&s.anchors.ui);
    second.commit(s);
    s.anchors.ui.published(both);
    return second.finish(s,both,at) && !s.popupPending() && !s.anchors.ui.hasArrival();
}

// The 960x540 tile lattice starts at (19,54) with 153x110 cells. B shares
// the bottom right corner of A, but is first observed after A's last OCR.
bool cornerArrival(bool publishA){
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    OwnedFrame f(960,540);
    fill8(f,f.rect(),0xff333333);
    Blocks visible{{BlockKind::Ui,{800,514,72,20},L"次へ",L"다음"}};
    prime(s,f,visible);
    auto draw=[&](int x0,int y0){
        for(int y=y0+8;y<y0+98;++y)for(int x=x0+7;x<x0+144;++x)
            if((x/7+y/6)%3==0)f.data[size_t(y)*f.w+x]=0xfff4f4f4;
    };
    draw(19,54);
    observe(s,f,start+30ms);
    observe(s,f,start+60ms);
    if(!s.uiDue(start+175ms) || !s.deferPopup(visible,start+175ms,s.ticket(ManualTrigger::Popup,false),&f))return false;
    auto first=visible;
    first.push_back({BlockKind::Ui,{41,78,94,24},L"所持数",L"보유 수"});
    UiAttempt scan(s.ticket(ManualTrigger::Popup,false));
    if(!s.uiDue(start+345ms) || s.deferPopup(first,start+345ms,scan.ticket,&f))return false;
    scan.candidate.begin(f,screen8(f),first,&s.anchors.ui);
    draw(172,164);
    for(int i=0;i<2;++i){
        auto h=screen8(f);
        if(scan.candidate.observe(f,h,UiPhase::autoRequest).stale)return false;
        s.anchors.changes=s.anchors.ui.observe(f,h,UiPhase::displayed);
    }
    Block second{BlockKind::Ui,{195,186,94,24},L"装備中",L"장착 중"};
    auto live=first;
    live.push_back(second);
    if(s.anchors.ui.coversArrival(live,&first) || !s.anchors.ui.coversArrival(live,&first,scan.ticket.capturedThrough))return false;
    if(publishA){
        if(!scan.canPublish(s,first,first))return false;
        scan.commit(s,first,first,f.rect(),start+385ms);
        visible=first;
    }
    if(!scan.finish(s,first,start+385ms) || !s.anchors.ui.hasArrival() ||
       s.anchors.ui.hasRejectedCard()==publishA || !s.uiDue(start+555ms))return false;
    auto ticket=s.ticket(ManualTrigger::Popup,false);
    if(!s.deferPopup(visible,start+555ms,ticket,&f) || s.uiDue(start+724ms) || !s.uiDue(start+725ms))return false;
    UiAttempt retry(s.ticket(ManualTrigger::Popup,false));
    auto found=visible;
    found.push_back(second);
    if(s.deferPopup(found,start+725ms,retry.ticket,&f) || retry.canPublish(s,found,visible) ||
       !retry.canPublish(s,found,found))return false;
    retry.candidate.begin(f,screen8(f),found,&s.anchors.ui);
    retry.commit(s,found,found,f.rect(),start+725ms);
    return retry.finish(s,found,start+725ms) && !s.popupPending() && !s.anchors.ui.hasArrival();
}

void reconcileCases(TestSuite& suite){
    suite.test(cornerArrival(false),L"R5 P1-2 exhausted (19,54) leaves post-capture (172,164) two attempts");
    suite.test(cornerArrival(true),L"R5 P1-2 published (19,54) cannot explain a later diagonal tile");
    suite.test(staggeredCards(false,false),L"R3 P1-4 B arrives during A retry wait and publishes at +515 ms");
    suite.test(staggeredCards(true,false),L"R3 P1-4 B arrives during post-OCR revalidation and retains its retry");
    suite.test(staggeredCards(true,false,true),L"R4 P1-2 B absent at +345, observed +365/+385, misses +555, publishes +725");
    suite.test(staggeredCards(true,true,true),L"R4 P1-2 B second miss at +725 exhausts only B without rearming A");
    suite.test(staggeredCards(false,true),L"R3 P1-4 B cannot extend its retry by staying visible");
    Block old{BlockKind::Ui,{320,234,320,17},L"마법소녀 마도카☆마기카",L"마법소녀 마도카☆마기카"};
    old.noErase=true;
    auto badge=old;
    badge.ja=badge.ko=L"마법소녀 소라나☆마기카";
    Block next{BlockKind::Ui,{800,514,72,20},L"次へ",L"다음"};
    Block tickets{BlockKind::Ui,{301,195,40,27},L"2枚",L"2장"};
    suite.test(popup({next},{next,{BlockKind::Ui,{802,82,96,22},L"装備中",L"장착 중"}},true,true),
               L"R2 P1-4 simultaneous arrivals publish right card then retry only left card");
    auto one=tickets;
    one.ja=L"1枚";one.ko=L"1장";
    suite.test(popup({old,next},{badge,next}),L"M01 B1 same-slot pretranslated carousel badge");
    suite.test(popup({next},{next,{BlockKind::Ui,{37,433,171,59},L"鹿目まどか\nルクス☆マギカ",L"카나메 마도카\n룩스☆마기카"}}),
               L"M04 P1-1 disconnected full reveal replaces guides");
    suite.test(popup({tickets,next},{one,next,{BlockKind::Ui,{480,450,90,22},L"5枚目",L"5번째 장"}}),
               L"M04 P1-3 / audit P1-5 counter then upper-left tooltip publish in order");
    suite.test(popup({next},{next,{BlockKind::Ui,{90,195,84,24},L"ミッション",L"미션"},
               {BlockKind::Ui,{301,195,40,27},L"0枚",L"0장"},{BlockKind::Ui,{20,242,70,22},L"開催期間",L"개최 기간"}},false),
               L"M04 P1-4 recover pruned Scratch fields");
    auto state=std::make_unique<ScanState>();
    Blocks echo{{BlockKind::Ui,{1153,1030,250,76},L"光の間",{}},{BlockKind::Ui,{240,1915,203,81},L"光の間",{}}};
    state->filterFadingNotice(echo,{0,0,3840,2160},start);
    suite.test(echo.size()==1 && echo.front().box.y==1915,L"M03 P1-06 fading notice cannot reclaim the orb");
    Block fragment{BlockKind::Ui,{1605,414,890,168},L"イヤーLv.UP",{}};
    suite.test(!cleanUiLine(fragment),L"M05 H11 reject cropped outgoing level heading");
    OwnedFrame blank(960,540);
    fill8(blank,blank.rect(),0xff161616);
    auto ink=blank;
    for(int y=230;y<269;++y)for(int x=500;x<726;++x)
        if((x/4+y/4)%3==0)ink.data[size_t(y)*ink.w+x]=0xfffafafa;
    Block menu{BlockKind::Ui,{500,230,226,39},L"リンクレイド",L"링크 레이드"};
    prime(*state,ink,{menu,next});
    suite.test(state->anchors.ui.snapshot().withdrawn({next},blank) && !state->anchors.ui.snapshot().withdrawn({next},ink),
               L"M03 P1-09 absent menu requires vanished source strokes");
    Blocks warnings{{BlockKind::Ui,{421,86,118,18},L"SPが足りません",{}},{BlockKind::Ui,{433,101,94,12},L"通常攻撃",{}}};
    finishUi(blank,blank.rect(),warnings,true);
    suite.test(has(warnings,L"SPが足りません") && !has(warnings,L"通常攻撃"),L"M06 P1-7 no attack over SP warning");
    Blocks count{{BlockKind::Ui,{26,345,45,16},L"あと1周",{}},{BlockKind::Ui,{30,365,66,18},L"選択中の",{}},
                 {BlockKind::Ui,{33,385,60,18},L"キオク",{}}};
    arrangeUi(blank,blank.rect(),count);
    suite.test(std::ranges::find(count,L"あと1周",&Block::ja)!=count.end() &&
               !has(count,L"あと1周\n"),L"M03 P1-03 independent cycle counter");
}
void refreshCases(TestSuite& suite){
    for(int mode:{1,2}){
        Config cfg;
        cfg.bgRefresh=mode;
        auto interval=mode==2?33ms:66ms;
        CaptureCadence cadence{start+100ms};
        suite.test(cadence.wake(start,mode,true)==start+interval && !cadence.due(start+interval) &&
                   cadence.due(start+100ms) && cadence.wake(start,0,true)==start+100ms &&
                   cadence.wake(start,mode,false)==start+100ms,L"Refresh-only wake leaves OCR at 100 ms");
        OwnedFrame base(960,540);
        fill8(base,base.rect(),0xff272830);
        Rect r{368,512,59,24};
        auto f=base;
        fill8(f,r,0xff27282c);
        auto state=std::make_unique<ScanState>();
        auto& s=*state;
        s.dialogue.guides={{BlockKind::Ui,r,L"UI非表示",L"UI 숨기기",{r},true}};
        s.dialogue.dirtyStory(start);
        RefreshLayer layer;
        bool ok=drawCached(layer,base,s.dialogue.guides,cfg);
        auto at=layer.refreshedAt();
        auto limit=Clock::time_point::max();
        ok=ok && !s.refreshFrame(layer,f,true,at+interval-1ms,limit) &&
           s.refreshFrame(layer,f,true,at+interval,limit)!=nullptr;
        s.flash.paused=true;
        ok=ok && s.refreshFrame(layer,base,false,at+2*interval,limit)!=nullptr;
        s.dialogue.guides.clear();
        s.anchors.showingUi=true;
        s.scheduler.automatic.request(start);
        ok=ok && s.refreshFrame(layer,f,false,at+3*interval,limit)!=nullptr;
        layer.clear();
        suite.test(ok && !s.refreshFrame(layer,base,false,at+4*interval,limit),
                   L"Footer during storyPending, pauseFrame and automatic UI at "+std::to_wstring(interval.count())+L" ms");
    }
    auto brightOwner=load8(52474),darkOwner=load8(52479);
    const auto& bright=*brightOwner,&dark=*darkOwner;
    Rect box{2716,1813,808,85};
    RefreshLayer layer;
    Blocks rows{{BlockKind::Ui,box,L"インフィニット・チアーズ",L"인피니트 치어스",{box}}};
    auto state=std::make_unique<ScanState>();
    state->route=ScanRoute::Skills;
    prime(*state,bright,rows);
    bool drawn=drawCached(layer,bright,rows,Config{});
    state->anchors.skills.remember(rows,bright.rect(),layer.refreshedAt());
    auto clipped=dark;
    fill8(clipped,{box.x+box.w*5/6,box.y,box.w-box.w*5/6,box.h},0xff3f3f3f);
    suite.test(!state->anchors.ui.snapshot().canRepaint(clipped,box),L"R3 P2-4 declining flash does not hide a missing skill suffix");
    fill8(clipped,{3498,1816,18,1},0xfff5f5f5);
    suite.test(!state->anchors.ui.snapshot().canRepaint(clipped,box) &&
               !state->refreshFrame(layer,clipped,false,layer.refreshedAt()+66ms,Clock::time_point::max()),
               L"R4 P2-5 highlights at x3498 and x3515 cannot replace directed suffix strokes");
    suite.test(drawn && state->refreshFrame(layer,dark,false,layer.refreshedAt()+132ms,Clock::time_point::max()),
               L"M06 F52474 to F52479 flash refreshes retained banner through worker validation");
    fill8(clipped,{box.x+box.w*5/6,box.y,box.w-box.w*5/6,box.h},0xff3f3f3f);
    fill8(clipped,{3412,1836,5,10},0xfff5f5f5);
    suite.test(!state->anchors.ui.snapshot().canRepaint(clipped,box) &&
               !state->refreshFrame(layer,clipped,false,layer.refreshedAt()+66ms,Clock::time_point::max()),
               L"R5 P2-5 vertical highlight (3412,1836,5,10) cannot replace the missing suffix");
    for(int w:{3840,1920,1280,960,640,320}){
        auto brightScaled=scaled8(brightOwner,w),darkScaled=scaled8(darkOwner,w);
        const auto& before=*brightScaled,&after=*darkScaled;
        auto scaled=scaledRows8(rows,bright.rect(),before.rect());
        auto r=scaled.front().box;
        auto erased=after;
        fill8(erased,{r.x+5*r.w/6,r.y,r.w-5*r.w/6,r.h},0xff3f3f3f);
        state->reset(false);
        state->route=ScanRoute::Skills;
        prime(*state,before,scaled);
        bool installed=drawCached(layer,before,scaled,Config{});
        auto t=layer.refreshedAt();
        auto& watch=state->anchors.skills;
        watch.remember(scaled,before.rect(),t);
        auto plate=watch.activePlate(after,after.rect(),t+66ms);
        auto name=std::to_wstring(w)+L"w plate="+std::to_wstring(plate.w);
        suite.test(installed && !state->anchors.ui.snapshot().canRepaint(erased,r) &&
                   !state->refreshFrame(layer,erased,false,t+66ms,Clock::time_point::max()),
                   L"R5 P2-6 erased F52479 suffix blocked "+name);
        bool skip=false;
        state->observeUi(after,after.rect(),screen8(after),t+132ms,false,skip);
        suite.test(installed && plate==r && !watch.titleGone && watch.ultimate.displayed &&
                   state->anchors.ui.snapshot().canRepaint(after,r) &&
                   state->refreshFrame(layer,after,false,t+132ms,Clock::time_point::max()),
                   L"R5 P2-6 intact F52474 to F52479 survives analysis and repaints "+name);
    }
}
void storyCases(TestSuite& suite,TimedOcr& engine){
    auto s=std::make_unique<ScanState>();
    auto& d=s->dialogue;
    auto initialOwner=load8(38285);
    const auto& initial=*initialOwner;
    auto v=initial.rect();
    auto body=engine.scan(initial,v,storyLayout(suite.cfg,initial,v),false).value();
    d.display.commit(StoryDisplay::identity(body),start);
    d.display.setLayer(body,false,false);
    d.display.rememberInk(initial,v);
    d.retireLine(*load8(38286),start+33ms);
    for(int i=38287;i<=38293;++i){
        d.retireLine(*load8(i,L"seq-"),start+(i-38285)*1000ms/30);
        if(!d.display.inStory()){suite.logLine(L"Lost moving dialogue F"+std::to_wstring(i));break;}
    }
    suite.test(has(body,L"ドッキリ") && d.display.displayed==StoryDisplay::identity(body),
               L"M05 H05 diamond split dialogue stays through plate motion");
    auto narrationOwner=load8(41833,L"seq-");
    const auto& narration=*narrationOwner;
    s->route=ScanRoute::Dialogue;
    Block center{BlockKind::Dialogue,{1111,711,1613,733},L"必死に腕を動かす",L"나레이션",
        {{1594,708,652,100},{1509,871,822,101},{1229,1022,1374,112},{1466,1165,908,140},{1116,1350,1600,103}}};
    center.narration=true;
    d.display.commit(StoryDisplay::identity({center}),start);
    d.display.setLayer({center},false,false);
    d.display.rememberInk(narration,v);
    auto menuOwner=load8(41834);
    const auto& menu=*menuOwner;
    suite.test(!s->selectRoute(SceneKind::MenuPopup,false,false,&menu) && s->route==ScanRoute::Dialogue &&
               d.display.inStory(),L"M05 H09 one Full prediction with intact narration");
    d={};
    Blocks prefix{{BlockKind::Dialogue,{1403,1739,762,275},L"いいか、くり返せ\n復唱",{}}};
    suite.test(d.holdIncomplete(prefix,true,start) && !d.storyPass(start+100ms,210,false),
               L"M05 H07 do not install a two-character growing tail");
    d={};
    bool complete=false;
    for(int i=15841;i<=15877 && !complete;++i){
        auto fOwner=load8(i,L"seq-");
        const auto& f=*fOwner;
        auto layout=storyLayout(suite.cfg,f,v);
        auto at=start+(i-15841)*1000ms/30;
        d.observeStory(storyHashes(f,v,layout),at,i==15841);
        if(auto pass=d.storyPass(f,v,layout,false,at)){
            auto rows=engine.scan(f,v,layout,false,false,*pass).value();
            if(!d.holdIncomplete(rows,!f.hasAdvanceDiamond(v,false),at) && d.acceptStoryRead(rows,false,*pass,at))
                complete=has(rows,L"どんなところ") && has(rows,L"わっくわく") && has(rows,L"だね");
            if(complete)suite.logLine(L"Completed automatic turn F"+std::to_wstring(i));
        }
    }
    suite.test(complete,L"M02 P1-6 live auto-advance dialogue scanned before F15878");
}
void scanCases(TestSuite& suite,TimedOcr& engine){
    auto s=std::make_unique<ScanState>();
    for(auto [first,last,word]:std::initializer_list<std::tuple<int,int,Str>>{
        {9629,9640,L"敵情報"},{22691,22706,L"封入"},{3054,3075,L"次へ"}}){
        auto fOwner=load8(first),settledOwner=load8(last);
        const auto& f=*fOwner,&settled=*settledOwner;
        auto v=f.rect();
        auto rows=readUi(engine,f);
        s->reset(false);
        prime(*s,f,rows);
        for(int i=0;i<4;++i)observe(*s,settled,start+350ms+30ms*i);
        auto fresh=readUi(engine,settled);
        bool due=s->uiDue(start+650ms) && s->canScanUi(settled,v,start+650ms);
        suite.test(due && std::ranges::any_of(fresh,[&](const Block& b){return !guideRow(b.box,v) && b.ja.contains(word);}),
                   L"Late body rescan F"+std::to_wstring(first)+L" "+word+L" due="+std::to_wstring(due));
    }
    {
        auto baseOwner=load8(9629);
        const auto& base=*baseOwner;
        auto guides=readUi(engine,base);
        auto reset=[&]{
            s->reset(false);
            prime(*s,base,guides);
        };
        reset();
        bool premature=false;
        for(auto [id,elapsed]:{std::pair{9632,100},std::pair{9632,125},std::pair{9635,200},std::pair{9635,225},
                               std::pair{9638,300},std::pair{9640,375}}){
            auto fOwner=load8(id);
            const auto& f=*fOwner;
            auto t=start+elapsed*1ms;
            observe(*s,f,t);
            premature|=s->anchors.changes.bodyArrived || s->uiDue(t);
        }
        auto realOwner=load8(9640);
        const auto& real=*realOwner;
        observe(*s,real,start+475ms);
        suite.test(!premature && s->anchors.changes.bodyArrived && s->uiDue(start+475ms),
                   L"R4 P1-1 native F9629, duplicate F9632 and F9635, F9638, F9640 stable for 100 ms");
        reset();
        int last=9629,eligible=0;
        Fixture live=baseOwner;
        for(int msSince=25;msSince<800 && !eligible;msSince+=25){
            int id=9629+msSince*30/1000;
            if(id!=last){live=load8(id);last=id;}
            const auto& capture=*live;
            auto t=start+msSince*1ms;
            observe(*s,capture,t);
            if(s->uiDue(t) && s->canScanUi(capture,capture.rect(),t))eligible=id;
        }
        suite.test(eligible>=9638 && eligible<=9652 && s->anchors.changes.bodyArrived &&
                   has(readUi(engine,*live),L"敵情報"),L"R4 P1-1 continuous 25 ms poll on unmodified video eligible F"+std::to_wstring(eligible));
    }
    s->reset(false);
    s->route=ScanRoute::Dialogue;
    s->initialized=true;
    s->dialogue.display.storyEndedAt=start;
    s->selectRoute(SceneKind::MapExplore,false,false);
    auto firstOwner=load8(8005);
    const auto& first=*firstOwner;
    auto v=first.rect();
    observe(*s,first,start);
    s->scheduleRefresh(start,true);
    bool translated=false;
    for(int i=8006;i<=8086 && !translated;++i){
        auto fOwner=load8(i,L"seq-");
        const auto& f=*fOwner;
        auto at=start+(i-8005)*1000ms/30;
        observe(*s,f,at);
        if(!s->uiDue(at) || !s->canScanUi(f,v,at))continue;
        s->scheduler.automatic.cancel();
        auto rows=readUi(engine,f);
        translated=has(rows,L"気持ち") && has(rows,L"いっぱい");
        if(translated)suite.logLine(L"Completed Map turn F"+std::to_wstring(i));
        if(!translated)for(auto& b:rows)suite.logLine(L"Map "+std::to_wstring(i)+L" "+b.ja);
    }
    suite.test(translated,L"M01 B2 Map first left bubble complete before F08087");
    {
        auto fOwner=load8(30517,L"seq-");
        const auto& f=*fOwner;
        auto plate=readUi(engine,f);
        s->reset(false);
        prime(*s,f,plate);
        auto nextOwner=load8(30518);
        const auto& next=*nextOwner;
        bool cut=observe(*s,next,start+33ms);
        auto kept=s->anchors.ui.retireChanged(s->anchors.changes);
        suite.test(has(plate,L"鹿目まどか") && !cut && (!kept || has(*kept,L"鹿目まどか")),
                   L"M04 P1-1 reveal survives next publication F30518");
    }
    {
        auto fOwner=load8(43530);
        const auto& f=*fOwner;
        auto roster=readUi(engine,f);
        s->reset(false);
        prime(*s,f,roster);
        bool intact=roster.size()>=11;
        for(int i=43531;i<=43542;++i){
            auto nextOwner=load8(i,L"seq-");
            const auto& next=*nextOwner;
            intact&=!observe(*s,next,start+(i-43530)*1000ms/30);
            intact&=!s->anchors.ui.retireChanged(s->anchors.changes).has_value();
        }
        suite.test(intact,L"M05 H12 all ten roster fields through F43542");
    }
    for(auto [a,b]:std::initializer_list<std::pair<int,int>>{{43530,43597},{33759,33767},{52010,52011},{43384,43385},{46333,46340},{18126,18127},{36327,36328}}){
        auto fOwner=load8(a,a==18126 || a==36327?L"seq-":L""),nextOwner=load8(b,b==36328?L"seq-":L"");
        const auto& f=*fOwner,&next=*nextOwner;
        auto rows=readUi(engine,f);
        s->reset(false);
        prime(*s,f,rows);
        auto cut=observe(*s,next,start+33ms);
        auto kept=s->anchors.ui.retireChanged(s->anchors.changes);
        auto label=L"Visible strokes retained F"+std::to_wstring(a)+L" to "+std::to_wstring(b)+L" rows="+
            std::to_wstring(rows.size())+L" cut="+std::to_wstring(cut);
        if(kept)for(auto& row:rows)if(!has(*kept,row.ja))label+=L" -"+row.ja;
        if(cut)label+=L" hud="+std::to_wstring(s->anchors.hudChanged)+L" modal="+
            std::to_wstring(s->anchors.ui.snapshot().newModal(next))+L" replaced="+std::to_wstring(s->anchors.changes.replaced);
        suite.test(!rows.empty() && !cut && (!kept || kept->size()==rows.size()),label);
    }
}
void geometryCases(TestSuite& suite,TimedOcr& engine){
    for(auto [frame,key,edge]:std::initializer_list<std::tuple<int,Str,int>>{
        {53541,L"ショップ",95},{36097,L"キオク強化",206},{37711,L"現在のキオク",83},{35250,L"スクラッチ",290}}){
        auto fOwner=load8(frame);
        const auto& f=*fOwner;
        auto rows=readUi(engine,f);
        auto header=std::ranges::find_if(rows,[&](const Block& b){return b.box.y<180 && b.ja.starts_with(key);});
        OwnedFrame layer(f.w,f.h);
        suite.test(header!=rows.end() && header->box.x<=edge && draw(layer,f,{*header},suite.cfg) &&
            (frame==35250?clear8(layer,{50,45,182,106}):coveredGlyphs(f,layer,{edge,42,60,88})),
            L"M05 H03 M06 P1-8 header "+key);
    }
    auto composite=*load8(35250);
    bool protectedAll=true;
    for(int i=35150;i<=35284;++i){
        auto headerOwner=load8(i,L"header-");
        const auto& header=*headerOwner;
        for(int y=0;y<header.h;++y)std::copy_n(header.data.data()+size_t(y)*header.w,header.w,composite.data.data()+size_t(y)*composite.w);
        Blocks rows{{BlockKind::Ui,{60,43,601,109},L"スクラッチ",{}}};
        arrangeUi(composite,composite.rect(),rows);
        protectedAll&=rows.size()==1 && rows[0].box.x>231 && rows[0].box.x<292 && rows[0].clipped;
    }
    suite.test(protectedAll,L"M04 P1-3 Scratch back arrow 135/135 source headers");
    for(int id:{37711,36526,4500,6570,6563}){
        auto fOwner=load8(id);
        const auto& f=*fOwner;
        auto rows=readUi(engine,f);
        OwnedFrame layer(f.w,f.h);
        bool ok=draw(layer,f,rows,suite.cfg);
        if(id==37711)ok&=has(rows,L"攻撃力") && !has(rows,L"回クリティカル") && clear8(layer,{341,930,63,377});
        else if(id==36526)ok&=has(rows,L"スピード") && clear8(layer,{2400,1480,63,270});
        else if(id==4500)ok&=has(rows,L"推奨") && clear8(layer,{1268,1750,69,70}) && clear8(layer,{2450,1750,69,70});
        else{
            int dx=id==6563?200:0;
            ok&=has(rows,L"推奨属性") && clear8(layer,{2010+dx,903,65,291}) &&
                clear8(layer,{2490+dx,895,246,310}) && clear8(layer,{2240+dx,1706,54,70});
        }
        suite.test(ok,L"Icon and native power column F"+std::to_wstring(id));
    }
    for(int id:{11160,16065,27033,19140,50209,33759,35071,30518,21257}){
        auto fOwner=load8(id);
        const auto& f=*fOwner;
        auto rows=readUi(engine,f);
        bool ok=false;
        switch(id){
            case 11160:ok=has(rows,L"チャレンジ");break;
            case 16065:case 27033:ok=!rows.empty() && std::ranges::none_of(rows,[](const Block& b){
                return b.box.x<570 && b.box.y<215;
            });break;
            case 19140:ok=has(rows,L"1回引く") && has(rows,L"キオクフィーチャーガチャ");break;
            case 50209:ok=!has(rows,L"とマ力") && has(rows,L"ショップ");break;
            case 33759:{
                OwnedFrame layer(f.w,f.h);
                ok=has(rows,L"3章スタート") && draw(layer,f,rows,suite.cfg) && clear8(layer,{3380,733,36,56});
                std::erase_if(rows,[&](const Block& b){return guideRow(b.box,f.rect());});
                OwnedFrame noGuides(f.w,f.h);
                bool same=draw(noGuides,f,rows,suite.cfg);
                for(int y=1927;y<2009;++y){
                    auto pos=size_t(y)*f.w+1796;
                    same&=std::equal(layer.data.data()+pos,layer.data.data()+pos+748,noGuides.data.data()+pos);
                }
                suite.test(same,L"M04 P1-2 Shop and Gacha identical pixels with or without shortcuts");
                break;
            }
            case 35071:ok=has(rows,L"1枚") && has(rows,L"5枚目");break;
            case 30518:ok=has(rows,L"鹿目まどか") && has(rows,L"ルクス");break;
            case 21257:{
                ScanState state;
                state.filterFadingNotice(rows,f.rect(),start);
                ok=!has(rows,L"光の間");
                break;
            }
        }
        if(!ok)for(auto& row:rows)suite.logLine(row.ja+L" "+std::to_wstring(row.box.x)+L" "+std::to_wstring(row.box.y));
        suite.test(ok,L"Native UI recovery F"+std::to_wstring(id));
    }
}
}
void auditSoak8(TestSuite&,TimedOcr&);
void roundTwoSoak8(TestSuite&);
void TestSuite::soak8(){
    for(auto [input,expected]:std::initializer_list<std::pair<Str,Str>>{
        {L"1回引<",L"1回引く"},{L"5確率60%",L"★5確率60%"},{L"3,000個5提供割合",L"3,000個★5提供割合"},
        {L"4確率10%",L"★4確率10%"},{L"★5確率60%",L"★5確率60%"},{L"15確率",L"15確率"},
        {L"凪星てらな",L"凪星そらな"},{L"ナギボシメラナ",L"凪星そらな"},
        {L"ナギボシソラさ",L"凪星そらな"},{L"オギボシソラナ",L"凪星そらな"},
        {L"たぶんー生",L"たぶん一生"},{L"記憶<月",L"記憶<月>"}}){
        auto text=input;
        repair(text,true);repair(text,true);
        test(text==expected,L"M03 P0-01 P1-01 normalized once "+input);
    }
    reconcileCases(*this);
    if(!hasFixture(root/L"build/qa/v8-soak/header-35284.png"))return;
    refreshCases(*this);
    auto& engine=preparedOcr(replayGpu(),L"v6m");
    logLine(L"V8 "+engine.adapter+L" / "+engine.tier);
    const bool active=engine.accelerated() && engine.tier==L"v6M";
    test(active,L"V8 soak replay requires active accelerated v6M");
    if(!active)return;
    auditSoak8(*this,engine);
    roundTwoSoak8(*this);
    storyCases(*this,engine);
    scanCases(*this,engine);
    geometryCases(*this,engine);
}
}
