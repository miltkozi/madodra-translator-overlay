#include "translation.h"
#include "tests.h"
#include "scan_state.h"
#include "ui_ocr.h"
#include "test_frames.h"
#include <set>

namespace md {
namespace {
enum class ThrowAt { Observe, Consume, Progress };

bool drainsAfterException(TranslationExecutor& pool,ThrowAt where){
    std::atomic_int started=0,drained=0;
    const auto deadline=Clock::now()+2s;
    auto request=[&](size_t index,const Cancel& stop){
        ++started;
        if(index==0 && where!=ThrowAt::Observe){
            while(started<2 && Clock::now()<deadline)Sleep(1);
            return Str(L"first");
        }
        while(!stop() && Clock::now()<deadline)Sleep(1);
        if(stop())++drained;
        return Str(L"late");
    };
    struct CoordinatorError {};
    bool consumed=false;
    auto observe=[&]{
        if(where==ThrowAt::Observe && started==2)throw CoordinatorError{};
    };
    auto consume=[&](size_t,TranslationExecutor::Reply&){
        consumed=true;
        if(where==ThrowAt::Consume)throw CoordinatorError{};
    };
    auto progress=[&]{
        if(where==ThrowAt::Progress && consumed)throw CoordinatorError{};
    };
    constexpr auto policy=TranslationExecutor::Policy::Labels;
    try{
        pool.run(2,2,policy,request,[]{return false;},observe,consume,progress);
        return false;
    }catch(const CoordinatorError&){
        if(started!=2 || drained!=(where==ThrowAt::Observe?2:1))return false;
    }
    // The next batch must have a fresh stop flag and no late completions.
    int replies=0;
    return pool.run(3,2,policy,[](size_t,const Cancel& stop){return Str(stop()?L"stopped":L"fresh");},
                    []{return false;},{},[&](size_t,TranslationExecutor::Reply& reply){
                        if(reply.text==L"fresh")++replies;
                    }) && replies==3;
}

bool storySlots(TranslationExecutor& pool,unsigned slots,size_t expected){
    Cache cache;
    History history;
    Blocks rows;
    for(int i=0;i<6;++i)rows.push_back({BlockKind::Dialogue,{},L"物語"+std::to_wstring(i),{}});
    std::mutex lock;
    std::condition_variable arrived;
    std::set<std::thread::id> lanes;
    auto result=translateStory(rows,[&](const Str& input,const History&,const Cancel&,bool){
        std::unique_lock guard(lock);
        lanes.insert(std::this_thread::get_id());
        arrived.notify_all();
        require(arrived.wait_for(guard,1s,[&]{return lanes.size()>=expected;}),"Story lane timeout");
        return input;
    },cache,history,6,[]{return false;},nullptr,{},{},{&pool,{}},slots);
    if(!result || lanes.size()!=expected || history.size()!=rows.size())return false;
    for(size_t i=0;i<rows.size();++i)if(history[i].first!=rows[i].ja)return false;
    return true;
}

bool contains7(const Blocks& rows,std::wstring_view text){
    return std::ranges::any_of(rows,[&](const Block& b){return b.ja.contains(text);});
}
int inkHeight(const Frame& layer,Rect r,UINT32 target){
    int first=r.bottom(),last=r.y;
    for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x){
        auto p=layer.pixels()[size_t(y)*layer.w+x];
        if((p>>24)<245)continue;
        auto close=[&](int c){return abs(int(p>>c&255)-int(target>>c&255))<=10;};
        if(close(0) && close(8) && close(16)){
            first=std::min(first,y);
            last=y+1;
        }
    }
    return std::max(0,last-first);
}
}

void TestSuite::v7Units(){
    Str reaction=L"え～っ!？\n何それ？",other=L"どど～ん！";
    repairDialogue(reaction);
    repairDialogue(other);
    test(reaction==L"え〜っ!?\n何それ？" && other==L"どど～ん！",L"V7 normalize a mixed-width reaction only");
    Str orb=L"プリズムオープ",unrelated=L"プリズムオープン",requirement=L"条件 パーティ2,530";
    repairLabel(orb);repairLabel(unrelated);repairLabel(requirement);
    test(orb==L"プリズムオーブ" && unrelated==L"プリズムオープン" && requirement==L"条件パーティ2,530",
         L"V7 exact orb label and party requirement");
    Str fadeTitle=L"もう何も恐くない Episode11",ellipsis=L"夢の中で逢った、ような……Epsode5";
    repairEpisode(fadeTitle);repairEpisode(ellipsis);
    test(fadeTitle==L"もう何も恐くないEpisode11" && ellipsis==L"夢の中で逢った、ような… Episode5",
         L"V7 stable numbered title separators");
    {
        OwnedFrame f(640,360);
        Blocks rows{{BlockKind::Dialogue,{30,200,400,50},L"擬像遷移！～ん！",{}}};
        rows.front().ruby={{30,170,120,26}};
        auto retry=[&](Str value){
            recoverRubyKana(f,f.rect(),rows,[&](const Frame&,Rect r){return Blocks{{BlockKind::Dialogue,r,value,{}}};});
        };
        retry(L"擬像遷移！どど～ん？");
        bool held=rows.front().ja==L"擬像遷移！～ん！";
        retry(L"擬像遷移！　どど～ん！");
        test(held && rows.front().ja==L"擬像遷移！どど～ん！" && rows.front().ruby.size()==1,
             L"V7 isolated ruby retry requires both original anchors");
    }
    test(fuzzySpeakerMatch(L"凪星そちな")==L"凪星そらな" &&
         fuzzySpeakerMatch(L"エリュー・アリアドネ・ミク二")==L"エリュー・アリアドネ・ミクニ",
         L"V7 loaded glossary cast aliases");
    GlossaryMatcher cast(L"# === 등장인물 ===\n青山千春 => A\n青山千夏 => B\nカタリナ・ソフィア => C");
    test(cast.speakerMatch(L"青山千秋")==L"青山千秋" && cast.speakerMatch(L"青山千")==L"青山千" &&
         cast.speakerMatch(L"青山")==L"青山" && cast.speakerMatch(L"未知の人物")==L"未知の人物" &&
         cast.speakerMatch(L"青山千春")==L"青山千春" &&
         cast.speakerMatch(L"力タリナ・ソフイア")==L"カタリナ・ソフィア",L"V7 ambiguous, short, unknown and two edits");
    GlossaryMatcher mixed(L"# === 등장인물 ===\n青山千春 => A\n青山千秋子 => B");
    test(mixed.normalize(L"青山千秋",true,true)==L"青山千秋",L"V7 mixed-length cast tie stops correction");
    test(unknownSpeaker(L"？？") && unknownSpeaker(L"???") && unknownSpeaker(L"？？？？") &&
         !unknownSpeaker(L"?") && !unknownSpeaker(L"?????") && !unknownSpeaker(L"?名前"),L"V7 unknown plate length");
    for(Str text:{L"限界突破Lv. XXXXX",L"限界突破Lv× x X × x",L"限界突破Lv. xx"}){
        Block b{BlockKind::Ui,{100,100,400,40},text,{},{{100,100,400,40}}};
        int expected=text.ends_with(L"xx")?258:169;
        test(cleanUiLine(b) && cleanUiLine(b) && (b.ja==L"限界突破Lv." || b.ja==L"限界突破Lv") &&
             b.box.w==expected &&
             b.lines.size()==1 && b.lines.front()==b.box && b.clipped,L"V7 preserve butterfly icons "+text);
    }
    const auto t=Clock::time_point{}+10s;
    for(int mode:{0,1,2}){
        ScanState state;
        Signature sig{};
        auto cap=mode==0?420ms:mode==1?120ms:100ms;
        for(auto d=0ms;d<cap;d+=25ms){
            sig[1].fill((d/25ms)%2?190:70);
            state.dialogue.observeStory(sig,t+d,d==0ms);
        }
        test(!state.dialogue.storyPass(t+cap-1ms,210,mode==1,mode==2) &&
             state.dialogue.storyPass(t+cap,210,mode==1,mode==2).has_value(),
             L"V7 noisy lower deadline "+std::to_wstring(cap.count()));
    }
    ScanState fade;
    fade.dialogue.staleCenter();
    Signature sig{};
    for(int i=1;i<=4;++i){sig[7].fill(uint8_t(12*i));fade.dialogue.observeStory(sig,t+25ms*i,false);}
    test(fade.dialogue.pendingCenter() && fade.dialogue.storyPass(t+310ms,210,false)==NarrationScan::Confirmed,L"V7 cumulative narration fade");
    ScanState verified;
    verified.dialogue.staleCenter();
    sig[3].fill(120);
    sig[3].front()=0;
    test(!different(verified.dialogue.signature(),sig,true,false),L"V7 empty title ignores background changes");
    sig[3].front()=255;
    test(different(verified.dialogue.signature(),sig,true,false),L"V7 new gold title rearms scan");
    verified.dialogue.acceptVerified(sig,NarrationScan::Skip);
    verified.dialogue.observeStory(sig,t,false);
    test(verified.dialogue.pendingCenter() && !verified.dialogue.pendingLower() && verified.dialogue.storyPass(t+210ms,210,false)==NarrationScan::Confirmed,
         L"V7 lower revalidation retains center baseline");
    {
        OwnedFrame plate(1920,1080);
        auto band=cfg.regions[0].pixels(plate.rect());
        int cy=band.y+band.h/2;
        for(int x:{900,940,980,1020}){
            for(int y=cy-14;y<cy+6;++y)std::fill_n(plate.data.begin()+y*plate.w+x-4,8,0xffffffffu);
            for(int y=cy+11;y<cy+15;++y)std::fill_n(plate.data.begin()+y*plate.w+x-2,4,0xffffffffu);
        }
        Blocks rows{{BlockKind::Dialogue,cfg.regions[1].pixels(plate.rect()),L"おまえは",{}}};
        recoverUnknownSpeaker(plate,plate.rect(),band,rows);
        test(rows.size()==2 && rows.front().ja==L"？？？？",L"V7 recover all four question marks");
    }
    OwnedFrame dark(1200,700);
    auto title=readNarration(dark,dark.rect(),[](const Frame&,Rect r){
        auto part=[&](int x,int w,Str text){return Block{BlockKind::Dialogue,{r.x+x,r.y+100,w,40},text,{}};};
        return Blocks{part(510,270,L"Magical Girls】"),part(80,240,L"【1-9:魔法少女の真実/"),part(324,180,L"The Truth of")};
    });
    test(title.size()==1 && title[0].ja==L"【1-9:魔法少女の真実/The Truth of Magical Girls】" &&
         title[0].lines.size()==1,L"V7 mixed narration joins before centering");
    Cache cache(scratch/L"v7-translations.json");
    History history;
    PendingWrites writes;
    Blocks pair{{BlockKind::Speaker,{},L"未登録の人物",{}},{BlockKind::Dialogue,{},L"こんばんは",{}},{BlockKind::Choice,{},L"選択肢",{}},{BlockKind::EpisodeTitle,{},L"見出し",{}}};
    auto owner=std::this_thread::get_id();
    int active=0,peak=0;
    std::mutex requestLock;
    std::condition_variable allStarted;
    std::atomic_bool wrongThread{};
    auto cancelled=[&]{if(std::this_thread::get_id()!=owner)wrongThread=true;return false;};
    TranslationExecutor executor;
    test(drainsAfterException(executor,ThrowAt::Observe),L"Throwing observer drains active requests before pool reuse");
    test(drainsAfterException(executor,ThrowAt::Consume),L"Throwing result consumer drains its sibling before pool reuse");
    test(drainsAfterException(executor,ThrowAt::Progress),L"Throwing progress callback drains its sibling before pool reuse");
    test(storySlots(executor,0,1) && storySlots(executor,1,1) && storySlots(executor,2,2) && storySlots(executor,8,4),
         L"Story respects the one to four server slot budget and commits history in source order");
    auto status=translateStory(pair,[&](const Str& input,const History&,const Cancel& stop,bool ui){
        std::unique_lock guard(requestLock);
        peak=std::max(peak,++active);
        if(peak==4)allStarted.notify_all();
        else allStarted.wait_for(guard,500ms,[&]{return peak==4 || stop();});
        --active;
        guard.unlock();
        if(!ui)return Str(L"나그네：안녕하세요");
        return input==L"未登録の人物"?Str(L"나그네"):input;
    },cache,history,4,cancelled,&writes,{},{},{&executor,{}});
    test(status && !wrongThread && peak==4 && writes.size()==4 && writes[1].first==L"story|未登録の人物：こんばんは" &&
         pair[1].ko==L"안녕하세요" && history.size()==1 && history[0].second==L"나그네：안녕하세요",
         L"V7 four requests, caller-only polling and ordered speaker history");
    Blocks shortLine{{BlockKind::Speaker,{},L"？？？",{}},{BlockKind::Dialogue,{},L"おまえは",{}}};
    int calls=0;
    std::thread::id singleThread;
    std::atomic_bool started=false,observed=false;
    auto service=[&]{
        if(std::this_thread::get_id()!=owner)wrongThread=true;
        if(started)observed=true;
    };
    auto single=translateStory(shortLine,[&](const Str& input,const History&,const Cancel&,bool){
        singleThread=std::this_thread::get_id();
        require(singleThread!=owner && input==L"？？？：おまえは","Unexpected worker");
        started=true;
        auto deadline=Clock::now()+1s;
        while(!observed && Clock::now()<deadline)Sleep(1);
        ++calls;
        return Str(L"너는");
    },cache,history,4,cancelled,nullptr,{},{},{&executor,service});
    test(single && calls==1 && observed && !wrongThread && shortLine.front().ko==L"？？？",
         L"V7 single miss runs off-thread while caller observes and unknown speaker is free");
    {
        auto before=history;
        Blocks pending{{BlockKind::Dialogue,{},L"消える台詞",{}}};
        PendingWrites discarded;
        std::atomic_bool inFlight=false,drained=false;
        bool obsolete=false;
        auto interrupted=translateStory(pending,[&](const Str&,const History&,const Cancel& stop,bool){
            inFlight=true;
            auto deadline=Clock::now()+1s;
            while(!stop() && Clock::now()<deadline)Sleep(1);
            drained=stop();
            return Str(L"늦은 응답");
        },cache,history,4,[&]{return obsolete;},&discarded,{},{},{&executor,[&]{obsolete=inFlight.load();}});
        test(interrupted && obsolete && drained && discarded.empty() && before==history && pending.front().ko.empty(),
             L"V7 cancelled single story drains the worker and discards a late success");
    }
    Blocks ui{{BlockKind::Ui,{},L"短い",{}},{BlockKind::Ui,{},L"一番長い説明文",{}},{BlockKind::Ui,{},L"短い",{}}};
    std::vector<Str> order;
    auto sorted=translateUi(ui,cache,[&](const Str& input,const Cancel&){
        require(singleThread==std::this_thread::get_id(),"Pool not reused");
        order.push_back(input);
        return input;
    },cancelled,{},1,false,{},{&executor,{}});
    test(sorted && order.size()==2 && order.front()==ui[1].ja && ui[0].ko==ui[2].ko && ui[0].ko==ui[0].ja,
         L"V7 longest label first with duplicate destinations");
    OwnedFrame first(640,360),second(640,360);
    Canvas outer(first);
    outer.panel({40,40,100,80},0xffffffff,0,0);
    {Canvas inner(second);inner.finish();}
    outer.finish();
    Canvas again(second);again.finish();
    test(first.data[50*640+50] && std::ranges::all_of(second.data,[](UINT32 p){return !p;}),
         L"V7 nested and reused canvas never retains old alpha");

    // V7.1 soak hotfix regression unit tests
    for(Str sp:{L"SPが常りきせん",L"SPが足かきせん",L"SPが足きせん",L"SPが足常女きせん"}){
        auto actual=sp;repairLabel(actual);
        test(actual==L"SPが足りません",L"V7.1 SP shortage kisen repair "+sp);
    }
    for(Str keep:{L"SPが減りません",L"SPが戻りません"}){
        auto actual=keep;repairLabel(actual);
        test(actual==keep,L"V7.1 keep legitimate SP sentence "+keep);
    }
    {
        Str enh=L"エハンスグロウ",gacha=L"無料ガチ",match=L"プレイヤーマッ";
        repairLabel(enh);repairLabel(gacha);repairLabel(match);
        test(enh==L"エンハンスグロウ" && gacha==L"無料ガチャ" && match==L"プレイヤーマッチ",
             L"V7.1 exchange and home OCR repairs");
    }
    {
        // White party card strip bordered by dark artwork above and dark power bar below.
        OwnedFrame card(640,360);
        std::fill(card.data.begin(),card.data.end(),0xff303440u);
        for(int y=140;y<220;++y)for(int x=80;x<320;++x)card.data[size_t(y)*card.w+x]=0xffecececu;
        Block b{BlockKind::Ui,{120,141,160,78},L"粛清天使\n入名クシュ",L"숙청천사\n이리나 쿠슈",{{120,141,160,36},{120,181,160,38}}};
        OwnedFrame layer(640,360);
        test(draw(layer,card,{b},cfg) && inkHeight(layer,b.box,0xff1c1e26)>=20 &&
             inkHeight(layer,b.box,0xfff6f7fb)==0,L"V7.1 white party card strip uses dark ink");
        // Dark interior flanked by bright ornaments must stay white ink.
        OwnedFrame darkBox(640,360);
        std::fill(darkBox.data.begin(),darkBox.data.end(),0xff282c36u);
        for(int y=140;y<220;++y){
            for(int x=110;x<120;++x)darkBox.data[size_t(y)*darkBox.w+x]=0xfff0f0f0u;
            for(int x=280;x<290;++x)darkBox.data[size_t(y)*darkBox.w+x]=0xfff0f0f0u;
        }
        OwnedFrame darkLayer(640,360);
        test(draw(darkLayer,darkBox,{b},cfg) && inkHeight(darkLayer,b.box,0xfff6f7fb)>=20 &&
             inkHeight(darkLayer,b.box,0xff1c1e26)==0,L"V7.1 dark multiline box with bright flanks stays light ink");
    }
    {
        // Standalone gold Result title keeps uniform ink height even when its paired name is missing.
        OwnedFrame bg(640,360);
        std::fill(bg.data.begin(),bg.data.end(),0xff282a30u);
        Rect titleBox{360,120,220,20},nameBox{360,142,140,18};
        for(int y=124;y<136;++y)for(int x=370;x<560;x+=3)bg.data[size_t(y)*bg.w+x]=0xfff2e0a8u;
        for(int y=146;y<156;++y)for(int x=370;x<480;x+=3)bg.data[size_t(y)*bg.w+x]=0xfff6f7fbu;
        Block solo{BlockKind::Ui,titleBox,L"ディスクリート・レーザー",L"디스크리트 레이저",{titleBox}};
        Block mate{BlockKind::Ui,nameBox,L"栗根こころ",L"쿠리네 코코로",{nameBox}};
        OwnedFrame lone(640,360),paired(640,360);
        bool ok=draw(lone,bg,{solo},cfg) && draw(paired,bg,{solo,mate},cfg);
        int hSolo=inkHeight(lone,titleBox,0xfff2e0a8),hPair=inkHeight(paired,titleBox,0xfff2e0a8);
        test(ok && hSolo>=6 && abs(hSolo-hPair)<=2,L"V7.1 standalone gold Result title ink height "+
             std::to_wstring(hSolo)+L"/"+std::to_wstring(hPair));
    }
    {
        // Multi-line centered narration retires when line 2 disappears, keeps saturated red line 2, and ignores mild gap brightening.
        OwnedFrame a(1280,720),b(1280,720),c(1280,720),red(1280,720);
        std::fill(a.data.begin(),a.data.end(),0xff141620u);
        std::fill(b.data.begin(),b.data.end(),0xff141620u);
        std::fill(c.data.begin(),c.data.end(),0xffa8a8a8u);
        std::fill(red.data.begin(),red.data.end(),0xff101014u);
        Rect l1{360,280,560,42},l2{420,340,440,42};
        for(int y=l1.y+8;y<l1.bottom()-8;++y)for(int x=l1.x+8;x<l1.right()-8;x+=3){
            a.data[size_t(y)*a.w+x]=0xffffffffu;b.data[size_t(y)*b.w+x]=0xffffffffu;
            c.data[size_t(y)*c.w+x]=0xffffffffu;red.data[size_t(y)*red.w+x]=0xffffffffu;
        }
        for(int y=l2.y+8;y<l2.bottom()-8;++y)for(int x=l2.x+8;x<l2.right()-8;x+=3){
            a.data[size_t(y)*a.w+x]=0xffffffffu;c.data[size_t(y)*c.w+x]=0xffffffffu;
            red.data[size_t(y)*red.w+x]=0xffdc2828u;
        }
        StoryDisplay sd,sdRed;
        Block nar{BlockKind::Dialogue,united(l1,l2),L"一行目\n二行目",L"첫줄\n둘째줄",{l1,l2}};
        nar.narration=true;
        sd.setLayer({nar},false,false);sd.rememberInk(a,a.rect());
        sdRed.setLayer({nar},false,false);sdRed.rememberInk(red,red.rect());
        test(!sd.replaced(a) && !sd.replaced(c) && sd.replaced(b) && !sdRed.replaced(red),
             L"V7.1 centered narration retires on swapped line 2 and keeps saturated color");
    }
    {
        // UiObserver::observe rejects uniform-210 disappearance, quarter shift, and 190->40 mid-luminance loss,
        // while preserving intact white strokes with mild background dust fluctuation.
        OwnedFrame base(640,360),flat210(640,360),midLoss(640,360),distLoss(640,360),dust(640,360);
        std::fill(base.data.begin(),base.data.end(),0xff282828u);
        std::fill(flat210.data.begin(),flat210.data.end(),0xffd2d2d2u);
        Rect r{100,100,192,48};
        // Solid white block covers UiSnapshot::sample rows (102+4j) cleanly.
        for(int y=108;y<140;++y)for(int x=104;x<140;++x)base.data[size_t(y)*base.w+x]=0xfff8f8f8u;
        midLoss=base;
        for(int y=104;y<144;++y)for(int x=244;x<288;++x){
            base.data[size_t(y)*base.w+x]=0xffbebebeu; // lum 190
            midLoss.data[size_t(y)*midLoss.w+x]=0xff282828u; // lum 40
        }
        // Distributed 190->40 loss across all four quarters (below per-quarter 16%, above global veto).
        OwnedFrame distBase(640,360);
        std::fill(distBase.data.begin(),distBase.data.end(),0xff282828u);
        for(int y=108;y<140;++y)for(int x=104;x<140;++x)distBase.data[size_t(y)*distBase.w+x]=0xfff8f8f8u;
        distLoss=distBase;
        for(int q=0;q<4;++q)for(int y=140;y<148;++y)for(int x=100+q*48;x<100+q*48+36;++x){
            distBase.data[size_t(y)*distBase.w+x]=0xffbebebeu;
            distLoss.data[size_t(y)*distLoss.w+x]=0xff282828u;
        }
        // Background dust shift (40->110 across 18 samples/quarter = 72 global > 12% strokesChanged)
        // actually reaches stableProductInk() and is suppressed because white ink stays intact.
        dust=distBase;
        for(int q=0;q<4;++q)for(int y=100;y<108;++y)for(int x=100+q*48;x<100+q*48+36;++x)
            dust.data[size_t(y)*dust.w+x]=0xff6e6e6eu; // lum 110
        UiObserver snap,distSnap;
        Blocks rows{{BlockKind::Ui,r,L"ジャッジメントアース",L"저지먼트 어스",{r}}};
        auto h0=base.hash(base.rect(),false),hd=distBase.hash(distBase.rect(),false);
        snap.begin(base,h0,rows);
        distSnap.begin(distBase,hd,rows);
        test(snap.observe(flat210,flat210.hash(flat210.rect(),false),UiPhase::displayed,false).stale &&
             snap.observe(midLoss,h0,UiPhase::displayed,false).stale &&
             distSnap.observe(distLoss,hd,UiPhase::displayed,false).stale &&
             !distSnap.observe(dust,hd,UiPhase::displayed,false).stale,
             L"V7.1 stableProductInk rejects uniform-210, local and distributed 190->40 loss while surviving dust");
    }
    {
        // Home recovery without bottom keycaps cleans logo/chapter, but preserves Shop mixed-page evidence.
        OwnedFrame blank(1920,1080);
        Blocks rows{
            {BlockKind::Ui,hudBox(blank.rect(),2917,494,3534,637),L"法少そにマ力",{}},
            {BlockKind::Ui,hudBox(blank.rect(),3028,726,3284,794),L"3章スター",{}},
            {BlockKind::Ui,hudBox(blank.rect(),492,862,704,929),L"あと17日",{}},
            {BlockKind::Ui,hudBox(blank.rect(),244,1914,440,1997),L"光の間",{}},
            {BlockKind::Ui,hudBox(blank.rect(),1276,1938,1508,2005),L"ユニオン",{}}
        };
        finishUi(blank,blank.rect(),rows,false);
        auto ep=std::ranges::find(rows,L"3章スタート",&Block::ja);
        auto cd=std::ranges::find(rows,L"あと17日",&Block::ja);
        Blocks shopHome{
            {BlockKind::Ui,hudBox(blank.rect(),1200,920,2600,1020),L"時間限定パック販売中",{}},
            {BlockKind::Ui,hudBox(blank.rect(),244,1914,440,1997),L"光の間",{}},
            {BlockKind::Ui,hudBox(blank.rect(),1276,1938,1508,2005),L"ユニオン",{}}
        };
        finishUi(blank,blank.rect(),shopHome,false);
        test(!contains7(rows,L"法少そにマ力") && ep!=rows.end() && cd!=rows.end() && cd->ko==L"17일 남음" &&
             contains7(shopHome,L"時間限定"),
             L"V7.1 Home recovery cleans logo without erasing Shop mixed-page evidence");
    }
}

void TestSuite::video7(){
    if(!fs::exists(root/L"build/qa/v7/bonus/180.png")){
        recordSkip(L"V7 / tools/extract_v7_fixtures.ps1");
        return;
    }
    ReplayFrames replay(L"V7",328);
    for(Str tier:{L"5s",L"v6m"}){
        video7(preparedOcr(replayGpu(),tier),tier,replay);
    }
    logLine(replay.report());
}

void TestSuite::video7(TimedOcr& engine,const Str& tier,ReplayFrames& replay){
    auto folder=root/L"build/qa/v7";
    auto check=[&](bool ok,Str label){test(ok,L"V7 "+label+L" "+tier);};
    check(engine.tier==(tier==L"5s"?L"5S":L"v6M"),L"active OCR tier");
    Str log;
    auto scan=[&](const Frame& f,bool ui,NarrationScan mode=NarrationScan::Auto){
        auto v=f.rect();
        auto rows=engine.scan(f,v,storyLayout(cfg,f,v),ui,false,mode).value();
        for(auto& b:rows)log+=L" | "+b.ja;
        log+=L"\n";
        return rows;
    };
    auto media=[&](const Str& suffix){return folder/(L"media_"+suffix+L".jpg");};
    const Str shots[]={L"1798442462838_abbd0cac",L"1798442532951_3bf34211",L"1798443749701_026dcca8"};
    ReplayFrames photos({media(L"1798429711876_a99d7827"),media(L"1798429905821_0b6bbcaf"),
        media(L"1798441948157_688e1d7a"),media(L"1798442402586_7e2a65f3"),
        media(shots[0]),media(shots[1]),media(shots[2]),folder/L"bonus_4040.jpg",folder/L"bonus_4041.jpg",
        media(L"1798444392823_7934f9f6")});
    {
        auto photo=photos.next();
        const auto& f=*photo;
        auto front=foreground(f,f.rect());
        auto rows=scan(f,true);
        check(front.toast && front.reward!=RewardPanel::None && contains7(rows,L"キオク育成報酬") &&
              contains7(rows,L"マギカストーン×5") && contains7(rows,L"タップで次へ"),L"dark gem toast plus panel");
    }
    {
        auto photo=photos.next();
        const auto& f=*photo;
        auto rows=scan(f,true);
        check(foreground(f,f.rect()).reward==RewardPanel::Stats && contains7(rows,L"魔力解放") &&
              contains7(rows,L"防御力") && contains7(rows,L"攻撃力") && contains7(rows,L"0段階") &&
              contains7(rows,L"4段階") && contains7(rows,L"タップで次へ"),L"completed liberation table and footer");
        OwnedFrame layer(f.w,f.h);
        for(auto& row:rows)row.ko=L"한국어";
        bool safe=draw(layer,f,rows,cfg) && std::ranges::find(rows,L"0段階",&Block::ja)!=rows.end() &&
                  std::ranges::find(rows,L"4段階",&Block::ja)!=rows.end();
        for(auto r:{Rect{980,472,37,34},Rect{1072,571,35,38},Rect{342,651,36,43}}){
            int ink=0;
            for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x){
                auto i=size_t(y)*f.w+x;
                ink+=luminance(f.data[i])>165;
                safe&=layer.data[i]==0;
            }
            safe&=ink>35;
        }
        check(safe,L"liberation arrow, sword and shield stay uncovered");
    }
    {
        auto photo=photos.next();
        const auto& f=*photo;
        auto rows=scan(f,false);
        check(storyKeys(f,f.rect()) && rows.size()==2 && rows.front().kind==BlockKind::Speaker && unknownSpeaker(rows.front().ja) &&
              rows.front().ko==rows.front().ja && rows.back().ja==L"おまえは",L"unpunctuated line and unknown speaker");
        if(tier==L"5s"){
            auto& winrt=preparedOcr(L"winrt");
            auto fallback=winrt.scan(f,f.rect(),cfg,false).value();
            check(fallback.size()==2 && unknownSpeaker(fallback.front().ja) && fallback.back().kind==BlockKind::Dialogue &&
                  fallback.back().ja==L"おまえは",L"WinRT unknown speaker and short line");
        }
    }
    {
        auto photo=photos.next();
        const auto& f=*photo;
        auto rows=scan(f,true);
        auto it=std::ranges::find_if(rows,[](const Block& b){return b.ja.starts_with(L"限界突破Lv");});
        OwnedFrame layer(f.w,f.h);
        bool clean=it!=rows.end() && it->box.right()<1676 && it->lines.size()==1 && it->lines.front()==it->box;
        if(clean){
            it->ko=L"한계 돌파 Lv.";
            clean=draw(layer,f,{*it},cfg);
            for(int y=240;y<300;++y)for(int x=1676;x<1910;++x)clean&=!layer.data[y*f.w+x];
        }
        check(clean,L"five untouched butterfly icons");
    }
    auto complete=[](const Blocks& rows,int cut){
        if(cut==0)return contains7(rows,L"なにこの水") && contains7(rows,L"いつもと全然違う");
        if(cut==1)return contains7(rows,L"奇跡と祈りの結晶、ソウルジェムを！");
        return contains7(rows,L"魔法少女の真実/The Truth of Magical Girls");
    };
    const Str cuts[]={L"glitch",L"movie",L"chapter"};
    const int lengths[]={45,42,60};
    for(int cut=0;cut<3;++cut){
        auto photo=photos.next();
        const auto& ref=*photo;
        check(SceneRouter::anchors(ref,ref.rect())==SceneKind::Story && complete(scan(ref,false),cut),cuts[cut]+L" JPEG");
        ScanState s;
        engine.clearTitle();
        int first=-1,lost=0,scans=0;
        auto start=Clock::time_point{}+10s,now=start;
        std::vector<Path> files;
        for(int i=0;i<lengths[cut];++i)files.push_back(folder/cuts[cut]/(std::to_wstring(i)+L".png"));
        replay.sequence(std::move(files));
        for(int i=0;i<lengths[cut];++i){
            auto owner=replay.next();
            const auto& f=*owner;
            auto v=f.rect();
            require(v.w==3840 && v.h==2160,"V7 requires native frames");
            auto layout=storyLayout(cfg,f,v);
            while((now-start)*30<std::chrono::seconds(i+1)){
                bool retired=s.dialogue.retireLine(f,now);
                s.dialogue.observeStory(storyHashes(f,v,layout),now,!s.initialized || retired);
                s.initialized=true;
                if(auto mode=s.dialogue.storyPass(f,v,layout,layout.cinematic && f.cinema(v),now)){
                    ++scans;
                    auto rows=scan(f,false,*mode);
                    if(s.dialogue.acceptStoryRead(rows,cut==2 && complete(rows,cut),*mode,now)){
                        auto id=StoryDisplay::identity(rows);
                        if(s.dialogue.display.inspect(id)!=StoryDisplay::Action::keep){
                            s.dialogue.display.commit(std::move(id),now);
                            s.dialogue.display.setLayer(rows,layout.subtitles,f.cinema(v));
                            s.dialogue.display.rememberInk(f,v);
                        }
                    }
                }
                if(complete(s.dialogue.display.layer,cut)){if(first<0)first=i;}
                else if(first>=0)++lost;
                now=std::min(now+25ms,s.dialogue.nextStoryWake(now,layout));
            }
        }
        if(!cut)check(scans==1,L"45-frame glitch OCR scans "+std::to_wstring(scans));
        check(first>=0 && first<(cut==2?48:16) && !lost,cuts[cut]+L" native replay first F"+std::to_wstring(first)+
              L" lost "+std::to_wstring(lost));
    }
    {
        auto first=photos.next(),second=photos.next();
        const auto& f=*first,&g=*second;
        auto notice=L"Bonusポイントが解放されました";
        check(contains7(scan(f,true),notice) && !contains7(scan(g,true),L"解放"),L"corridor notice JPEG pair");
        ScanState s;
        bool skip=false,visible=false,retired=false,stale=false;
        std::vector<Path> files;
        for(int i=0;i<=180;++i)files.push_back(folder/L"bonus"/(std::to_wstring(i)+L".png"));
        replay.sequence(std::move(files));
        for(int i=0;i<=180;++i){
            auto owner=replay.next();
            const auto& frame=*owner;
            auto v=frame.rect();
            auto now=Clock::time_point{}+10s+i*1000ms/30;
            auto hash=frame.hash(v,false);
            bool changed=s.selectRoute(SceneRouter::anchors(frame,v),false,false);
            s.observeUi(frame,v,hash,now,false,skip);
            if(i==90){
                auto rows=scan(frame,true);
                visible=s.route==ScanRoute::Full && s.anchors.front.toast && contains7(rows,notice);
                s.anchors.ui.begin(frame,hash,rows);
                s.anchors.showingUi=true;
            }
            if(visible && !retired && s.route==ScanRoute::Map){
                retired=s.discontinuity(frame,hash,changed) && s.anchors.noticeFadeUntil==now+500ms;
                Blocks echo{{BlockKind::Ui,hudBox(v,1360,1010,2480,1100),notice,{}}};
                s.filterFadingNotice(echo,v,now+499ms);
                stale|=!echo.empty();
                s.anchors.showingUi=false;
            }
            if(i>=120)stale|=s.anchors.front.toast || !retired;
            if(i==120)stale|=contains7(scan(frame,true),L"解放");
            s.anchors.screen=hash;s.initialized=true;
        }
        check(visible && retired && !stale,L"4037–4043 corridor retirement and 500 ms suppression");
    }
    {
        auto photo=photos.next();
        const auto& f=*photo;
        auto rows=scan(f,true);
        splitResultLabels(f,f.rect(),rows);
        auto title=std::ranges::find_if(rows,[](const Block& b){return b.ja.contains(L"デジャ");});
        auto name=std::ranges::find(rows,L"愛生まばゆ",&Block::ja);
        int gold=0,white=0;
        if(title!=rows.end() && name!=rows.end()){
            title->ko=L"데자뷔";name->ko=L"마바유";
            OwnedFrame layer(f.w,f.h);
            if(draw(layer,f,{*title,*name},cfg)){
                gold=inkHeight(layer,title->box,0xfff2e0a8);
                white=inkHeight(layer,name->box,0xfff6f7fb);
            }
        }
        check(gold>white && white>=10,L"Result gold and white ink heights "+std::to_wstring(gold)+L"/"+std::to_wstring(white));
    }
    saveFile(scratch/(L"v7-"+tier+L".txt"),log);
    engine.clearTitle();
}
}
