#include "translation.h"
#include "ui_layout.h"
#include "video6.h"

namespace md {
Fixture load6(const Path& base,const Str& key){
    if(key.starts_with(L"@")){
        auto path=root/L"qa"/(key.substr(1)+L".png");
        auto f=(key.starts_with(L"@v6-C03a/")?replayFixture(path):fixtureFrame(path));
        require(f->w==3840 && f->h==2160,"Expected native V6 boundary frame");
        return f;
    }
    auto folder=base/(L"v6_"+key.substr(0,1))/L"keyframes";
    for(auto& entry:fs::directory_iterator(folder)){
        auto path=entry.path();
        if(path.extension()!=L".png" || !path.stem().wstring().starts_with(key.substr(1)))continue;
        auto image=fixtureFrame(path);
        require(image->w==3840 && image->h==2160,"Expected native 4K V6 frame");
        return image;
    }
    throw std::runtime_error(utf(L"Missing V6 frame "+key));
}
bool hasLimit(const Blocks& rows){
    return std::ranges::any_of(rows,[](const Block& b){return b.ja==L"限界突破" && b.ko==L"한계 돌파";});
}
void primeMenu(ScanState& state,const Frame& f,const Blocks& rows){
    state.reset();
    auto v=f.rect();
    bool skip=false;
    state.anchors.screen=f.hash(v,false);
    state.observeUi(f,v,state.anchors.screen,Clock::now(),false,skip);
    state.anchors.ui.begin(f,state.anchors.screen,rows);
    state.anchors.ui.published(rows);
    state.initialized=state.anchors.showingUi=true;
    state.scheduler.automatic={};
}
bool menuTick(ScanState& state,const Frame& f){
    auto v=f.rect();
    bool skip=false;
    auto hash=f.hash(v,false);
    bool changed=state.observeUi(f,v,hash,Clock::now(),false,skip);
    bool hard=state.discontinuity(f,hash,false);
    state.anchors.screen=hash;
    if(changed || hard)state.scheduleRefresh(Clock::now(),hard,state.anchors.ui.snapshot().newModal(f));
    return hard;
}
bool contains6(const Blocks& rows,std::wstring_view text){
    return std::ranges::any_of(rows,[&](const Block& row){return row.ja.contains(text);});
}
namespace {
bool eventCounters(const Frame& frame,const Blocks& rows,const Config& cfg){
    Blocks captions;
    for(auto b:rows)if(b.ja==L"ボーナス" || b.ja==L"ボーナス 160%"){
        b.ko=b.ja.ends_with(L'%')?L"보너스 160%":L"보너스";
        captions.push_back(b);
    }
    if(captions.size()!=3 || std::ranges::count(captions,L"ボーナス 160%",&Block::ja)!=1)return false;
    OwnedFrame layer(frame.w,frame.h);
    if(!draw(layer,frame,captions,cfg))return false;
    for(int x:{538,1474,3346})for(int y=1940;y<2020;++y)for(int i=x;i<x+62;++i)
        if(layer.data[size_t(y)*layer.w+i]>>24)return false;
    return true;
}
bool creamFill(const Frame& f,const Block& b,const Config& cfg){
    OwnedFrame layer(f.w,f.h);
    if(!draw(layer,f,{b},cfg))return false;
    int cream=0,total=0;
    for(auto r:b.lines)for(int y=r.y;y<r.bottom();y+=2)for(int x=r.x;x<r.right();x+=2){
        auto p=layer.data[size_t(y)*f.w+x];
        ++total;
        cream+=(p>>24)>220 && luminance(p)>185 && (p>>16&255)>(p&255);
    }
    return total>500 && cream*100>total*60;
}
bool alignedLines(const Frame& f,Block row,const Config& cfg,bool centered){
    row.ko=L"그냥 무리해서 폼 잡는 것뿐이야\n무섭고 힘들어도";
    OwnedFrame layer(f.w,f.h);
    if(!draw(layer,f,{row},cfg))return false;
    int left[]{f.w,f.w},right[]{0,0};
    auto region=cfg.regions[1].pixels(f.rect());
    for(int y=region.y;y<region.bottom();++y)for(int x=region.x;x<region.right();++x){
        auto px=layer.data[size_t(y)*f.w+x];
        if(luminance(px)<230 || (px>>24)<240)continue;
        int line=y>=row.box.y+row.box.h/2;
        left[line]=std::min(left[line],x);
        right[line]=std::max(right[line],x);
    }
    return right[1]>left[1] && abs(left[0]+right[0]-f.w)<40 &&
        (centered?abs(left[1]+right[1]-f.w)<40:abs(left[0]-left[1])<18);
}
void auditMenuTransitions(TestSuite& suite,const auto& load,const auto& scan){
    using enum ScanRoute;
    const auto& dir=suite.dir;
    if(suite.hasFixture(dir/L"3631.8.png")){
        for(auto sequence:{std::vector<Str>{L"@3232.7",L"@3232.8",L"@3232.9",L"@3233"},
                           std::vector<Str>{L"@3631.4",L"@3631.5",L"@3631.6",L"@3631.7",L"@3631.8"}}){
            auto fOwner=load(sequence.front());
            const auto& f=*fOwner;
            auto rows=scan(f,sequence.front(),Dialogue);
            ScanState state;
            state.dialogue.display.layer=rows;
            state.dialogue.display.displayed=StoryDisplay::identity(rows);
            state.dialogue.display.rememberInk(f,f.rect());
            bool present=std::ranges::find(rows,BlockKind::EpisodeTitle,&Block::kind)!=rows.end();
            bool retired=false;
            auto t=Clock::now();
            for(auto& key:sequence){
                auto nextOwner=load(key);
                const auto& next=*nextOwner;
                auto v=next.rect();
                state.dialogue.observeStory(storyHashes(next,v,storyLayout(suite.cfg,next,v)),t,false);
                state.dialogue.display.rememberInk(next,v);
                retired|=state.dialogue.display.retireTitle(next);
                if(key==sequence.front())present&=!retired;
                t+=100ms;
            }
            auto gOwner=load(sequence.back());
            const auto& g=*gOwner;
            auto after=scan(g,sequence.back(),Dialogue);
            suite.test(present && retired && std::ranges::find(after,BlockKind::EpisodeTitle,&Block::kind)==after.end() &&
                 std::ranges::find(state.dialogue.display.layer,BlockKind::Dialogue,&Block::kind)!=state.dialogue.display.layer.end(),
                 L"V6 bright title retires independently "+sequence.front());
        }
        for(Str key:{L"@4368",L"@4368.3"}){
            auto fOwner=load(key);
            const auto& f=*fOwner;
            auto rows=scan(f,key,Full);
            Blocks empty;
            finishUi(f,f.rect(),empty,false);
            suite.test(!hasLimit(rows) && !hasLimit(empty) && !contains6(rows,L"防御力"),
                 L"V6 Rank UP before close icon "+key);
        }
        auto gridOwner=load(L"e128190"),scrollOwner=load(L"@4283.4"),settledOwner=load(L"@4285"),exitOwner=load(L"@4298");
        const auto& grid=*gridOwner,&scroll=*scrollOwner,&settled=*settledOwner,&exit=*exitOwner;
        auto rows=scan(grid,L"e128190",Full);
        for(auto& row:rows){
            row.ko=glossaryLabel(row.ja);
            if(row.ja==L"ヘルプ")row.ko=L"도움말";
            if(row.ja==L"戻る")row.ko=L"돌아가기";
        }
        UiAttempt manual;
        ScanState request;
        auto view=grid.rect();
        request.anchors.screen=grid.hash(view,false);
        manual.candidate.begin(grid,request.anchors.screen,rows);
        auto phase=UiPhase::manualRequest;
        auto stable=manual.candidate.observe(grid,request.anchors.screen,phase).stale;
        auto movedHash=scroll.hash(view,false);
        auto change=manual.candidate.observe(scroll,movedHash,phase);
        bool stale=change.stale;
        bool interrupted=request.discontinuity(scroll,movedHash,false,phase,&manual.candidate,change);
        if(!stale && !interrupted)manual.commit(request);
        suite.test(!stable && stale && !manual.published && !request.anchors.showingUi,
             L"V6 manual exchange translation cannot publish a scrolled grid");
        // One product moves while the header, footer and other controls
        // stay put. Use pixels from the real scroll at that cell only.
        Blocks subset;
        for(auto& row:rows)if(row.ja==L"交換所" || row.ja==L"まとめて交換" || row.ja==L"ヘルプ" ||
                              row.ja==L"戻る" || row.ja==L"プリズムストーン")subset.push_back(row);
        auto item=std::ranges::find(subset,L"プリズムストーン",&Block::ja);
        bool pruned=false;
        if(item!=subset.end()){
            auto moved=grid;
            auto area=item->box;
            for(int y=area.y;y<area.bottom();++y){
                auto offset=size_t(y)*grid.w+area.x;
                std::copy_n(scroll.data.begin()+offset,area.w,moved.data.begin()+offset);
            }
            ScanState partial;
            primeMenu(partial,grid,subset);
            bool hard=menuTick(partial,moved);
            auto stableRows=partial.anchors.ui.retireChanged(partial.anchors.changes);
            pruned=!hard && stableRows && contains6(*stableRows,L"交換所") &&
                   contains6(*stableRows,L"まとめて交換") && stableRows->size()+1==subset.size() &&
                   std::ranges::count(*stableRows,L"プリズムストーン",&Block::ja)==1 &&
                   std::ranges::none_of(*stableRows,[&](const Block& b){return inside(b.box,area);});
        }
        suite.test(pruned,L"V6 one changed product is retired before replacement");
        ScanState state;
        primeMenu(state,grid,rows);
        bool refresh=menuTick(state,scroll);
        auto kept=state.anchors.ui.retireChanged(state.anchors.changes);
        suite.test(state.scheduler.automatic.isPending() && (refresh || (kept && !contains6(*kept,L"オープンヴェイス"))),
             L"V6 exchange scroll retires obsolete items");
        auto fresh=scan(settled,L"@4285",Full);
        primeMenu(state,settled,fresh);
        menuTick(state,exit);
        suite.test(state.scheduler.automatic.isPending() && !state.anchors.holdingMenu,L"V6 exchange exit refreshes grid");
    }
    if(suite.hasFixture(dir/L"shop-1072.4.png")){
        auto gridOwner=load(L"@shop-1071"),modalOwner=load(L"@shop-1072.4"),exitOwner=load(L"@shop-1077");
        const auto& grid=*gridOwner,&modal=*modalOwner,&exit=*exitOwner;
        ScanState state;
        primeMenu(state,grid,scan(grid,L"@shop-1071",Full));
        bool entered=menuTick(state,modal);
        primeMenu(state,modal,scan(modal,L"@shop-1072.4",Full));
        suite.test(entered && foreground(modal,modal.rect()).close && menuTick(state,exit),
             L"V6 exchange confirmation immediately clears old layer on entry and exit");
    }
}
void auditModels(TestSuite& suite,const auto& load,const auto& scanWith){
    using enum ScanRoute;
    const auto& dir=suite.dir;
    ReplayFrames replay(L"V6",904);
    for(Str tier:{L"5s",L"v6m"}){
        auto& engine=suite.preparedOcr(replayGpu(),tier);
        auto scan=[&](const Frame& f,const Str& key,ScanRoute route){return scanWith(engine,f,key,route);};
        suite.soak(engine,tier,replay);
        auto fOwner=load(L"f5663");
        const auto& f=*fOwner;
        auto rows=scan(f,L"f5663-"+tier,Dialogue);
        suite.test(engine.tier==(tier==L"5s"?L"5S":L"v6M") && !rows.empty() && rows.front().kind==BlockKind::Speaker &&
             rows.front().ja==L"凪星そらな",L"V6 real Sorana model comparison "+tier);
        for(Str key:{L"c2379",L"e130350"}){
            auto eventOwner=load(key);
            const auto& event=*eventOwner;
            auto cards=scan(event,key+L"-"+tier,Full);
            suite.test(eventCounters(event,cards,suite.cfg),L"V6 exact counters and untouched icons "+key+L" "+tier);
            suite.test(std::ranges::find(cards,L"イベントの切替",&Block::ja)!=cards.end(),L"V6 complete event footer "+key+L" "+tier);
        }
        auto rank=scan(*load(L"e131160"),L"e131160-"+tier,Full);
        suite.test(contains6(rank,L"クエストRankは") && !contains6(rank,L"クェ"),L"V6 rank description "+tier);
        auto rubyOwner=load(L"d32660");
        const auto& ruby=*rubyOwner;
        auto body=scan(ruby,L"d32660-"+tier,Dialogue);
        suite.test(body.size()==2 && body.back().lines.size()==2 &&
             body.back().ja==L"名づけて…\n擬像遷移！どど～ん！",L"V6 exact dialogue without reading "+tier);
        auditRuby(suite,ruby,body,L"d32660-"+tier);
        if(!fs::exists(dir/L"5396.png")){suite.recordSkip(L"V6 demo boundary frames");continue;}
        auto movie=scan(*load(L"@5396"),L"@5396-"+tier,Dialogue);
        suite.test(movie.size()==1 && movie.front().ja==L"これまで人類が経験したことがないほどの絶望が生まれるだろうね",
             L"V6 complete long movie subtitle "+tier);
        for(auto [start,gap,next,end,number]:std::initializer_list<std::tuple<Str,Str,Str,Str,Str>>{
            {L"a05195",L"@520.6",L"@521.5",L"a05222",L"11"},
            {L"d32300",L"@3230.7",L"@3232",L"@3233",L"2"},
            {L"c2701",L"@2702",L"@2702",L"c2704",L"1"}}){
            auto firstOwner=load(start),middleOwner=load(gap),lastOwner=load(next);
            const auto& first=*firstOwner,&middle=*middleOwner,&last=*lastOwner;
            auto shown=scan(first,start+L"-"+tier,Dialogue);
            auto title=std::ranges::find(shown,BlockKind::EpisodeTitle,&Block::kind);
            auto expected=(number==L"11"?L"이제 아무것도 두렵지 않아 Episode":L"나와 그 아이의 화성 산책 여행 Episode")+number;
            bool valid=title!=shown.end() && title->ja.ends_with(L"Episode"+number) && contains6(shown,L"Episode") &&
                       std::ranges::find(shown,BlockKind::Dialogue,&Block::kind)!=shown.end();
            if(title!=shown.end())title->ko=expected;
            auto now=Clock::now();
            ScanState state;
            auto& display=state.dialogue.display;
            display.commit(StoryDisplay::identity(shown),now);
            display.setLayer(shown,first.film(first.rect()),first.cinema(first.rect()));
            display.rememberInk(first,first.rect());
            bool changed=state.dialogue.retireLine(middle,now+40ms);
            Blocks replacement;
            display.preserveTitle(last,replacement);
            suite.test(valid && changed && display.layer.size()==1 && display.layer.front().ko==expected &&
                 replacement.size()==1 && replacement.front().ko==expected && display.retireTitle(*load(end)) &&
                 display.layer.empty(),L"V6 independent title through handoff and fade "+start+L" "+tier);
        }
        suite.replayStory6(engine,tier,replay);
        if(fs::exists(dir/L"v6-C07/179.png") && fs::exists(dir/L"v6-C04c/119.png")){
            replayMenu(suite,engine,tier,false,replay);
            replayMenu(suite,engine,tier,true,replay);
        }else suite.recordSkip(L"V6 sequential frames / tools/extract_v6_fixtures.ps1");
    }
    suite.logLine(replay.report());
}
}
bool TestSuite::video6(TimedOcr& engine){
    auto base=root.parent_path().parent_path()/L"madodra-scene-cls/scratch";
    if(!fs::exists(base/L"v6_a/keyframes"))base=root.parent_path()/L"madodra-scene-cls/scratch";
    if(!fs::exists(base/L"v6_a/keyframes")){recordSkip(L"V6 native keyframes unavailable");return false;}
    SceneRouter router;
    router.open(root/L"ocr_gpu");
    bool extra=fs::exists(dir/L"125.4.png") && fs::exists(dir/L"1229.5.png") &&
               fs::exists(dir/L"1498.png") && fs::exists(dir/L"1507.png") && fs::exists(dir/L"4392.png");
    if(!extra)recordSkip(L"V6 additional boundary frames / tools/extract_v6_fixtures.ps1");
    auto load=[&](Str key){return load6(base,key);};
    auto scanWith=[&](TimedOcr& active,const Frame& f,const Str& key,ScanRoute expected){
        auto v=f.rect();
        router.reset();
        auto route=routeFor(router.classify(f,v));
        test(route==expected,L"V6 automatic route "+key);
        if(route==ScanRoute::Pause)return Blocks{};
        auto rows=active.scan(f,v,storyLayout(cfg,f,v),route!=ScanRoute::Dialogue,route==ScanRoute::Skills).value();
        Str log=key+L" route="+std::to_wstring(int(route));
        for(auto& b:rows)log+=L" | "+std::to_wstring(int(b.kind))+L" "+b.ja+L" "+std::to_wstring(b.box.x)+L" "+std::to_wstring(b.box.w);
        for(auto& b:rows)for(auto r:b.lines)
            log+=L" ["+std::to_wstring(r.x)+L","+std::to_wstring(r.y)+L","+std::to_wstring(r.w)+L","+std::to_wstring(r.h)+L"]";
        for(auto& b:rows)for(auto r:b.ruby)
            log+=L" ruby["+std::to_wstring(r.x)+L","+std::to_wstring(r.y)+L","+std::to_wstring(r.w)+L","+std::to_wstring(r.h)+L"]";
        saveFile(scratch/(L"v6-"+key+L".txt"),log);
        return rows;
    };
    auto scan=[&](const Frame& f,const Str& key,ScanRoute route){return scanWith(engine,f,key,route);};
    using enum ScanRoute;
    for(auto [key,translation]:std::initializer_list<std::pair<Str,Str>>{
        {L"a00480",L"A-Q와 얘기하면\n불안하지 않아도 돼"},
        {L"a04650",L"빨리 기억의 빛을 얻고 싶어\n갑자기 할 수 있을 것 같아!"},
        {L"b12986",L"응, 알았어"},{L"c2080",L"응, 알았어"},
        {L"e142320",L"마법소녀의 소원은\n자신을 위한 게 아니어도 돼?"}}){
        auto fOwner=load(key);
        const auto& f=*fOwner;
        auto rows=scan(f,key,Map);
        auto panel=f.speechPanel(f.rect());
        auto it=std::ranges::find_if(rows,[&](auto& b){return inside(b.box,panel);});
        if(it!=rows.end())it->ko=translation;
        test(panel.x<1300 && it!=rows.end() && creamFill(f,*it,cfg),L"V6 cream bubble pixels "+key);
    }
    for(Str key:{L"a01570",L"a00180"}){
        auto fOwner=load(key);
        const auto& f=*fOwner;
        auto rows=scan(f,key,Dialogue);
        auto body=std::ranges::find(rows,BlockKind::Dialogue,&Block::kind);
        auto layout=storyLayout(cfg,f,f.rect());
        bool centered=key==L"a00180";
        test(body!=rows.end() && body->lines.size()==2 &&
             captionStyle(*body,f,f.rect(),layout)==(centered?TextStyle::Centered:TextStyle::Dialogue) &&
             alignedLines(f,*body,layout,centered),L"V6 regular Korean dialogue margins "+key);
        if(!centered){
            auto guides=storyGuides(f,f.rect(),nullptr);
            test(!guides.empty() && captionStyle(guides.front(),f,f.rect(),layout)==TextStyle::Ui &&
                 rows.front().kind==BlockKind::Speaker && captionStyle(rows.front(),f,f.rect(),layout)==TextStyle::Speaker,
                 L"V6 regular speaker and semibold key guides");
        }
    }
    for(auto [before,after]:std::initializer_list<std::pair<Str,Str>>{
        {L"a01230",extra?L"@125.4":L"a01570"},{L"a05195",L"a05222"},{L"b13980",L"b14018"}}){
        auto fOwner=load(before),gOwner=load(after);
        const auto& f=*fOwner,&g=*gOwner;
        auto first=scan(f,before,Dialogue),last=scan(g,after,Dialogue);
        auto a=storyHashes(f,f.rect(),cfg),b=storyHashes(g,g.rect(),cfg);
        auto same=a;
        same[3]=b[3];
        StoryDisplay visible;
        visible.layer=first;
        visible.displayed=StoryDisplay::identity(first);
        visible.rememberInk(f,f.rect());
        test(!visible.retireTitle(f) && visible.retireTitle(g) && different(a,same,true,false) && !different(a,same,false,false) &&
             contains6(first,L"もう何も") && std::ranges::find(last,BlockKind::EpisodeTitle,&Block::kind)==last.end(),
             L"V6 title retirement "+before);
    }
    for(Str key:{L"c2379",L"c2395",L"d30340",L"e130350",L"e119172"}){
        auto fOwner=load(key);
        const auto& f=*fOwner;
        auto rows=scan(f,key,Full);
        auto logo=Roi{.02,.35,.21,.15}.pixels(f.rect());
        bool storyEvent=key!=L"c2379" && key!=L"e130350";
        auto exact=[&](const Str& caption){return std::ranges::find(rows,caption,&Block::ja)!=rows.end();};
        test(exact(L"3章スタート") && exact(L"ストーリーイベント") &&
             (!storyEvent || (exact(L"ボーナス一覧") && exact(L"ボーナス"))),L"V6 exact event controls "+key);
        test(contains6(rows,L"イベント") && std::ranges::none_of(rows,[&](const Block& b){
            return inside(b.box,logo) || b.kind==BlockKind::Dialogue;
        }),L"V6 event artwork left clear "+key);
    }
    for(auto [key,clear]:std::initializer_list<std::pair<Str,Str>>{
        {L"d31971",L"d31994"},{L"e119100",L"e119172"}}){
        auto fOwner=load(key),gOwner=load(clear);
        const auto& f=*fOwner,&g=*gOwner;
        auto rows=scan(f,key,Full);
        auto fadingOwner=load(key==L"d31971"?L"d31987":L"e119153");
        const auto& fading=*fadingOwner;
        UiObserver snapshot;
        snapshot.begin(f,f.hash(f.rect(),false),rows);
        bool fadingStale=snapshot.observe(fading,fading.hash(fading.rect(),false),UiPhase::displayed).stale;
        test((fadingStale || foreground(fading,fading.rect()).toast) &&
             foreground(f,f.rect()).toast && contains6(rows,L"解放") && !foreground(g,g.rect()).toast &&
             snapshot.observe(g,g.hash(g.rect(),false),UiPhase::displayed).stale,L"V6 sun unlock retirement "+key);
    }
    for(auto [key,name,half]:std::initializer_list<std::tuple<Str,Str,int>>{
        {L"a01570",L"巴マミ",150},{L"a01230",L"鹿目まどか",230},{L"b13220",L"A-Q",92},
        {L"c2746",L"アキナ・アビオラ・アジューニカ",626},{L"d29460",L"アキナ・アビオラ・アジューニカ",626},
        {L"e119520",L"アキナ・アビオラ・アジューニカ",626},{L"c2729",L"エリュー・アリアドネ・ミクニ",586},
        {L"d37370",L"エリュー・アリアドネ・ミクニ",586},{L"e119640",L"エリュー・アリアドネ・ミクニ",586},
        {L"f5663",L"凪星そらな",230}}){
        auto fOwner=load(key);
        const auto& f=*fOwner;
        auto rows=scan(f,key,Dialogue);
        auto it=std::ranges::find(rows,BlockKind::Speaker,&Block::kind);
        OwnedFrame layer(f.w,f.h);
        bool ok=it!=rows.end() && it->ja==name && abs(it->box.w/2-half)<12;
        if(ok){
            it->ko=name==L"A-Q"?name:glossaryLabel(name);
            ok=!it->ko.empty() && draw(layer,f,{*it},cfg) &&
               coveredGlyphs(f,layer,{1920-half+30,it->box.y,2*half-60,it->box.h});
            for(int y=it->box.y;y<it->box.bottom();++y)
                for(int sign:{-1,1})ok&=!layer.data[size_t(y)*f.w+1920+sign*(half+30)];
        }
        test(ok,L"V6 speaker bounds and coverage "+key);
    }
    test(stripSpeaker(L"에류 아리아드네 미쿠니：뻔뻔함을 확인하는 건",L"エリュー・アリアドネ・ミクニ：",L"面の皮の厚さを確かめるのは")==L"뻔뻔함을 확인하는 건" &&
         stripSpeaker(L"굴성지나: 언제까지 계속할 수 있을지…",L"凪星そらな：",L"いつまで続くかもわからないし…")==L"언제까지 계속할 수 있을지…" &&
         stripSpeaker(L"오후 15:30",L"ナビAI：",L"午後15:30")==L"오후 15:30",
         L"V6 context speaker echoes and literal colons");
    for(auto [key,count]:std::initializer_list<std::pair<Str,size_t>>{
        {L"c2704",1},{L"c2713",4},{L"c2717",5},{L"f5450",4},{L"f5479",5}}){
        auto fOwner=load(key);
        const auto& f=*fOwner;
        auto rows=scan(f,key,Dialogue);
        auto it=std::ranges::find(rows,BlockKind::Dialogue,&Block::kind);
        if(key==L"f5450")test(it!=rows.end() && it->ja==L"わたしは漂う\n新しくできた、遠浅の海のなかで\n水没した廃墟が魚礁となり\n色とりどりの魚たちが飛ぶように泳ぐ",L"V6 exact four-line poem");
        if(key==L"f5450" && it!=rows.end() && it->lines.size()==4){
            // Supply the actual four OCR baselines with the second one
            // missing from the high-contrast pass.
            auto merged=readNarration(f,f.rect(),[&](const Frame& image,Rect){
                Blocks lines;
                auto band=narrationBand.pixels(f.rect());
                std::wistringstream body(it->ja);
                for(size_t i=0;i<it->lines.size();++i){
                    Str text;
                    std::getline(body,text);
                    auto r=it->lines[i];
                    if(&image!=&f){
                        if(i==1)continue;
                        r.x-=band.x;
                        r.y-=band.y;
                    }
                    lines.push_back({BlockKind::Dialogue,r,text,{}});
                }
                return lines;
            });
            test(merged.size()==1 && merged.front().ja==it->ja,L"V6 reconcile incomplete masked OCR");
        }
        if(key==L"c2704" && it!=rows.end()){
            OwnedFrame layer(f.w,f.h);
            it->ko=L"소녀의 이름은 아키나 아비오라 아주니카…";
            bool rendered=draw(layer,f,{*it},cfg);
            int red=0,covered=0;
            for(int y=1030;y<1130;++y)for(int x=1510;x<2700;++x){
                size_t p=size_t(y)*f.w+x;
                if(!coloredInk(f.data[p]))continue;
                ++red;
                covered+=(layer.data[p]>>24)>220;
            }
            test(rendered && red>1000 && covered*100>red*97,L"V6 red glyph erasure on Soul Gem");
        }
        test(storyKeys(f,f.rect()) && !transition(f,f.rect()) && it!=rows.end() && it->lines.size()==count &&
             captionStyle(*it,f,f.rect(),cfg)==TextStyle::Centered &&
             (count!=1 || contains6(rows,L"アキナ・アビオラ・アジューニカ")),L"V6 complete narration "+key);
    }
    {
        auto fOwner=load(L"e128160"),gOwner=load(L"e128190");
        const auto& f=*fOwner,&g=*gOwner;
        auto rows=scan(f,L"e128160",Full);
        ScanState state;
        for(auto& b:rows)b.ko=glossaryLabel(b.ja);
        primeMenu(state,f,rows);
        bool hard=menuTick(state,g);
        auto pruned=state.anchors.ui.retireChanged(state.anchors.changes);
        test(routeFor(router.classify(g,g.rect()))==Full && contains6(rows,L"交換") &&
             foreground(f,f.rect()).reward==RewardPanel::None && foreground(g,g.rect()).reward==RewardPanel::None &&
             contains6(rows,L"プリズムストーン") && !contains6(rows,L"タップして次へ") &&
             !hard && !pruned && state.anchors.showingUi && state.anchors.ui.snapshot().tracksLabels() &&
             state.anchors.holdingMenu && !state.scheduler.automatic.isPending(),
             L"V6 shop grid survives jumping mascot");
    }
    for(auto [key,title]:std::initializer_list<std::pair<Str,Str>>{
        {L"b10480",L"限界突破"},{L"b13370",L"ピュエラ"},{L"d31820",L"プレイヤー"},{L"e131160",L"最大クエスト"}}){
        auto fOwner=load(key);
        const auto& f=*fOwner;
        auto rows=scan(f,key,Full);
        auto front=foreground(f,f.rect());
        bool limit=key==L"b10480";
        if(key==L"e131160"){
            for(int width:{320,400}){
                auto thumb=scaled6(f,width);
                auto smallRows=scan(thumb,key+std::to_wstring(width),Full);
                test(!hasLimit(smallRows) && !contains6(smallRows,L"攻撃力") && !contains6(smallRows,L"防御力"),
                     L"V6 reduced Rank UP does not inject stats "+std::to_wstring(width));
            }
        }
        test(contains6(rows,title) && hasLimit(rows)==limit && (limit || (!contains6(rows,L"限界突破") &&
             std::ranges::find(rows,L"한계 돌파",&Block::ko)==rows.end())) &&
             (key==L"d31820" || front.close!=limit),L"V6 correct reward ribbon "+key);
    }
    for(auto [key,cue]:std::initializer_list<std::pair<Str,Str>>{
        {L"b14950",L""},{L"f5365",L""},{L"f5391",L"太陽系大戦"},{L"f5393",L"もし本当にそれが起きるのなら"}}){
        auto fOwner=load(key);
        const auto& f=*fOwner;
        auto rows=scan(f,key,Dialogue);
        auto guides=storyGuides(f,f.rect(),nullptr);
        if(key==L"f5391"){
            Block noise{BlockKind::Dialogue,hudBox(f.rect(),550,1720,610,1800),L"次",{}};
            noise.confidence=.99f;
            bool rejected=!subtitleCandidate(f,f.rect(),noise);
            noise.box=hudBox(f.rect(),1880,1750,1960,1830);
            noise.confidence=.55f;
            test(rejected && !subtitleCandidate(f,f.rect(),noise),L"V6 short subtitle rejects edge and low-confidence noise");
        }
        Cache cache(scratch/L"v6-movie.json");
        ScanState state;
        if(!cue.empty()){
            auto layout=storyLayout(cfg,f,f.rect());
            auto stamp=Clock::time_point{}+10s;
            auto sig=storyHashes(f,f.rect(),layout);
            state.dialogue.observeStory(sig,stamp,true);
            state.dialogue.observeStory(sig,stamp+33ms,false);
            test(layout.subtitles && state.dialogue.nextStoryWake(stamp+50ms,layout)==stamp+60ms &&
                 !state.dialogue.storyPass(stamp+59ms,layout.debounce,false,layout.subtitles) &&
                 state.dialogue.storyPass(stamp+60ms,layout.debounce,false,layout.subtitles)==NarrationScan::Skip &&
                 !state.dialogue.storyPass(stamp+60ms,layout.debounce,false),
                 L"V6 automatic subtitle timing "+key);
        }
        test(state.dialogue.refreshGuides(f,f.rect(),true,cache,Clock::now()) && state.dialogue.guides.size()==2 &&
             storyLayout(cfg,f,f.rect()).subtitles && f.movie(f.rect()) && guides.size()==2 &&
             guides[0].ko==L"일시 정지/재생" && guides[1].ko==L"건너뛰기" &&
             (cue.empty()?rows.empty():contains6(rows,cue)),L"V6 movie controls and subtitle "+key);
    }
    if(extra){
        auto rankOwner=load(L"@4392");
        const auto& rank=*rankOwner;
        auto banner=scan(rank,L"@4392",Full);
        test(std::ranges::find(banner,L"최대 퀘스트 Rank UP",&Block::ko)!=banner.end(),L"V6 rank glossary mapping");
        for(Str key:{L"@1498",L"@1507"}){
            auto fOwner=load(key);
            const auto& f=*fOwner;
            auto rows=scan(f,key,Dialogue);
            test(f.movie(f.rect()) && rows.empty(),L"V6 dark movie hold "+key);
            if(key==L"@1507"){
                Block noise{BlockKind::Dialogue,hudBox(f.rect(),1875,1750,1965,1845),L"あ",{}};
                noise.confidence=.99f;
                test(!subtitleCandidate(f,f.rect(),noise),L"V6 centered kana rejected on black movie hold");
            }
        }
        auto fOwner=load(L"@1229.5");
        const auto& f=*fOwner;
        test(hasLimit(scan(f,L"@1229.5",Full)),L"V6 second genuine limit break");
    }
    for(auto [before,wipe]:std::initializer_list<std::pair<Str,Str>>{
        {L"@419",L"a04460"},{L"@4816",L"f4819"}}){
        if(!hasFixture(dir/(before.substr(1)+L".png")))continue;
        auto fOwner=load(before),gOwner=load(wipe);
        const auto& f=*fOwner,&g=*gOwner;
        auto rows=scan(f,before,Dialogue);
        auto now=Clock::now();
        ScanState state;
        state.route=Dialogue;
        state.dialogue.display.commit(StoryDisplay::identity(rows),now);
        state.dialogue.display.setLayer(rows,f.film(f.rect()),f.cinema(f.rect()));
        state.dialogue.display.rememberInk(f,f.rect());
        bool hadBody=std::ranges::find(rows,BlockKind::Dialogue,&Block::kind)!=rows.end();
        auto scene=router.classify(g,g.rect());
        state.selectRoute(scene,router.provisional(),false);
        bool paused=state.flash.suppress(state.route==Pause,[&]{state.reset();});
        bool retired=paused || state.dialogue.retireLine(g,now+40ms);
        test(hadBody && retired && state.dialogue.display.layer.empty() && !state.dialogue.display.inStory(),
             L"V6 blank frame retires a displayed line "+wipe);
    }
    auto skipOwner=load(L"f5401");
    const auto& skip=*skipOwner;
    test(!skip.movie(skip.rect()) && routeFor(router.classify(skip,skip.rect()))==Full,L"V6 real movie skip dialog");
    auto aiOwner=load(L"f5473");
    const auto& ai=*aiOwner;
    auto speech=scan(ai,L"f5473",Dialogue);
    test(contains6(speech,L"凪星さん") && contains6(speech,L"凪星そらな"),L"V6 Sorana in dialogue");
    for(Str v:{L"屈星之了な",L"屈星之ちな",L"屈星之5な",L"屈星そちな",L"鳳星そちな",L"風星そちな",L"凪星そちな"}){
        repairSpeaker(v);
        test(v==L"凪星そらな" && glossaryLabel(v)==L"나기보시 소라나",L"V6 Sorana OCR and glossary");
    }
    for(Str edge:{L"あ・",L"＆",L"☆",L"の",L"タ",L"ベト",L"「",L"》",L"<+",L"*"}){
        auto name=edge+L"エリュー・アリアドネ・ミクニ多";
        repairSpeaker(name);
        test(name==L"エリュー・アリアドネ・ミクニ",L"V6 plate ornament "+edge);
    }
    Str text=L"凪星寸ん、凪星丈ん、風星そらの、星空、そらない";
    repairDialogue(text);
    test(text==L"凪星さん、凪星さん、風星そらの、星空、そらない",L"V6 honorific and negative cases");
    Str story=L"ジストーリーイベント",bonus=L"ボーナスー覧";
    repairLabel(story);repairLabel(bonus);
    test(story==L"ストーリーイベント" && bonus==L"ボーナス一覧",L"V6 event controls");
    if(hasFixture(dir/L"v6-C03a/153.png")){
        auto bright=scaled6(*load(L"@v6-C03a/66"),320);
        auto faded=scaled6(*load(L"@v6-C03a/153"),320);
        Block row{BlockKind::EpisodeTitle,hudBox(bright.rect(),81,89,1102,153),L"ボクとあの子の火星ぶらり旅 Episode2",{}};
        TitleInk active,tail;
        active.remember(bright,row);
        tail.remember(faded,row);
        test(active.fresh() && !tail.fresh() && active.lost(faded),L"V6 reduced 320px title accepts ink and rejects ceiling");
    }
    auditText(*this);
    auditSmallViews(*this,base);
    auditProjectionBounds(*this);
    auditPlates(*this,base);
    auditNoticeEdges(*this,base);
    for(auto [key,expected]:std::initializer_list<std::pair<Str,Str>>{
        {L"f5263",L"ごめんね"},{L"d32660",L"擬像遷移"},{L"f5436",L"旧首都"},
        {L"a01890",L""},{L"f5528",L""},{L"f5596",L""},{L"@5538",L"わたしの未来"},{L"@1316",L"milt"}}){
        if(key.front()==L'@' && !hasFixture(dir/(key.substr(1)+L".png")))continue;
        auto fOwner=load(key);
        const auto& f=*fOwner;
        auto rows=scan(f,key,Dialogue);
        bool valid=expected.empty()?rows.empty():contains6(rows,expected);
        if(key==L"f5263")valid&=!f.cinema(f.rect()) && rows.size()==2 && rows.front().kind==BlockKind::Speaker &&
            rows.front().ja==L"鹿目まどか" && rows.back().ja==expected;
        if(key==L"@1316")valid&=!rows.empty() && rows.front().kind==BlockKind::Speaker && rows.front().ja==expected;
        if(key==L"d32660")valid&=!contains6(rows,L"フェイズシフト") && rows.size()==2 && rows.back().lines.size()==2;
        if(key==L"f5436" || key==L"d32660")auditRuby(*this,f,rows,key);
        if(key==L"f5436")valid&=contains6(rows,L"10:32") && rows.size()==1 && rows.front().lines.size()==4;
        test(valid,L"V6 automatic black, ruby and chapter scenes "+key);
    }
    auditMenuTransitions(*this,load,scan);
    {
        auto fOwner=load(L"a08659");
        const auto& f=*fOwner;
        auto rows=scan(f,L"a08659",Map);
        auto it=std::ranges::find_if(rows,[](const auto& row){return row.ja.contains(L"エンハンス");});
        bool dark=false;
        if(it!=rows.end()){
            it->ko=L"인핸스 글로우 × 200";
            OwnedFrame layer(f.w,f.h);
            auto r=it->box;
            int shaded=0;
            if(draw(layer,f,{*it},cfg)){
                for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x){
                    auto pixel=layer.data[size_t(y)*f.w+x];
                    shaded+=(pixel>>24)>160 && luminance(pixel)<145;
                }
                dark=shaded>r.w*r.h/12;
            }
        }
        test(dark,L"V6 dark pickup retains a dark backing");
    }
    auditModels(*this,load,scanWith);
    return true; // auditModels calls soak once per tier, including its own fixture guards
}
}
