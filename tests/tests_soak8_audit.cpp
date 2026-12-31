#include "video8.h"
#include "app_controller.h"
#include "label_ink.h"

namespace md {
namespace {
constexpr auto origin=Clock::time_point{}+20s;
Block row(Rect r,Str ja){
    return {BlockKind::Ui,r,std::move(ja),L"",{r}};
}
void install(ScanState& s,const Frame& f,const Blocks& rows){
    auto h=screen8(f);
    s.anchors.screen=h;
    s.anchors.ui.begin(f,h,rows);
    s.anchors.ui.published(rows);
    s.initialized=s.anchors.showingUi=true;
}

// Feed the original OCR record at the original time, without first installing
// a complete title. A successful confirmation goes through the same candidate
// and commit path as a cached translation in processUi.
void skills(TestSuite& suite){
    struct Event {int frame;Rect box;const wchar_t* text;};
    auto replay=[&](std::initializer_list<Event> events){
        auto state=std::make_unique<ScanState>();
        auto& s=*state;
        s.route=ScanRoute::Skills;
        auto& watch=s.anchors.skills;
        int paints=0;
        auto first=events.begin()->frame;
        for(auto& e:events){
            auto fOwner=load8(e.frame);
            const auto& f=*fOwner;
            auto v=f.rect();
            auto t=origin+(e.frame-first)*1000ms/30;
            watch.changed(f,v,t);
            if(e.frame==first)s.scheduler.automatic.request(t,true);
            if(!s.uiDue(t))return false;
            watch.started(t);
            s.scheduler.automatic.cancel();
            Blocks rows{row(e.box,e.text)};
            if(watch.needsConfirmation(rows,v,t)){
                if(e.frame!=first)return false;
                s.scheduler.automatic.request(t);
                if(s.uiDue(t+179ms))return false;
                continue;
            }
            if(e.frame==first)return false;
            auto h=screen8(f);
            UiAttempt attempt(s.ticket(ManualTrigger::Ordinary,false));
            attempt.candidate.begin(f,h,rows);
            if(attempt.candidate.observe(f,h,UiPhase::autoRequest,true).stale)return false;
            rows.front().ko=L"완성";
            if(!attempt.canPublish(s,rows,rows))return false;
            attempt.commit(s);
            watch.remember(rows,v,t);
            if(!attempt.finish(s,rows,t))return false;
            ++paints;
        }
        return paints==1 && s.anchors.showingUi;
    };
    suite.test(replay({{44300,{2989,1805,616,94},L"インビジブル・ア"},
                       {44306,{2721,1811,798,83},L"インビジブル・アサシン"}}),L"P1-1 F44300 first unconfirmed ultimate");
    suite.test(replay({{52244,{1744,379,656,77},L"ズントライデント"},
                       {52250,{1597,365,640,64},L"フローズントライデント"}}),L"P1-1 F52244 upper banner loses its prefix");
    suite.test(replay({{52439,{2903,1810,660,87},L"インフィニットチア"},
                       {52445,{2722,1810,810,87},L"インフィニットチアーズ"}}),L"P1-1 F52439 first truncated cheer");
    SkillWatch sequence;
    Rect view{0,0,3840,2160};
    bool ok=true;
    for(auto e:std::initializer_list<Event>{
        {52439,{2903,1810,660,87},L"インフィニットチア"},
        {52445,{2722,1810,810,87},L"インフィニットチアーズ"},
        {52451,{2714,1811,810,83},L"インフィニットチアーズ"},
        {52457,{2706,1803,822,99},L"インフィニットチアーズ"},
        {52460,{2757,1809,763,91},L"フィニットチアーズ"},
        {52468,{2713,1810,808,87},L"インフィニットチアーズ"},
        {52474,{2836,1805,578,100},L"フニトチア"},
        {52480,{2716,1813,801,80},L"インフィニットチアーズ"}}){
        auto t=origin+(e.frame-52439)*1000ms/30;
        auto fOwner=load8(e.frame);
        const auto& f=*fOwner;
        sequence.changed(f,view,t);
        sequence.started(t);
        Blocks rows{row(e.box,e.text)};
        bool pending=sequence.needsConfirmation(rows,view,t);
        if(e.frame==52439){ok&=pending;continue;}
        if(e.frame==52460 || e.frame==52474){
            ok&=pending && sequence.ultimate.displayed && rows.front().box==sequence.ultimate.displayed->box &&
                rows.front().ja==L"インフィニットチアーズ";
        }else{
            ok&=!pending;
            rows.front().ko=L"치어스";
            sequence.remember(rows,view,t);
        }
    }
    suite.test(ok,L"P1-1 F52439-52480 long suffix and fragmented flash never shrink a still active name");
    SkillWatch watch;
    auto first=row({1660,365,517,66},L"隣接光ダメージ[強]");
    auto next=row({1737,362,358,73},L"隣接呪い[強]");
    Blocks previous{first},replacement{next};
    bool firstRead=watch.needsConfirmation(previous,view,origin);
    bool original=watch.needsConfirmation(previous,view,origin+180ms);
    previous.front().ko=L"빛 피해";
    watch.remember(previous,view,origin+180ms);
    bool firstChange=watch.needsConfirmation(replacement,view,origin+360ms);
    bool untouched=replacement.front().ja==next.ja && replacement.front().ko.empty();
    replacement={next};
    bool confirmed=!watch.needsConfirmation(replacement,view,origin+540ms);
    replacement.front().ko=L"저주";
    watch.remember(replacement,view,origin+540ms);
    suite.test(firstRead && !original && firstChange && untouched && confirmed &&
               watch.banner.displayed && watch.banner.displayed->ja==next.ja && watch.banner.displayed->ko==L"저주",
               L"P1-2 repeated different shorter skill replaces previous damage type");
    SkillBanner guard;
    guard.remember(previous,view,false,origin);
    Blocks part{row({1660,365,250,66},L"隣接光")};
    bool once=guard.restore(part,view,origin+180ms);
    part={row({1660,365,250,66},L"隣接光")};
    bool twice=guard.restore(part,view,origin+360ms);
    guard.remember(previous,view,false,origin);
    suite.test(once && !twice && !guard.restore(part,view,origin+501ms),L"P1-2 recovery expires and cannot refresh itself");
}

void evidence(TestSuite& suite){
    std::array<uint8_t,48*12> rules{},word{};
    rules.fill(20);
    for(int y:{1,10})std::fill_n(rules.begin()+48*y,48,uint8_t{110});
    word=rules;
    for(int x=1;x<48;x+=4)word[5*48+x]=240;
    auto verdict=LabelInk::compare(word,rules);
    Rect box{240,220,192,48};
    auto render=[&](const auto& samples){
        OwnedFrame f(960,540);
        fill8(f,f.rect(),0xff141414);
        for(int y=0;y<12;++y)for(int x=0;x<48;++x)
            fill8(f,{box.x+4*x,box.y+4*y,4,4},0xff000000u+0x010101u*samples[y*48+x]);
        return f;
    };
    auto live=render(word),gone=render(rules);
    UiObserver snap;
    UiChangeSet snapChange;
    Blocks rows{{BlockKind::Ui,box,L"報酬",L"보상",{box}}},missing;
    snap.begin(live,screen8(live),rows);
    snap.published(rows);
    snap.snapshot().reconcile(gone,missing);
    suite.test(!verdict.stationary() && verdict.vanished() && missing.empty() &&
               (snapChange=snap.observe(gone,screen8(gone),UiPhase::displayed)).stale && snap.snapshot().withdrawn({},gone),
               L"P1-3 two rules cannot preserve twelve vanished glyph samples");
    for(auto& value:word)value=uint8_t(255-value);
    for(auto& value:rules)value=uint8_t(255-value);
    live=render(word);
    gone=render(rules);
    snap.begin(live,screen8(live),rows);
    snap.published(rows);
    bool vanished=!snap.snapshot().canRepaint(gone) && (snapChange=snap.observe(gone,screen8(gone),UiPhase::displayed)).stale;
    auto removed=snap.retireChanged(snapChange);
    suite.test(vanished && removed && removed->empty(),L"R2 P1-2 dark glyphs lost on a static pale panel retire immediately");
    auto fOwner=load8(11160);
    const auto& f=*fOwner;
    Rect desc{1494,1169,1260,72};
    auto cropped=f;
    fill8(cropped,{desc.x+desc.w*39/48,desc.y,desc.w-desc.w*39/48,desc.h},0xff171717);
    rows={{BlockKind::Ui,desc,L"銀の魔女Main第4階層のBossをクリアする",L"설명",{desc}}};
    snap.begin(f,screen8(f),rows);
    snap.published(rows);
    missing.clear();
    snap.snapshot().reconcile(cropped,missing);
    suite.test(missing.empty() && (snapChange=snap.observe(cropped,screen8(cropped),UiPhase::displayed)).stale,
               L"P1-3 F11160 final nine columns lost");
    cropped=f;
    fill8(cropped,{desc.x+desc.w*40/48,desc.y,desc.w-desc.w*40/48,desc.h},0xff171717);
    snap.begin(f,screen8(f),rows);
    snap.published(rows);
    suite.test(!snap.snapshot().canRepaint(cropped),L"R3 P2-4 F11160 final eight columns prevent paint before analysis");
    bool clipped=(snapChange=snap.observe(cropped,screen8(cropped),UiPhase::displayed)).stale;
    removed=snap.retireChanged(snapChange);
    suite.test(clipped && removed && removed->empty(),L"R2 P1-2 F11160 final eight columns lost");
    for(int width:{1920,3840}){
        auto base=width==3840?f:scaled6(f,width);
        auto shifted=base;
        int delta=width==1920?1:4;
        auto r=hudBox(base.rect(),247,50,661,148);
        for(int y=r.y;y<r.bottom();++y){
            auto at=size_t(y)*width+r.x;
            std::copy_n(base.data.data()+at,r.w,shifted.data.data()+at+delta*width+delta);
        }
        rows={{BlockKind::Ui,r,L"ミッション",L"미션",{r}}};
        snap.begin(base,screen8(base),rows);
        snap.published(rows);
        missing.clear();
        snap.snapshot().reconcile(shifted,missing);
        snapChange=snap.observe(shifted,screen8(shifted),UiPhase::displayed);
        suite.test(!snapChange.replaced && missing.size()==1 && !snap.retireChanged(snapChange),L"P2-1 diagonal F11160 "+std::to_wstring(width));
    }
}
void lateBody(TestSuite& suite){
    auto beforeOwner=load8(20138),afterOwner=load8(20220);
    const auto& before=*beforeOwner,&after=*afterOwner;
    auto state=std::make_unique<ScanState>();
    auto& s=*state;
    auto v=before.rect();
    Blocks rows{{BlockKind::Ui,{2166,653,1248,175},L"秋野かえで＆水波レナの新限定キオが封入＆提\n開催期間 2027/01/0411:59まで",
                 L"일부",{{2166,653,1248,72},{2370,756,840,72}}}};
    install(s,before,rows);
    bool skip=false;
    s.observeUi(before,v,screen8(before),origin,false,skip);
    s.scheduler.automatic={};
    s.scheduler.automatic.start(origin,AutoScan::Start::PreservePending);
    auto check=[&](Clock::time_point at){
        bool change=s.observeUi(after,v,screen8(after),at,false,skip);
        s.anchors.screen=screen8(after);
        if(change)s.scheduleRefresh(at,false);
        return s.anchors.changes.bodyArrived;
    };
    bool early=check(origin+30ms);
    bool eligible=!check(origin+60ms) && check(origin+120ms) && s.uiDue(origin+120ms);
    suite.test(!early && eligible,L"P1-4 F20138 missing upper line triggers a settled F20220 body read");
    OwnedFrame base(3840,2160);
    fill8(base,v,0xff121212);
    Rect area=hudBox(v,2120,305,3590,1690);
    auto raised=base;
    for(int j=1;j<21;++j)for(int i=1;i<90;i+=4){
        int y=area.y+(4*j+1)*area.h/96;
        int x=area.x+(4*i+1)*area.w/384;
        base.data[size_t(y)*v.w+x]=raised.data[size_t(y)*v.w+x]=0xffffffff;
        x=area.x+(4*i+3)*area.w/384;
        raised.data[size_t(y)*v.w+x]=0xffffffff;
    }
    auto initial=base.hash(area,true),increased=raised.hash(area,true);
    ContentWatch watch;
    watch.seed(base,v,{},true,false);
    bool baseline=watch.settled(base,origin),one=watch.settled(raised,origin+25ms);
    bool two=!watch.settled(raised,origin+114ms) && watch.settled(raised,origin+115ms);
    int repeats=0;
    for(int n=0;n<80;++n)repeats+=watch.settled(raised,origin+120ms+n*25ms);
    suite.test(initial[97]==60 && increased[97]==120 && !baseline && !one && two && !repeats,
               L"P2-2 baseline 60, 60, 120, 120 triggers one bounded rescan");
}
void repaint(TestSuite& suite){
    for(int mode:{1,2}){
        auto state=std::make_unique<ScanState>();
        auto& s=*state;
        Config cfg;
        cfg.bgRefresh=mode;
        auto interval=refreshInterval(mode);
        auto fOwner=load8(11160);
        const auto& f=*fOwner;
        auto title=hudBox(f.rect(),247,50,661,148);
        Blocks rows{{BlockKind::Ui,title,L"ミッション",L"미션",{title}}};
        install(s,f,rows);
        auto gone=f;
        fill8(gone,title,0xff161616);
        RefreshLayer layer;
        bool ok=drawCached(layer,f,rows,cfg);
        auto initial=layer.refreshedAt();
        CaptureCadence cadence;
        auto pass=cadence.begin(initial,100,mode);
        auto at=cadence.wake(initial,mode,true,initial);
        auto paint=cadence.begin(at,100,mode);
        bool old=s.refreshFrame(layer,gone,false,at,Clock::time_point::max())!=nullptr;
        bool throttled=layer.attemptedAt()==at && !layer.due(at+interval-1ms) && layer.due(at+interval);
        fill8(gone,gone.rect(),0xff000000);
        bool black=s.refreshFrame(layer,gone,false,at+interval,Clock::time_point::max())!=nullptr;
        suite.test(throttled && layer.attemptedAt()==at+interval && !layer.due(at+interval+1ms) &&
                   cadence.wake(at+interval,mode,true,layer.attemptedAt())==std::min(initial+100ms,at+2*interval),
                   L"R2 P2-8 rejected captures advance throttle without painting "+std::to_wstring(mode));
        suite.test(ok && pass.analyze && !paint.analyze && at==initial+interval && !old && !black &&
                   initial==layer.refreshedAt(),L"P2-3 no paint on missing heading or transition "+std::to_wstring(mode));
    }
    CaptureCadence clock{origin+100ms};
    auto late=clock.begin(origin+99ms,100,2);
    auto due=clock.begin(origin+100ms,100,2);
    suite.test(!late.analyze && late.deadline==origin+100ms && !late.canCapture(origin+99ms) &&
               due.analyze && due.deadline==origin+133ms && due.canCapture(origin+100ms),
               L"P2-4 analysis takes priority over a +99 ms paint");
    OwnedFrame f(960,540);
    fill8(f,f.rect(),0xff202020);
    Rect r{210,150,340,52};
    Blocks rows{{BlockKind::Ui,r,L"ミッション",L"미션",{r}}};
    RefreshLayer layer;
    Config cfg;
    bool drawn=drawCached(layer,f,rows,cfg);
    auto t=layer.refreshedAt();
    auto noisy=f;
    if(!drawn || layer.regions().empty() || layer.regions().front().lines.empty() ||
       layer.regions().front().lines.front().glyphs.empty()){
        suite.test(false,L"P2-6 expected a rendered glyph mask");
        return;
    }
    const auto& cores=layer.regions().front().lines.front().glyphs;
    noisy.data[cores.front()]+=3;
    noisy.data[cores.back()]+=3;
    int changed=0;
    for(int i=1;i<=16;++i)changed+=refreshBackground(layer,i%2?noisy:f,t+i*66ms);
    auto tint=f;
    fill8(tint,r,0xff202023);
    bool coherent=refreshBackground(layer,tint,t+17*66ms);
    auto flash=tint;
    flash.data[cores.front()]=0xfff0f0f0;
    suite.test(drawn && changed==0 && coherent && refreshBackground(layer,flash,t+18*66ms),
               L"P2-6 alternating isolated +3 noise, coherent tint, single strong core");
    auto storage=layer.image();
    Reply pending{1,f.rect(),layer.snapshot(),false,true};
    auto other=layer.snapshot();
    std::atomic_bool release=false;
    UINT32 observed=0;
    bool completed=false;
    auto expected=storage->data[cores.front()];
    std::jthread presenter([&release,&observed,&completed,offset=cores.front(),message=std::move(pending)]()mutable{
        auto deadline=Clock::now()+5s;
        while(!release.load()){
            if(Clock::now()>=deadline)return;
            std::this_thread::yield();
        }
        observed=message.layer->data[offset];
        completed=true;
        message.layer.reset();
    });
    bool blocked=!layer.writable() && !refreshBackground(layer,f,t+19*66ms);
    other.reset();
    blocked&=!layer.writable();
    release=true;
    auto deadline=Clock::now()+5s;
    while(!layer.writable() && Clock::now()<deadline)std::this_thread::yield();
    // No join or separate completion fence before reading the result.
    suite.test(blocked && layer.writable() && completed && observed==expected && refreshBackground(layer,f,t+20*66ms) && layer.image()==storage,
               L"P2-5 pending replacement and UI completion release the shared surface in order");
}

void textAndGeometry(TestSuite& suite,TimedOcr& engine){
    Str interjection=L"あー生き返った！";
    repair(interjection,true);
    bool lifetime=interjection==L"あー生き返った！";
    for(Str sample:{L"ー生ない",L"ー生なかった",L"ー生忘",L"ー生分",L"ー生懸",L"ー生終",L"ー生かけ",L"ー生かか",L"もうー生",L"たぶんー生"}){
        auto expected=sample;
        expected[expected.find(L'ー')]=L'一';
        repair(sample,true);
        lifetime&=sample==expected;
    }
    suite.test(lifetime,L"R2 P2-7 preserve interjection and repair only positive lifetime contexts");
    Str phrase=L"たぶんー生なかっただろうし";
    repair(phrase,true);
    suite.test(phrase==L"たぶん一生なかっただろうし",L"R3 P2-5 full lifetime expression");
    for(Str sample:{L"えー生なの？",L"あー生き返った！",L"エネルギー生成",L"もうー生成",L"ー生な",L"ー生か"}){
        auto repaired=sample;
        repair(repaired,true);
        suite.test(repaired==sample,L"R3 P2-5 lexical boundary "+sample);
    }
    for(Str sample:{L"エネルギー生成",L"割引<期間限定>",L"ナギボシソラ！",L"ナギボシソラ\nナ",L"ナギボシソラ。"}){
        auto repaired=sample;
        repair(repaired,true);
        suite.test(repaired==sample,L"P2-11 preserve complete word or punctuation "+sample);
    }
    OwnedFrame blank(3840,2160);
    fill8(blank,blank.rect(),0xff303030);
    Blocks fields{row({331,925,274,84},L"総攻撃力"),row({1069,1740,494,90},L"推奨Lv.20"),
                  row({2254,1745,526,82},L"推奨 1,680～")};
    arrangeUi(blank,blank.rect(),fields);
    auto find=[&](const Blocks& rows,std::wstring_view name){
        return std::ranges::any_of(rows,[&](const Block& b){return b.ja==name;});
    };
    suite.test(find(fields,L"総攻撃力") && find(fields,L"推奨Lv.20") && find(fields,L"推奨 1,680～"),
               L"P2-12 no icon substitution outside a numeric quest column");
    auto homeOwner=load8(25716);
    const auto& home=*homeOwner;
    auto title=row({440,342,384,146},L"ボクとあの子の\n火星ぶらり旅");
    title.lines={{440,342,384,79},{440,409,340,79}};
    Blocks event{title,row({244,1914,196,83},L"光の間"),row({1278,1940,228,59},L"ユニオン")};
    finishUi(home,home.rect(),event,false);
    auto recognized=engine.scan(home,home.rect(),suite.cfg,true).value();
    suite.test(find(event,title.ja) && std::ranges::any_of(recognized,[](const Block& b){return b.ja.contains(L"火星ぶらり旅");}),
               L"P2-10 F25716 Home preserves the two-line event heading");
    auto missionOwner=load8(11160);
    const auto& mission=*missionOwner;
    Blocks objectives{row({247,50,414,98},L"ミッション"),row({197,597,438,89},L"ウィークリー"),
                      row({1490,793,1392,82},L"チャレンジを3回クリア")};
    int attempts=0;
    auto native=[&](const Frame&,Rect area)->Blocks{
        if(area!=hudBox(mission.rect(),192,850,590,997))return {};
        ++attempts;
        return {row({200,880,355,81},L"チャレンジ")};
    };
    recoverUiRegions(mission,mission.rect(),objectives,native);
    recoverUiRegions(mission,mission.rect(),objectives,native);
    suite.test(attempts==1 && find(objectives,L"チャレンジ") && find(objectives,L"チャレンジを3回クリア"),
               L"P2-13 objective text never suppresses the native Mission tab recovery");
    auto history=scaled6(*load8(27033),338,190);
    auto v=history.rect();
    // Retain both close diagonals even at a subpixel HUD scale.
    for(int sign:{-1,1})for(int i=-21;i<=21;i+=3)if(abs(i)>=6){
        int x=(1835+sign*i)*v.w/1920,y=(51+i)*v.h/1080;
        history.data[size_t(y)*v.w+x]=0xffffffff;
    }
    for(int i=-21;i<=21;i+=3)
        history.data[size_t((51+i)*v.h/1080)*v.w+1835*v.w/1920]=0xff151515;
    int rail=MulDiv(3795,v.w,3840);
    fill8(history,{rail,0,1,v.h},0xff101010);
    Blocks log{row({41,17,110,7},L"切れた行"),row({41,41,62,8},L"凪星そらな"),row({43,64,80,8},L"大丈夫")};
    filterForeground(history,v,log);
    suite.test(foreground(history,v).close && !find(log,L"切れた行") && find(log,L"大丈夫"),
               L"P2-8 338x190 physical history rail");
}

void headers(TestSuite& suite){
    OwnedFrame crop(768,192);
    std::array<int,5> widths{1920,1280,960,640,320};
    std::array<int,5> hits{};
    std::vector<OwnedFrame> clients;
    for(auto w:widths)clients.emplace_back(w,w*9/16);
    for(int i=35150;i<=35284;++i){
        auto headerOwner=load8(i,L"header-");
        const auto& header=*headerOwner;
        for(int y=0;y<crop.h;++y)std::copy_n(header.data.data()+size_t(y)*header.w,crop.w,crop.data.data()+size_t(y)*crop.w);
        for(size_t j=0;j<widths.size();++j){
            auto& f=clients[j];
            auto reduced=scaled6(crop,f.w/5,f.w/20);
            for(int y=0;y<reduced.h;++y)std::copy_n(reduced.data.data()+size_t(y)*reduced.w,reduced.w,f.data.data()+size_t(y)*f.w);
            auto v=f.rect();
            Blocks rows{row(hudBox(v,60,43,661,152),L"スクラッチ")};
            arrangeUi(f,v,rows);
            hits[j]+=rows.size()==1 && rows[0].clipped && rows[0].box.x>=MulDiv(238,f.w,3840) &&
                     rows[0].box.x<=MulDiv(291,f.w,3840);
        }
    }
    for(size_t i=0;i<hits.size();++i)suite.test(hits[i]==135,L"P2-9 Scratch "+std::to_wstring(widths[i])+L"w "+std::to_wstring(hits[i])+L"/135");
}

void typing(TestSuite& suite){
    StoryTracker tracker;
    Signature sig{};
    Blocks rows{row({220,145,390,84},L"続きを\n書く")};
    rows.front().kind=BlockKind::Dialogue;
    int scans=0;
    auto previous=Clock::time_point{};
    bool spaced=true;
    for(int i=0;i<=80;++i){
        auto t=origin+25ms*i;
        for(int j=0;j<10;++j)sig[1][i*10+j]=240;
        tracker.observeStory(sig,t,i==0);
        if(!tracker.storyPass(t,210,false))continue;
        spaced&=previous==Clock::time_point{} || t-previous>=90ms;
        previous=t;
        ++scans;
        tracker.holdIncomplete(rows,true,t);
    }
    suite.test(scans>=2 && scans<=11 && spaced && tracker.storyPass(origin+2025ms,210,true).has_value(),
               L"P2-7 continuous growth keeps a minimum OCR retry interval and diamond bypass");
    tracker={};
    Signature growing{};
    growing[1].fill(240);
    tracker.observeStory(growing,origin,false);
    rows.front().ja=L"契約は契約なんだから\nものはついでと思っておこうよ。";
    suite.test(tracker.holdIncomplete(rows,true,origin+25ms) &&
               !tracker.holdIncomplete(rows,true,origin+225ms),L"P2-7 verify a full stop on a moving tail");
}
void corridor(TestSuite& suite,TimedOcr& engine){
    auto base=*load8(8040);
    auto strip=OwnedFrame::load(suite.dir/L"v5-replay/c05_055.png");
    auto v=base.rect();
    for(int y=2040;y<2160;++y)
        std::copy_n(strip.data.data()+size_t(y)*v.w,v.w,base.data.data()+size_t(y)*v.w);
    auto rows=engine.scan(base,v,suite.cfg,true).value();
    bool recognized=std::ranges::any_of(rows,[](const Block& b){return b.ja.contains(L"気持ち");});
    auto state=std::make_unique<ScanState>();
    state->route=ScanRoute::Map;
    auto& ui=state->anchors.ui;
    install(*state,base,rows);
    auto moving=base;
    fill8(moving,{1200,850,1440,930},0xff353540);
    bool steady=!(state->anchors.changes=ui.observe(moving,screen8(moving),UiPhase::displayed)).stale &&
                !state->discontinuity(moving,screen8(moving),false);
    auto erased=moving;
    fill8(erased,{525,345,735,185},0xfffaf2e3);
    bool lost=(state->anchors.changes=ui.observe(erased,screen8(erased),UiPhase::displayed)).stale;
    auto closed=moving;
    fill8(closed,{0,194,1520,494},0xff1c1c1c);
    bool exit=(state->anchors.changes=ui.observe(closed,screen8(closed),UiPhase::autoRequest)).stale &&
              state->discontinuity(closed,screen8(closed),false,UiPhase::autoRequest,&ui,state->anchors.changes);
    suite.test(guideLayout(base,v)==GuideLayout::Corridor && recognized && steady && lost && exit,
               L"P2-14 Corridor keeps real speech through scenery and rejects erased text and dismissal");
    auto first=base;
    fill8(first,{525,440,735,90},0xfffaf2e3);
    bool skip=false;
    auto panel=first.speechPanel(v);
    state->anchors.observePanel(first,panel);
    state->observeUi(first,v,screen8(first),origin,true,skip);
    state->scheduler.automatic={};
    UiAttempt attempt(state->ticket(ManualTrigger::Ordinary,false));
    auto& candidate=attempt.candidate;
    UiChangeSet candidateChange;
    candidate.begin(first,screen8(first),{row({525,345,735,87},L"気持ちがね、パンパンで")});
    bool appended=(candidateChange=candidate.observe(base,screen8(base),UiPhase::autoRequest)).stale && candidateChange.growth &&
        !state->discontinuity(base,screen8(base),false,UiPhase::autoRequest,&candidate,candidateChange);
    state->scheduleRefresh(origin+30ms,false,true);
    suite.test(panel.w && appended && !state->uiDue(origin+194ms) && state->uiDue(origin+195ms),
               L"R2 P2-3 new Corridor line outside candidate boxes waits for typing settlement");
}
}
void auditSoak8(TestSuite& suite,TimedOcr& engine){
    skills(suite);
    evidence(suite);
    lateBody(suite);
    repaint(suite);
    typing(suite);
    headers(suite);
    textAndGeometry(suite,engine);
    corridor(suite,engine);
}
}
