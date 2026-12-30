#include "test_frames.h"
#include "cache.h"
#include "tests.h"
#include "scan_state.h"
#include "ui_ocr.h"

namespace md {
namespace {
void paint(OwnedFrame& f, Rect r, UINT32 color) {
    for(int y=r.y;y<r.bottom();++y) std::fill_n(f.data.begin()+y*f.w+r.x,r.w,color);
}

bool noInkOutside(const Frame& layer, Rect r) {
    bool ink = false;
    for (int y = 0; y < layer.h; ++y) for (int x = 0; x < layer.w; ++x) {
        if (!layer.pixels()[y*layer.w+x]) continue;
        if (x<r.x || x>=r.right() || y<r.y || y>=r.bottom()) return false;
        ink = true;
    }
    return ink;
}
}

void TestSuite::video4() {
    auto t=Clock::time_point{}+10s;
    Frame::Hash zero{}, motion{};
    std::fill_n(motion.begin()+300,1100,uint8_t{180});
    std::fill_n(motion.begin(),28,uint8_t{180});
    AutoScan timer;
    timer.request(t);
    if (Frame::changed(zero,motion,false)) timer.request(t+100ms);
    test(!timer.due(t+114ms) && timer.due(t+115ms) && !Frame::sceneCut(zero,motion,25) &&
         !Frame::changed(zero,motion,false),L"Static chrome with 47% interior motion preserves 115 ms settle");
    std::fill_n(motion.begin(),100,uint8_t{180});
    test(Frame::sceneCut(zero,motion,25) && Frame::changed(zero,motion,false),L"Chrome change restores cuts");

    for(int i=1;i<=6;++i)timer.request(t+100ms*i);
    test(timer.due(t+600ms), L"Continuous header animation cannot starve initial menu scan");
    {
        OwnedFrame banner(1920,1080);
        auto view=banner.rect();
        paint(banner,view,0xff272727);
        for(int x:{86,108})for(int y:{929,949,969})paint(banner,{x-3,y-3,7,7},0xffeeeeee);
        paint(banner,{1080,1030,24,30},0xffffffff);
        ScanState state;
        bool skip=false;
        auto sample=[&](Clock::time_point now) {
            auto hash=banner.hash(view,false);
            bool visual=state.observeUi(banner,view,hash,now,false,skip);
            if(!state.initialized || visual)state.scheduleRefresh(now,false);
            state.anchors.screen=hash;state.initialized=true;
        };
        sample(t);
        paint(banner,{0,120,1060,800},0xffeeeeee);
        sample(t+100ms);
        bool armed=state.uiDue(t+170ms);
        auto title=bannerHeading.pixels(view);
        state.anchors.ui.begin(banner,state.anchors.screen,{{BlockKind::Ui,title,L"マギアガチャ",L"마기아 가챠"}});
        state.anchors.showingUi=true;
        paint(banner,{0,120,1060,800},0xff424242);
        auto stale=[&](UiPhase phase){return (state.anchors.changes=state.anchors.ui.observe(banner,banner.hash(view,false),phase)).stale;};
        bool retained=!stale(UiPhase::autoRequest) && !stale(UiPhase::displayed);
        paint(banner,bannerCards.pixels(view),0xffc0c0c0);
        bool switched=stale(UiPhase::displayed);
        paint(banner,bannerCards.pixels(view),0xff272727);
        paint(banner,{title.x+48,title.y+4,96,54},0xffffffff);
        test(armed && retained && switched && stale(UiPhase::autoRequest),
             L"Gacha motion never starves the first scan; title or carousel switch invalidates it");
    }
    OwnedFrame dark(1280,720);
    paint(dark,dark.rect(),0xff252525);
    {
        ScanState state;
        state.anchors.showingUi=state.initialized=true;
        state.anchors.screen=dark.hash(dark.rect(),false);
        Blocks boxes;
        for(int i=0;i<4;++i)boxes.push_back({BlockKind::Ui,{100+i*220,210,144,36},L"タブ",L"탭"});
        for(auto route:{ScanRoute::Full, ScanRoute::Commands}) {
            state.route=route;
            state.anchors.ui.begin(dark,state.anchors.screen,boxes);
            auto next=dark;
            paint(next,{215,210,9,36},0xffffffff);
            auto changed=[&] {return (state.anchors.changes=state.anchors.ui.observe(next,state.anchors.screen,UiPhase::displayed,route==ScanRoute::Commands)).stale;};
            bool digit=changed() && !state.discontinuity(next,state.anchors.screen,false);
            paint(next,boxes[1].box,0xffffffff);
            test(digit && changed() && state.discontinuity(next,state.anchors.screen,false),
                 L"One digit refreshes atomically, half the labels force clear / "+std::to_wstring(int(route)));
        }
    }
    {
        auto first=dark;
        Rect name{560,533,160,34},line{390,585,350,34};
        for(int x=0;x<120;x+=12)for(auto r:{name,line})paint(first,{x+r.x,r.y,5,r.h},0xffffffff);
        StoryDisplay display;
        display.layer={{BlockKind::Speaker,name,L"名前",L"이름"},{BlockKind::Dialogue,line,L"会話",L"대화"}};
        display.commit(StoryDisplay::identity(display.layer),t);
        display.rememberInk(first,first.rect());
        auto growth=first;
        paint(growth,{575,585,84,34},0xffffffff);
        paint(growth,{390,644,210,36},0xffffffff);
        auto changed=growth;
        paint(changed,line,0xff252525);
        for(int x=6;x<120;x+=12)paint(changed,{line.x+x,line.y,5,34},0xffffffff);
        auto speaker=first;
        paint(speaker,name,0xff252525);
        test(!display.replaced(growth) && display.replaced(changed) && display.replaced(speaker),
             L"Displayed head and speaker detect replacement on first capture, appends keep layer");
        test(display.confirmEmpty(true) && !storyReady(69ms,display.delay(210),false) &&
             storyReady(70ms,display.delay(210),false) && !display.confirmEmpty(true),
             L"Second empty story read at 70 ms");
        auto before=storyHashes(first,first.rect(),cfg);
        paint(first,{480,320,320,45},0xffeeeeee);
        auto after=storyHashes(first,first.rect(),cfg);
        test(different(before,after,false) && !different(before,after,false,false),L"Narration hash isolated from lower dialogue");
    }
    {
        Rect plate{570,534,140,32};
        OwnedFrame layer(dark.w,dark.h);
        Blocks speaker{{BlockKind::Speaker,plate,L"早乙女和子",L"사오토메 카즈코"}};
        test(draw(layer,dark,speaker,cfg) && noInkOutside(layer,plate),L"Long Korean speaker fits between ornaments");
        auto body=narration({{BlockKind::Dialogue,{531,340,218,39},L"〈数日後…>",{}}},dark.rect());
        if(!body.empty())body.front().ko=L"〈며칠 후…〉";
        OwnedFrame center(dark.w,dark.h);
        test(body.size()==1 && body[0].ja==L"〈数日後…〉" && draw(center,dark,body,cfg) &&
             noInkOutside(center,narrationBand.pixels(dark.rect())),L"Center narration uses the center band");
        OwnedFrame white(1920,1080);
        paint(white,white.rect(),0xffffffff);
        paint(white,{0,103,460,90},0xff4d4d4a);
        bool blank=transition(white,white.rect());
        for(int x=100;x<=300;x+=11)paint(white,{x,138,4,24},0xffefefef);
        test(blank && white.whiteout(white.rect()) && !transition(white,white.rect()) &&
             SceneRouter::anchors(white,white.rect())==SceneKind::MenuPopup && foreground(white,white.rect()).toast,
             L"Whiteout reward ink overrides transition while empty bar stays suppressed");
    }
    {
        // Measure actual DirectWrite ink, excluding the dark feather.
        auto measure=[&](double scale){
            auto style=cfg;
            style.scale=scale;
            OwnedFrame layer(dark.w,dark.h);
            if(!draw(layer,dark,{{BlockKind::Dialogue,{520,598,240,36},L"物語",L"마법소녀"}},style))return 0;
            return int(std::ranges::count_if(layer.data,[](auto px){return luminance(px)>135;}));
        };
        int current=measure(1.),previous=measure(1./.87);
        test(current>0 && current<previous,L"Reduced story glyph size and full DirectWrite fit");
    }
    GlossaryMatcher cast(L"# === 주요 등장인물 ===\n鹿目まどか => 카나메 마도카\n美樹さやか => 미키 사야카\n暁美ほむら => 아케미 호무라\nエイミー => 에이미");
    auto speaker=[&](Str s){return cast.normalize(std::move(s),true,true);};
    test(speaker(L"鹿目まど")==L"鹿目まどか" && speaker(L"目まどか")==L"鹿目まどか" &&
         speaker(L"暁美ほむ")==L"暁美ほむら" && speaker(L"暁美ほむ５")==L"暁美ほむら" &&
         speaker(L"鹿目まか")==L"鹿目まどか" && speaker(L"美樹寸や")==L"美樹さやか" &&
         speaker(L"美樹寸や加")==L"美樹さやか" && speaker(L"エイミ")==L"エイミー" &&
         cast.normalize(L"暁美丈ん、暁美文ん", false)==L"暁美さん、暁美さん" && cast.normalize(L"鹿目まど",true)==L"鹿目まど",
         L"Unique cast prefix/suffix only on speaker plates");
    test(speaker(L"美樹寸あか")==L"美樹さやか" && speaker(L"みやか")==L"さやか" &&
         cast.normalize(L"美樹まやか・まやかさん・みやかちゃん・まやかし・ほむち・瓜殺技",false)==
             L"美樹さやか・さやかさん・さやかちゃん・まやかし・ほむら・必殺技" &&
         cast.normalize(L"ャンセル",true)==L"キャンセル",L"Contextual name and UI repair preserves ordinary prose");
    if (hasFixture(glossary)) {
        test(glossaryLabel(speaker(L"鹿目まど"))==L"카나메 마도카" &&
             glossaryLabel(speaker(L"美樹寸あか"))==L"미키 사야카" && glossaryLabel(L"エイミー")==L"에이미",
             L"Corrected speaker labels resolve to installed Korean names");
    }
    auto accept=[&](Str s,float confidence,bool battle=false){
        Block b{BlockKind::Ui,{500,300,34,31},std::move(s),{}};
        return cleanUiLine(b,confidence,dark.rect(),battle);
    };
    test(!accept(L"AだA",.99f) && !accept(L"AたA",.99f) && !accept(L"米片",.91f) && accept(L"米片",.94f) &&
         !accept(L"表光",.86f,true) && accept(L"編成",.90f),L"Icon confidence, stage clutter and command whitelist");
}

void TestSuite::video4Frames(TimedOcr& session) {
    wchar_t location[MAX_PATH]{};
    auto length=GetEnvironmentVariableW(L"MADODRA_VIDEO_V4",location,MAX_PATH);
    if(!length || length>=MAX_PATH){recordSkip(L"MADODRA_VIDEO_V4 missing or too long");return;}
    auto qa=dir/L"v4-overhaul";
    auto file=[&](const Str& id){
        for(auto part:{L"a",L"b",L"c",L"d",L"e",L"f"})
            for(auto& item:fs::directory_iterator(Path(location)/(Str(L"v4_")+part)/L"keyframes"))
                if(item.path().stem().wstring().starts_with(id))return item.path();
        throw std::runtime_error("Missing Video 4 fixture");
    };
    auto scan=[&](const Frame& f,bool ui) {
        auto v=f.rect();
        return session.scan(f,v,cfg.layout(f.cinema(v),f.film(v)),ui).value();
    };
    for(auto [key,word]:std::initializer_list<std::pair<Str,Str>>{{L"0716",L"鹿目まどか"},{L"1228",L"暁美ほむら"},
        {L"1592",L"エイミー"},{L"1719",L"早乙女和子"},{L"1767",L"美樹さやか"},{L"1967",L"鹿目まどか"},
        {L"2185",L"鹿目まどか"},{L"1830",L"〈数日後…〉"},{L"1667",L"翌日"},{L"1286",L"誰かの役"},
        {L"1292",L"とっても"},{L"1296",L"思って"},{L"2239",L"マギカストーン×20"},{L"3638",L"マギカストーン×10"}}) {
        auto f=OwnedFrame::load(file(key));
        auto found=scan(f,key==L"3638" || key==L"2239");
        test(std::ranges::any_of(found,[&](auto& b){return b.ja.contains(word);}), L"V4 OCR "+key+L" / "+word);
        if(key==L"1719" && f.w==3840 && f.h==2160) {
            Cache local(scratch/L"guide-test.json");
            auto guides=storyGuides(f,f.rect(),&local);
            OwnedFrame layer(f.w,f.h);
            bool safe=guides.size()==5 && local.size()==5 && draw(layer,f,guides,cfg);
            for(auto [left,right]:std::initializer_list<std::pair<int,int>>{{1266,1460},{1762,1965},{2267,2626},{2689,2765},{3015,3202},{3503,3667}})
                for(int y=2050;y<2150;++y)for(int x=left;x<right;++x)safe&=!layer.data[size_t(y)*f.w+x];
            test(safe,L"V4 story guides cached, no keyboard, mouse or AUTO pixels altered");
        }
    }
    auto frames=qa/L"frames";
    auto tick=[&](int key,int i){
        auto id=std::to_wstring(key)+L"-"+(i<10?L"0":L"")+std::to_wstring(i)+L".png";
        return frames/id;
    };
    for(int key:{39480,42400}) {
        if(!hasFixture(frames/(std::to_wstring(key)+L"-00.png")))continue;
        ReplayFrames sequence(0,key==39480?61:51,[&](int i){return tick(key,i);});
        auto baseOwner=sequence.next();
        const auto& base=*baseOwner;
        auto view=base.rect();
        UiObserver snap;
        auto rows=scan(base,true);
        snap.begin(base,base.hash(view,false),rows);
        int switches=0, misses=0, falseCuts=0;
        ScanState live;
        live.anchors.ui=snap;
        live.initialized=live.anchors.showingUi=true;
        live.anchors.screen=base.hash(view,false);
        bool skip=false;
        Str report;
        for(int i=1;i<=(key==39480?60:50);++i){
            auto owner=sequence.next();
            const auto& f=*owner;
            auto hash=f.hash(view,false);
            auto hud=SceneRouter::anchors(f,view);
            bool stale=snap.observe(f,hash,UiPhase::autoRequest).stale;
            auto now=Clock::time_point{}+std::chrono::milliseconds(200*i);
            bool visual=live.observeUi(f,view,hash,now,false,skip);
            bool hard=live.discontinuity(f,hash,false);
            if ((hard || visual) && !stale && i>1) ++falseCuts;
            live.anchors.screen=hash;
            if(!gachaMenu(f,view) || hud!=SceneKind::MenuPopup)++misses;
            bool flip=key==39480 && i>=7 && i<=13;
            if(stale){
                if(flip)++switches;
                else ++falseCuts;
                snap.begin(f,hash,rows);
                live.anchors.ui=snap;
            }
            report+=std::to_wstring(i)+L" "+std::to_wstring(int(hud))+L" "+std::to_wstring(stale)+L"\n";
        }
        saveFile(qa/(L"banner-"+std::to_wstring(key)+L".txt"),report);
        test(!rows.empty() && !misses && !falseCuts && (key!=39480 || switches>0), L"V4 banner "+std::to_wstring(key)+
            L" / HUD misses "+std::to_wstring(misses)+L" / false cuts "+std::to_wstring(falseCuts)+L" / switch deltas "+std::to_wstring(switches));
    }
    SceneRouter router;
    router.open(root/L"ocr_gpu");
    auto party=[&](Path a,Path b,Str id) {
        ReplayFrames pair({a,b});
        auto first=pair.next(),second=pair.next();
        const auto& before=*first,&after=*second;
        router.reset();
        auto route=routeFor(router.classify(before,before.rect()));
        auto next=routeFor(router.classify(after,after.rect()));
        test(route==ScanRoute::Full && next==ScanRoute::Full,L"V4 automatic party route / "+id);
        auto boxes=session.scan(before,before.rect(),cfg,route!=ScanRoute::Dialogue,route==ScanRoute::Skills).value();
        UiObserver snap;
        auto view=before.rect();
        if(id.starts_with(L"25")) {
            auto n=id.starts_with(L"2565")?L"파티 1":L"파티 2";
            test(std::ranges::find(boxes,n,&Block::ko)!=boxes.end(),L"V4 isolated party number / "+id);
        }
        snap.begin(before,before.hash(view,false),boxes);
        test(!boxes.empty() && !snap.observe(before,before.hash(view,false),UiPhase::displayed).stale &&
             snap.observe(after,after.hash(view,false),UiPhase::displayed).stale, L"V4 party switch "+id);
    };
    party(file(L"2565"),file(L"2567"),L"2565-2567");
    party(file(L"2567"),file(L"2574"),L"2567-2574");
    if(hasFixture(frames/L"2416-02.png")){
        party(tick(2416,0),tick(2416,2),L"241.6-242.0");
        party(tick(36470,0),tick(36470,12),L"3647-3649.4");
        party(tick(36470,12),tick(36470,25),L"3649.4-3652");
    }
    auto star=qa/L"star.jpg";
    if(hasFixture(star)){
        auto f=OwnedFrame::load(star);
        auto found=scan(f,true);
        test(!found.empty() && std::ranges::none_of(found,[&](auto& b){return inside(b.box,Roi{.41,.46,.18,.15}.pixels(f.rect()));}),
             L"V4 Main Quest ornament zero OCR boxes");
    }
}
}

