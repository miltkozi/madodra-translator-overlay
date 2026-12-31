#include "test_frames.h"
#include "tests.h"
#include "scan_state.h"
#include "ui_ocr.h"
namespace md {
// Check the Japanese pixels in an independently measured native region,
// including the edges that a truncated OCR rectangle would leave untouched.
bool coveredGlyphs(const Frame& source,const Frame& layer,Rect area){
    int ink=0,covered=0;
    for(int y=area.y;y<area.bottom();++y)for(int x=area.x;x<area.right();++x){
        size_t i=size_t(y)*source.w+x;
        if(luminance(source.pixels()[i])<207)continue;
        ++ink;
        covered+=(layer.pixels()[i]>>24)>=220;
    }
    return ink>=60 && 100*covered>=98*ink;
}
namespace {
// Fixed Korean references let the pixel tests exercise the real caption
// lengths without a translation server or the user's cache.
Str referenceKo(const Str& ja){
    static const std::map<Str,Str> text{
        {L"ルクス☆マギカ",L"룩스☆마기카"},{L"A-Q",L"A-Q"},
        {L"戦う使命を課された者たち",L"싸울 사명을 부여받은 자들"},
        {L"もう何も恐くないEpisode9",L"이제 아무것도 두렵지 않아 Episode9"},
        {L"もう何も恐くないEpisod...",L"이제 아무것도 두렵지 않아 에피소드..."},
        {L"記憶の光（物語）",L"기억의 빛(이야기)"},{L"記憶の光（その他）",L"기억의 빛(기타)"},
        {L"獲得報酬",L"획득 보상"},{L"限界突破Lv.0",L"한계 돌파 Lv.0"},
        {L"限界突破Lv.1",L"한계 돌파 Lv.1"},{L"限界突破Lv.2",L"한계 돌파 Lv.2"},
        {L"こうした光景が感じられるよ",L"이런 광경이 느껴져"},
        {L"キミは初めて知るよ\n魔法少女が生きる世界を",L"너는 처음 알게 될 거야\n마법소녀가 살아가는 세상을"},
        {L"この道を曲がった先に何か気配を感じる・・・",L"이 길을 돌아간 곳에 무언가의 기척이 느껴진다・・・"},
        {L"メインクエスト「魔法少女まどか☆マギカ」Main",L"메인 퀘스트 「마법소녀 마도카☆마기카」 Main"},
        {L"「4個目の記憶の窓【お菓子の魔女巴マミの記憶】Boss」をクリアで解放",
         L"「네 번째 기억의 창【과자의 마녀 토모에 마미의 기억】Boss」 클리어 시 해금"},
        {L"暗闇の魔女\nMainクリアで獲得",L"암흑의 마녀\nMain 클리어 시 획득"},
        {L"3章スタート",L"3장 시작"},{L"公式SNS",L"공식 SNS"},{L"サイトはこちら",L"사이트 바로가기"},
        {L"単体攻撃",L"단일 공격"},{L"戦闘スキル",L"전투 스킬"},{L"通常攻撃",L"일반 공격"}
    };
    auto it=text.find(ja);
    return it==text.end()?glossaryLabel(ja):it->second;
}
bool clearMask(const Frame& layer,Rect box){
    for(int y=box.y;y<box.bottom();++y)for(int x=box.x;x<box.right();++x)
        if(layer.pixels()[size_t(y)*layer.w+x])return false;
    return true;
}
bool hasLabel(const Blocks& rows,std::wstring_view word){
    return std::ranges::find(rows,word,&Block::ja)!=rows.end();
}
}
void TestSuite::replay5(TimedOcr& engine){
    // MSVC reserves the independent ScanState locals together, leaving
    // too little of the 1 MiB stack for the nested OCR and rendering calls.
    auto folder=dir/L"v5-replay";
    if(!fs::exists(folder/L"c02_069.png")){
        recordSkip(L"V5 production transitions / run tools/extract_v5_fixtures.ps1");
        return;
    }
    auto path=[&](const Str& id){return folder/(id+L".png");};
    auto load=[&](const Str& id){return fixtureFrame(path(id));};
    auto prefetch=[&](std::initializer_list<Str> ids){
        std::vector<Path> files;
        for(const auto& id:ids)files.push_back(path(id));
        return ReplayFrames(std::move(files));
    };
    SceneRouter router;
    router.open(root/L"ocr_gpu");
    auto scan=[&](const Frame& f){
        auto v=f.rect();
        router.reset();
        auto route=routeFor(router.classify(f,v));
        if(route==ScanRoute::Pause)return Blocks{};
        return engine.scan(f,v,cfg.layout(f.cinema(v),f.film(v)),route!=ScanRoute::Dialogue,
                           route==ScanRoute::Skills).value();
    };
    auto render=[&](const Frame& f,Blocks rows){
        OwnedFrame layer(f.w,f.h);
        for(auto& b:rows)if(b.ko.empty())b.ko=referenceKo(b.ja);
        std::erase_if(rows,[](const Block& b){return b.ko.empty();});
        require(!rows.empty(),"No translated reference labels for replay");
        require(draw(layer,f,rows,cfg,f.rect()),"Failed to fit replay labels");
        return layer;
    };
    auto t=Clock::now();
    auto prime=[&](ScanState& state,const Frame& f,const Blocks& rows){
        auto v=f.rect();
        state.selectRoute(SceneRouter::anchors(f,v),false,false);
        state.anchors.screen=f.hash(v,false);
        bool skip=false;
        state.observeUi(f,v,state.anchors.screen,t,false,skip);
        state.anchors.ui.begin(f,state.anchors.screen,rows);
        state.initialized=state.anchors.showingUi=true;
        state.scheduler.automatic={};state.scheduler.automatic.start(t,AutoScan::Start::PreservePending);
    };
    auto urgent=[&](ScanState& state,const Frame& g){
        auto v=g.rect();
        auto hash=g.hash(v,false);
        bool skip=false;
        auto now=t+40ms;
        bool changed=state.observeUi(g,v,hash,now,false,skip);
        return changed && state.discontinuity(g,hash,false) && state.uiDue(now);
    };
    {
        auto beforeBatch=prefetch({L"c02_008",L"c02_012"});
        auto beforeOwner=beforeBatch.next(),movingOwner=beforeBatch.next();
        const auto& before=*beforeOwner,&moving=*movingOwner;
        auto home=scan(before);
        auto collectionOwner=std::make_unique<ScanState>();
        auto& collection=*collectionOwner;
        prime(collection,before,home);
        auto moved=moving.hash(moving.rect(),false);
        for(auto& b:home)if(b.ko.empty())b.ko=L"번역";
        collection.anchors.ui.published(home);
        bool changed=(collection.anchors.changes=collection.anchors.ui.observe(moving,moved,UiPhase::displayed)).stale;
        bool cut=collection.discontinuity(moving,moved,false);
        auto kept=collection.anchors.ui.retireChanged(collection.anchors.changes);
        test(hasLabel(home,L"受取") && changed && collection.anchors.changes.collectionMoved && !cut && kept &&
             !kept->empty() && !hasLabel(*kept,L"受取") &&
             !collection.scheduleRefresh(t+40ms,cut) && collection.uiDue(t+40ms),
             L"V5 C02 moving F key retires only the old collection box");
        auto fOwner=load(L"c02_069");
        const auto& f=*fOwner;
        auto rows=scan(f);
        auto stateOwner=std::make_unique<ScanState>();
        auto& state=*stateOwner;
        prime(state,f,rows);
        auto nextOwner=load(L"c02_103");
        const auto& next=*nextOwner;
        test(rows.size()==2 && urgent(state,next),L"V5 C02 notice exit refresh bypasses cooldown");
        {
            const std::initializer_list<Str> ids{L"c02_046",L"c02_047",L"c02_102"};
            auto batch=prefetch(ids);
            for(const auto& id:ids){
                auto owner=batch.next();
                const auto& scene=*owner;
                auto labelsFound=scan(scene);
                test(foreground(scene,scene.rect()).toast && labelsFound.size()==2 &&
                     std::ranges::none_of(labelsFound,[](const Block& b){return b.ja.contains(L"あと");}),
                     L"R3 unlock excludes countdown on fade / "+id);
                AreaScaler scaler(scene);
                for(int width:{432,464,480}){
                    auto scaled=scaler.scale(width);
                    test(foreground(scaled,scaled.rect()).toast,
                         L"Wrapped unlock survives scaling / "+id+L" / "+std::to_wstring(width));
                }
            }
        }
        {
            const std::initializer_list<Str> ids{L"c02_035",L"c02_101",L"c02_107",L"c02_119",L"c02_213",L"c02_230"};
            auto batch=prefetch(ids);
            for(const auto& id:ids){
                auto owner=batch.next();
                const auto& g=*owner;
                auto boxes=scan(g);
                bool front=foreground(g,g.rect()).toast;
                auto layer=render(g,boxes);
                bool clean=std::ranges::none_of(boxes,[&](const Block& b){
                    return front?guideRow(b.box,g.rect()):b.ja.contains(L"記憶の窓") || b.ja.contains(L"メインクエスト");
                });
                test(!boxes.empty() && clean && clearMask(layer,{3250,1004,72,72}),
                     L"V5 C02 no mixed layers or F alpha / "+id);
            }
        }
    }
    {
        auto fBatch=prefetch({L"c03_008",L"c03_016"});
        auto fOwner=fBatch.next(),gOwner=fBatch.next();
        const auto& f=*fOwner,&g=*gOwner;
        auto stateOwner=std::make_unique<ScanState>();
        auto& state=*stateOwner;
        auto attack=scan(f);
        prime(state,f,attack);
        auto hash=g.hash(g.rect(),false);
        test(underlinedCommand(f,f.rect())==CommandSelection::Attack &&
             underlinedCommand(g,g.rect())==CommandSelection::Skill &&
             (state.anchors.changes=state.anchors.ui.observe(g,hash,UiPhase::displayed,true)).stale && state.anchors.changes.replaced &&
             state.discontinuity(g,hash,false),L"V5 C03 switch on the first moved action underline");
        for(auto [prior,flip,rest]:std::initializer_list<std::tuple<Str,Str,Str>>{
            {L"c03_008",L"c03_016",L"c03_020"},{L"c03_035",L"c03_071",L"c03_074"},
            {L"c03_085",L"c03_092",L"c03_096"}}){
            auto beforeBatch=prefetch({prior,flip,rest});
            auto beforeOwner=beforeBatch.next(),movingOwner=beforeBatch.next(),afterOwner=beforeBatch.next();
            const auto& before=*beforeOwner,&moving=*movingOwner,&after=*afterOwner;
            auto liveOwner=std::make_unique<ScanState>();
            auto& live=*liveOwner;
            prime(live,before,scan(before));
            auto observe=[&](const Frame& frame,Clock::time_point now){
                auto screen=frame.hash(frame.rect(),false);
                bool skip=false;
                auto changed=live.observeUi(frame,frame.rect(),screen,now,false,skip);
                auto cut=live.discontinuity(frame,screen,false);
                if(changed || cut)live.scheduleRefresh(now,cut);
                live.anchors.screen=screen;
                return live.uiDue(now);
            };
            auto change=t+40ms;
            bool immediate=observe(moving,change);
            auto initial=scan(moving);
            live.anchors.ui.begin(moving,live.anchors.screen,initial);
            live.scheduler.automatic.start(change);
            bool follow=observe(after,change+std::chrono::milliseconds(rest==L"c03_074"?100:133));
            auto rows=follow?scan(after):initial;
            bool skill=rest!=L"c03_074";
            auto layer=render(after,rows);
            bool aligned=true;
            for(auto name:{L"通常攻撃",L"戦闘スキル"}){
                bool isSkill=std::wstring_view(name)==L"戦闘スキル";
                auto label=std::ranges::find(rows,name,&Block::ja);
                int cy=isSkill?(skill?1739:1695):(skill?1880:1933);
                int cx=isSkill?3554:3164;
                int half=isSkill?(skill?149:89):(skill?75:106);
                aligned&=label!=rows.end() && abs(label->box.y+label->box.h/2-cy)<10 &&
                         coveredGlyphs(after,layer,{cx-half,cy-19,2*half,38});
            }
            test(immediate && follow && aligned,L"R3 prompt banner and settled Korean commands / "+rest);
        }
        {
            const std::initializer_list<Str> ids{L"c03_140",L"c03_174"};
            auto batch=prefetch(ids);
            for(const auto& id:ids){
                auto owner=batch.next();
                const auto& frame=*owner;
                auto buttons=scan(frame);
                test(hasLabel(buttons,L"戦闘スキル") && hasLabel(buttons,L"通常攻撃") &&
                     hasLabel(buttons,L"倍速") && hasLabel(buttons,L"一時停止"),L"V5 C03 compact action controls / "+id);
            }
        }
    }
    {
        {
            const std::initializer_list<Str> ids{L"c04_035",L"c04_045",L"c04_062"};
            auto batch=prefetch(ids);
            for(const auto& id:ids){
                auto owner=batch.next();
                const auto& f=*owner;
                auto rows=scan(f);
                test(hasLabel(rows,L"必殺技") && hasLabel(rows,L"キャンセル") && !hasLabel(rows,L"国3"),
                     L"V5 C04 early targeting / "+id);
            }
        }
        {
            const std::initializer_list<Str> ids{L"c04_080",L"c04_088",L"c04_089",L"c04_326",L"c04_328",L"c04_329"};
            auto batch=prefetch(ids);
            for(const auto& id:ids){
                auto owner=batch.next();
                const auto& f=*owner;
                auto rows=scan(f);
                test(SceneRouter::anchors(f,f.rect())==SceneKind::BattleAction && hasLabel(rows,L"一時停止") &&
                     hasLabel(rows,L"スキップ")==(id!=L"c04_080" && id!=L"c04_329") &&
                     hasLabel(rows,L"倍速")==(id==L"c04_329"),L"V5 C04 flash controls / "+id);
            }
        }
        auto fBatch=prefetch({L"c04_130",L"c04_145"});
        auto fOwner=fBatch.next(),goneOwner=fBatch.next();
        const auto& f=*fOwner,&gone=*goneOwner;
        auto rows=scan(f);
        for(auto& b:rows)if(b.ko.empty())b.ko=referenceKo(b.ja);
        SkillWatch watch;
        watch.changed(f,f.rect(),t);
        watch.remember(rows,f.rect());watch.started(t);
        auto guides=scan(gone);
        test(watch.ultimate.displayed && hasLabel(rows,L"ルクス☆マギカ") &&
             !watch.changed(f,f.rect(),t+10ms) && watch.changed(gone,gone.rect(),t+40ms) &&
             watch.titleGone && !watch.retryMissingTitle(guides,gone.rect()),
             L"V5 C04 real title wipe overrides banner cooldown and two-miss hold");
    }
    {
        auto portalBatch=prefetch({L"c05_106",L"c05_110"});
        auto portalOwner=portalBatch.next(),movingOwner=portalBatch.next();
        const auto& portal=*portalOwner,&moving=*movingOwner;
        auto dismissedOwner=std::make_unique<ScanState>();
        auto& dismissed=*dismissedOwner;
        dismissed.route=ScanRoute::Map;
        bool skip=true;
        auto observe=[&](const Frame& image){
            auto hash=image.hash(image.rect(),false);
            dismissed.observeUi(image,image.rect(),hash,t,false,skip);
            dismissed.anchors.screen=hash;
            dismissed.initialized=true;
        };
        observe(portal);
        bool movement=Frame::changed(dismissed.anchors.screen,moving.hash(moving.rect(),false),false);
        observe(moving);
        bool held=skip && !dismissed.anchors.hudChanged;
        observe(*load(L"c05_144"));
        test(movement && held && !skip,L"R3 Esc ignores portal motion until pickup ink disappears");
        auto shiftedOwner=load(L"c07_033");
        const auto& shifted=*shiftedOwner;
        auto reward=scan(shifted);
        test(hasLabel(reward,L"戦う使命を課された者たち") && clearMask(render(shifted,reward),{72,270,91,88}),
             L"V5 C07 rising toast keeps its icon after the corridor keys vanish");
        auto baseOwner=load(L"c05_100");
        const auto& base=*baseOwner;
        auto first=scan(base);
        auto stateOwner=std::make_unique<ScanState>();
        auto& state=*stateOwner;
        prime(state,base,first);
        {
            const std::initializer_list<Str> ids{L"c05_055",L"c05_100",L"c05_106",L"c05_111",L"c05_117"};
            auto batch=prefetch(ids);
            for(const auto& id:ids){
                auto owner=batch.next();
                const auto& f=*owner;
                auto rows=scan(f);
                bool ok=hasLabel(rows,L"A-Qチップ×300") && hasLabel(rows,L"メニュー");
                if(id!=L"c05_055")ok&=hasLabel(rows,L"エンハンスグロウ×100") &&
                    !(state.anchors.changes=state.anchors.ui.observe(f,f.hash(f.rect(),false),UiPhase::displayed)).stale;
                auto layer=render(f,rows);
                for(int i=0;i<(id==L"c05_055"?1:2);++i){
                    int y=300+155*i;
                    ok&=clearMask(layer,{80,y-34,76,73});
                    int ink=0;
                    for(int j=y-28;j<=y+28;++j)for(int x=i?654:508;x<(i?790:643);++x){
                        auto k=size_t(j)*f.w+x;
                        if(luminance(f.pixels()[k])<200)continue;
                        ++ink;
                        ok&=(layer.pixels()[k]>>24)==255;
                    }
                    ok&=ink>100;
                }
                test(ok,L"V5 C05 digit erasure and stable portal / "+id);
            }
        }
        test(urgent(state,*load(L"c05_144")),L"V5 C05 pickup fade clears immediately");
        auto partialOwner=load(L"c06_261");
        const auto& partial=*partialOwner;
        auto rows=scan(partial);
        auto layer=render(partial,rows);
        prime(state,partial,rows);
        auto closedOwner=load(L"c06_265");
        const auto& closed=*closedOwner;
        auto hash=closed.hash(closed.rect(),false);
        auto manualOwner=std::make_unique<ScanState>();
        auto& manual=*manualOwner;
        manual.route=ScanRoute::Full;
        UiObserver candidate;
        candidate.begin(partial,partial.hash(partial.rect(),false),rows);
        auto change=candidate.observe(closed,hash,UiPhase::manualRequest);
        test(change.stale &&
             manual.discontinuity(closed,hash,false,UiPhase::manualRequest,&candidate,change),
             L"R3 manual request rejects departed map text");
        test(hasLabel(rows,L"現在のパーティ") && !hasLabel(rows,L"ゴールへ向かう") &&
             clearMask(layer,{1428,1675,67,62}) && clearMask(layer,{1428,1778,67,62}) &&
             urgent(state,*load(L"c06_265")),L"V5 C06 post-choice bubble closes independently of Q/E");
    }
    for(auto [first,opening,panel,after]:std::initializer_list<std::tuple<Str,Str,Str,Str>>{
        {L"c07_077",L"c07_104",L"c07_155",L"c07_177"},
        {L"c08_073",L"c08_100",L"c08_138",L"c08_168"}}){
        auto stateOwner=std::make_unique<ScanState>();
        auto& state=*stateOwner;
        auto fBatch=prefetch({first,opening,panel,after});
        auto fOwner=fBatch.next(),introOwner=fBatch.next(),fullOwner=fBatch.next(),gOwner=fBatch.next();
        const auto& f=*fOwner,&intro=*introOwner,&full=*fullOwner,&g=*gOwner;
        auto result=scan(f),title=scan(intro),stats=scan(full),back=scan(g);
        prime(state,f,result);
        test(hasLabel(result,L"戦う使命を課された者たち") && urgent(state,intro) && hasLabel(title,L"限界突破"),
             L"V5 instant center plaque / "+opening);
        prime(state,full,stats);
        auto layer=render(full,stats);
        test(hasLabel(stats,L"限界突破") && hasLabel(stats,L"攻撃力") && hasLabel(stats,L"防御力") &&
             hasLabel(stats,L"次へ") && clearMask(layer,{947,1380,61,65}) && clearMask(layer,{947,1512,61,70}),
             L"V5 C07/C08 stat icons and key / "+panel);
        auto restored=render(g,back);
        test(urgent(state,g) && !hasLabel(back,L"限界突破") && hasLabel(back,L"戦う使命を課された者たち") &&
             clearMask(restored,{970,760,90,85}) && clearMask(restored,{970,1060,90,85}) &&
             std::ranges::count(back,L"画面をタップして次へ",&Block::ja)==1,L"V5 clean return to Result / "+after);
    }
    {
        {
            const std::initializer_list<Str> ids{L"c08_000",L"c08_010",L"c08_028"};
            auto batch=prefetch(ids);
            for(const auto& id:ids){
                auto owner=batch.next();
                const auto& f=*owner;
                auto found=scan(f);
                auto layer=render(f,found);
                test(routeFor(SceneRouter::anchors(f,f.rect()))==ScanRoute::Map && (mapHud(f,f.rect()).pickups&1) &&
                     hasLabel(found,L"もう何も恐くないEpisod...") && clearMask(layer,{74,280,88,88}) &&
                     coveredGlyphs(f,layer,{190,292,764,61}),L"R3 opening Episode book toast / "+id);
            }
        }
        {
            const std::initializer_list<Str> ids{L"c08_170",L"c08_180",L"c08_194"};
            auto batch=prefetch(ids);
            for(const auto& id:ids){
                auto owner=batch.next();
                const auto& f=*owner;
                auto found=scan(f);
                auto layer=render(f,found);
                test(hasLabel(found,L"記憶の光（物語）") && clearMask(layer,{916,600,80,88}) &&
                     coveredGlyphs(f,layer,{1020,620,388,45}),L"R3 memory heading without stray bracket / "+id);
            }
        }
        auto exitOwner=load(L"c08_167");
        const auto& exit=*exitOwner;
        auto rows=scan(exit);
        auto alpha=render(exit,rows);
        test(hasLabel(rows,L"もう何も恐くないEpisode9") && hasLabel(rows,L"戦う使命を課された者たち") &&
             clearMask(alpha,{970,760,90,85}) && clearMask(alpha,{970,1060,90,85}),
             L"V5 C08 both icons protected on the first Result transition");
    }
    {
        const std::initializer_list<Str> ids{L"c12_233",L"c12_242",L"c12_400",L"c12_440"};
        auto batch=prefetch(ids);
        for(const auto& id:ids){
            auto owner=batch.next();
            const auto& f=*owner;
            auto rows=scan(f);
            auto layer=render(f,rows);
            test(hasLabel(rows,L"A-Q") && clearMask(layer,{1700,1486,120,72}) && clearMask(layer,{2020,1486,120,72}) &&
                 !std::ranges::any_of(rows,[](const Block& b){return b.ja.contains(L"生する世界");}),
                 L"V5 C12 real A-Q and clear ornaments / "+id);
        }
    }
    auto fOwner=load(L"c11_102");
    const auto& f=*fOwner;
    StoryDisplay display;
    display.layer=scan(f);
    display.rememberInk(f,f.rect());
    test(display.heads[size_t(BlockKind::Speaker)].region.w && display.replaced(*load(L"c11_104")),L"V5 C11 retire on narrow incoming plate");
}
}
