#include "tests.h"

namespace md {
namespace {
bool contains7(const Blocks& rows,std::wstring_view text){
    return std::ranges::any_of(rows,[&](const Block& b){return b.ja.contains(text);});
}
int inkHeight(const Frame& layer,Rect r,UINT32 target){
    int first=r.bottom(),last=r.y;
    for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x){
        auto p=layer.data[size_t(y)*layer.w+x];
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
        Frame f(640,360);
        Blocks rows{{1,{30,200,400,50},L"擬像遷移！～ん！",{}}};
        rows.front().ruby={{30,170,120,26}};
        auto retry=[&](Str value){
            recoverRubyKana(f,f.rect(),rows,[&](const Frame&,Rect r){return Blocks{{1,r,value,{}}};});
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
        Block b{3,{100,100,400,40},text,{},{{100,100,400,40}}};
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
            state.observeStory(sig,t+d,d==0ms);
        }
        test(!state.storyPass(t+cap-1ms,210,mode==1,mode==2) &&
             state.storyPass(t+cap,210,mode==1,mode==2).has_value(),
             L"V7 noisy lower deadline "+std::to_wstring(cap.count()));
    }
    ScanState fade;
    fade.lowerEmpty=true;
    Signature sig{};
    for(int i=1;i<=4;++i){sig[7].fill(uint8_t(12*i));fade.observeStory(sig,t+25ms*i,false);}
    test(fade.centerPending && fade.storyPass(t+310ms,210,false)==NarrationScan::Confirmed,L"V7 cumulative narration fade");
    ScanState verified;
    verified.lowerEmpty=true;
    sig[3].fill(120);
    sig[3].front()=0;
    test(!different(verified.story,sig,true,false),L"V7 empty title ignores background changes");
    sig[3].front()=255;
    test(different(verified.story,sig,true,false),L"V7 new gold title rearms scan");
    verified.acceptVerified(sig,NarrationScan::Skip);
    verified.observeStory(sig,t,false);
    test(verified.centerPending && !verified.storyPending && verified.storyPass(t+210ms,210,false)==NarrationScan::Confirmed,
         L"V7 lower revalidation retains center baseline");
    {
        Frame plate(1920,1080);
        auto band=cfg.regions[0].pixels(plate.rect());
        int cy=band.y+band.h/2;
        for(int x:{900,940,980,1020}){
            for(int y=cy-14;y<cy+6;++y)std::fill_n(plate.data.begin()+y*plate.w+x-4,8,0xffffffffu);
            for(int y=cy+11;y<cy+15;++y)std::fill_n(plate.data.begin()+y*plate.w+x-2,4,0xffffffffu);
        }
        Blocks rows{{1,cfg.regions[1].pixels(plate.rect()),L"おまえは",{}}};
        recoverUnknownSpeaker(plate,plate.rect(),band,rows);
        test(rows.size()==2 && rows.front().ja==L"？？？？",L"V7 recover all four question marks");
    }
    Frame dark(1200,700);
    auto title=readNarration(dark,dark.rect(),[](const Frame&,Rect r){
        auto part=[&](int x,int w,Str text){return Block{1,{r.x+x,r.y+100,w,40},text,{}};};
        return Blocks{part(510,270,L"Magical Girls】"),part(80,240,L"【1-9:魔法少女の真実/"),part(324,180,L"The Truth of")};
    });
    test(title.size()==1 && title[0].ja==L"【1-9:魔法少女の真実/The Truth of Magical Girls】" &&
         title[0].lines.size()==1,L"V7 mixed narration joins before centering");
    Cache cache(scratch/L"v7-translations.json");
    History history;
    PendingWrites writes;
    Blocks pair{{0,{},L"未登録の人物",{}},{1,{},L"こんばんは",{}},{2,{},L"選択肢",{}},{4,{},L"見出し",{}}};
    auto owner=std::this_thread::get_id();
    std::atomic_int active{},peak{};
    std::atomic_bool wrongThread{};
    auto cancelled=[&]{if(std::this_thread::get_id()!=owner)wrongThread=true;return false;};
    auto status=translateStory(pair,[&](const Str& input,const History&,const Cancel& stop,bool ui){
        int n=++active;
        int prior=peak.load();
        while(prior<n && !peak.compare_exchange_weak(prior,n)){}
        auto until=Clock::now()+500ms;
        while(peak<4 && Clock::now()<until && !stop())std::this_thread::sleep_for(2ms);
        --active;
        if(!ui)return Str(L"나그네：안녕하세요");
        return input==L"未登録の人物"?Str(L"나그네"):input;
    },cache,history,4,cancelled,&writes);
    test(status && !wrongThread && peak==4 && writes.size()==4 && writes[1].first==L"story|未登録の人物：こんばんは" &&
         pair[1].ko==L"안녕하세요" && history.size()==1 && history[0].second==L"나그네：안녕하세요",
         L"V7 four requests, caller-only polling and ordered speaker history");
    Blocks shortLine{{0,{},L"？？？",{}},{1,{},L"おまえは",{}}};
    int calls=0;
    auto single=translateStory(shortLine,[&](const Str& input,const History&,const Cancel&,bool){
        require(std::this_thread::get_id()==owner && input==L"？？？：おまえは","Unexpected worker");
        ++calls;
        return Str(L"너는");
    },cache,history,4,cancelled);
    test(single && calls==1 && shortLine.front().ko==L"？？？",L"V7 single miss stays inline and unknown speaker is free");
    Blocks ui{{3,{},L"短い",{}},{3,{},L"一番長い説明文",{}},{3,{},L"短い",{}}};
    std::vector<Str> order;
    auto sorted=translateUi(ui,cache,[&](const Str& input,const Cancel&){order.push_back(input);return input;},
                            cancelled,{},1);
    test(sorted && order.size()==2 && order.front()==ui[1].ja && ui[0].ko==ui[2].ko && ui[0].ko==ui[0].ja,
         L"V7 longest label first with duplicate destinations");
    Frame first(640,360),second(640,360);
    Canvas outer(first);
    outer.panel({40,40,100,80},0xffffffff,0,0);
    {Canvas inner(second);inner.finish();}
    outer.finish();
    Canvas again(second);again.finish();
    test(first.data[50*640+50] && std::ranges::all_of(second.data,[](UINT32 p){return !p;}),
         L"V7 nested and reused canvas never retains old alpha");
}

void TestSuite::video7(Ocr& engine){
    if(!fs::exists(root/L"build/qa/v7/bonus/180.png")){
        output(L"SKIP  V7 / tools/extract_v7_fixtures.ps1");
        return;
    }
    auto backend=engine.requested,model=engine.requestedModel;
    for(Str tier:{L"5s",L"v6m"}){
        engine.prepare(backend,root/L"ocr_gpu",tier);
        video7(engine,tier);
    }
    engine.prepare(backend,root/L"ocr_gpu",model);
}

void TestSuite::video7(Ocr& engine,const Str& tier){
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
    auto shot=[&](Str suffix){return Frame::load(folder/(L"media_"+suffix+L".jpg"));};
    {
        auto f=shot(L"1798429711876_a99d7827");
        auto front=foreground(f,f.rect());
        auto rows=scan(f,true);
        check(front.toast && front.reward!=RewardPanel::None && contains7(rows,L"キオク育成報酬") &&
              contains7(rows,L"マギカストーン×5") && contains7(rows,L"タップで次へ"),L"dark gem toast plus panel");
    }
    {
        auto f=shot(L"1798429905821_0b6bbcaf");
        auto rows=scan(f,true);
        check(foreground(f,f.rect()).reward==RewardPanel::Stats && contains7(rows,L"魔力解放") &&
              contains7(rows,L"防御力") && contains7(rows,L"攻撃力") && contains7(rows,L"0段階") &&
              contains7(rows,L"4段階") && contains7(rows,L"タップで次へ"),L"completed liberation table and footer");
        Frame layer(f.w,f.h);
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
        auto f=shot(L"1798441948157_688e1d7a");
        auto rows=scan(f,false);
        check(storyKeys(f,f.rect()) && rows.size()==2 && rows.front().kind==0 && unknownSpeaker(rows.front().ja) &&
              rows.front().ko==rows.front().ja && rows.back().ja==L"おまえは",L"unpunctuated line and unknown speaker");
        if(tier==L"5s"){
            Ocr winrt;
            auto fallback=winrt.scan(f,f.rect(),cfg,false).value();
            check(fallback.size()==2 && unknownSpeaker(fallback.front().ja) && fallback.back().kind==1 &&
                  fallback.back().ja==L"おまえは",L"WinRT unknown speaker and short line");
        }
    }
    {
        auto f=shot(L"1798442402586_7e2a65f3");
        auto rows=scan(f,true);
        auto it=std::ranges::find_if(rows,[](const Block& b){return b.ja.starts_with(L"限界突破Lv");});
        Frame layer(f.w,f.h);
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
    const Str shots[]={L"1798442462838_abbd0cac",L"1798442532951_3bf34211",L"1798443749701_026dcca8"};
    const Str cuts[]={L"glitch",L"movie",L"chapter"};
    const int lengths[]={45,42,60};
    for(int cut=0;cut<3;++cut){
        auto ref=shot(shots[cut]);
        check(SceneRouter::anchors(ref,ref.rect())==SceneKind::Story && complete(scan(ref,false),cut),cuts[cut]+L" JPEG");
        ScanState s;
        engine.clearTitle();
        int first=-1,lost=0,scans=0;
        auto start=Clock::time_point{}+10s,now=start;
        for(int i=0;i<lengths[cut];++i){
            auto f=Frame::load(folder/cuts[cut]/(std::to_wstring(i)+L".png"));
            auto v=f.rect();
            require(v.w==3840 && v.h==2160,"V7 requires native frames");
            auto layout=storyLayout(cfg,f,v);
            while((now-start)*30<std::chrono::seconds(i+1)){
                bool retired=s.retireLine(f,now);
                s.observeStory(storyHashes(f,v,layout),now,!s.initialized || retired);
                s.initialized=true;
                if(auto mode=s.storyPass(f,v,layout,layout.cinematic && f.cinema(v),now)){
                    ++scans;
                    auto rows=scan(f,false,*mode);
                    if(s.acceptStoryRead(rows,cut==2 && complete(rows,cut),*mode,now)){
                        auto id=StoryDisplay::identity(rows);
                        if(s.display.inspect(id)!=StoryDisplay::Action::keep){
                            s.display.commit(std::move(id),now);
                            s.display.setLayer(rows,layout.subtitles,f.cinema(v));
                            s.display.rememberInk(f,v);
                        }
                    }
                }
                if(complete(s.display.layer,cut)){if(first<0)first=i;}
                else if(first>=0)++lost;
                now=std::min(now+25ms,s.nextStoryWake(now,layout));
            }
        }
        if(!cut)check(scans==1,L"45-frame glitch OCR scans "+std::to_wstring(scans));
        check(first>=0 && first<(cut==2?48:16) && !lost,cuts[cut]+L" native replay first F"+std::to_wstring(first)+
              L" lost "+std::to_wstring(lost));
    }
    {
        auto f=Frame::load(folder/L"bonus_4040.jpg"),g=Frame::load(folder/L"bonus_4041.jpg");
        auto notice=L"Bonusポイントが解放されました";
        check(contains7(scan(f,true),notice) && !contains7(scan(g,true),L"解放"),L"corridor notice JPEG pair");
        ScanState s;
        bool skip=false,visible=false,retired=false,stale=false;
        for(int i=0;i<=180;++i){
            auto frame=Frame::load(folder/L"bonus"/(std::to_wstring(i)+L".png"));
            auto v=frame.rect();
            auto now=Clock::time_point{}+10s+i*1000ms/30;
            auto hash=frame.hash(v,false);
            bool changed=s.selectRoute(SceneRouter::anchors(frame,v),false,false);
            s.observeUi(frame,v,hash,now,false,skip);
            if(i==90){
                auto rows=scan(frame,true);
                visible=s.route==ScanRoute::Full && s.front.toast && contains7(rows,notice);
                s.ui.begin(frame,hash,rows);
                s.showingUi=true;
            }
            if(visible && !retired && s.route==ScanRoute::Map){
                retired=s.discontinuity(frame,hash,changed) && s.noticeFadeUntil==now+500ms;
                Blocks echo{{3,hudBox(v,1360,1010,2480,1100),notice,{}}};
                s.filterFadingNotice(echo,v,now+499ms);
                stale|=!echo.empty();
                s.showingUi=false;
            }
            if(i>=120)stale|=s.front.toast || !retired;
            if(i==120)stale|=contains7(scan(frame,true),L"解放");
            s.screen=hash;s.initialized=true;
        }
        check(visible && retired && !stale,L"4037–4043 corridor retirement and 500 ms suppression");
    }
    {
        auto f=shot(L"1798444392823_7934f9f6");
        auto rows=scan(f,true);
        splitResultLabels(f,f.rect(),rows);
        auto title=std::ranges::find_if(rows,[](const Block& b){return b.ja.contains(L"デジャ");});
        auto name=std::ranges::find(rows,L"愛生まばゆ",&Block::ja);
        int gold=0,white=0;
        if(title!=rows.end() && name!=rows.end()){
            title->ko=L"데자뷔";name->ko=L"마바유";
            Frame layer(f.w,f.h);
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
