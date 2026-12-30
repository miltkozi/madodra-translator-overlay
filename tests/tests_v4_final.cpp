#include "test_frames.h"
#include "cache.h"
#include "tests.h"
#include "scan_state.h"
#include "ui_ocr.h"
#include "cli_tools.h"

namespace md {
namespace {
void fill(OwnedFrame& frame, Rect r, UINT32 color) {
    for (int y=r.y;y<r.bottom();++y)
        std::fill_n(frame.data.begin()+y*frame.w+r.x,r.w,color);
}
bool clearOutside(const Frame& layer, Rect allowed) {
    bool ink=false;
    for (int y=0;y<layer.h;++y) for (int x=0;x<layer.w;++x) {
        if (!layer.pixels()[y*layer.w+x]) continue;
        if (x<allowed.x || x>=allowed.right() || y<allowed.y || y>=allowed.bottom()) return false;
        ink=true;
    }
    return ink;
}
}

void TestSuite::auditV4() {
    auto t=Clock::time_point{}+10s;
    {
        ScanState s;
        Signature sig{};
        s.dialogue.observeStory(sig,t,true);
        for (int i=1;i<=5;++i) {
            sig[7].fill(i%2?240:0);
            s.dialogue.observeStory(sig,t+i*40ms,false);
        }
        test(!s.dialogue.storyPass(t+209ms,210,false) && s.dialogue.storyPass(t+210ms,210,false)==NarrationScan::Skip &&
             !s.dialogue.storyPass(t+34ms,210,true) && s.dialogue.storyPass(t+35ms,210,true)==NarrationScan::Skip,
             L"Center animation cannot starve initial lower OCR or diamond");
        s.dialogue.consumePass(NarrationScan::Skip);
        bool held=!s.dialogue.storyPass(t+500ms,210,false);
        s.dialogue.staleCenter();
        test(held && s.dialogue.storyPass(t+500ms,210,false)==NarrationScan::Confirmed,
             L"Center-only timer requires an empty lower band");
        s.dialogue.display.commit({{BlockKind::Dialogue,L"旧"}},t);
        s.dialogue.display.confirmEmpty(true);
        sig[1].fill(240);
        s.dialogue.observeStory(sig,t+600ms,false);
        test(!s.dialogue.display.emptyOnce && !s.dialogue.storyPass(t+670ms,210,false) && s.dialogue.storyPass(t+810ms,210,false),
             L"Fresh text after one miss restores full debounce");
    }
    {
        ScanState s;
        s.anchors.banner.emplace();
        s.anchors.banner->heading.fill(240);
        for (int i=0;i<=12;++i) s.scheduler.automatic.request(t+i*50ms);
        bool bright=!s.uiDue(t+599ms) && s.uiDue(t+600ms);
        s.anchors.banner->heading.fill(0);
        test(bright && s.uiDue(t+600ms),L"Bright or changing banner cannot bypass 600 ms bound");
        OwnedFrame f(1920,1080);
        auto v=f.rect();
        fill(f,v,0xff262626);
        for(int x:{86,108})for(int y:{929,949,969})fill(f,{x-3,y-3,7,7},0xffeeeeee);
        fill(f,{1080,1030,24,30},0xffffeeee);
        Rect control{1220,645,200,42};
        s.anchors.screen=f.hash(v,false);
        s.anchors.ui.begin(f,s.anchors.screen,{{BlockKind::Ui,control,L"10回引く",{}}});
        auto flare=f;
        fill(flare,bannerCards.pixels(v),0xffe5e5e5);
        auto hash=flare.hash(v,false);
        test((s.anchors.changes=s.anchors.ui.observe(flare,hash,UiPhase::displayed)).stale && !s.discontinuity(flare,hash,false) &&
             !(s.anchors.changes=s.anchors.ui.observe(flare,hash,UiPhase::autoRequest)).stale,L"Carousel flare allows an atomic refresh without a clear");
        fill(f,{1395,648,12,34},0xffffffff);
        test((s.anchors.changes=s.anchors.ui.observe(f,f.hash(v,false),UiPhase::displayed)).stale && !s.anchors.changes.replaced,
             L"Draw counter changes refresh independently of page heading");
        s.reset();
        s.initialized=true;
        s.anchors.screen=f.hash(v,false);
        s.clearAfterScan(true,t);
        s.scheduler.automatic.cancel();
        s.clearAfterScan(true,t+900ms);
        fill(f,{0,135,f.w,810},0xffeeeeee);
        auto next=f.hash(v,false);
        bool skip=false;
        // Use a normal menu without the banner-list button.
        fill(f,{0,900,120,100},0xff262626);
        auto now=t+1000ms;
        bool early=s.observeUi(f,v,next,now,false,skip);
        s.anchors.screen=next;
        bool later=s.observeUi(f,v,next,now+40ms,false,skip);
        if(later)s.scheduleRefresh(now+40ms,false);
        test(!early && later && s.uiDue(now+210ms),L"Interior replacement rearms a dormant non-banner menu");
    }
    {
        OwnedFrame menu(1280,720);
        auto view=menu.rect();
        Rect footer{970,680,160,26};
        fill(menu,view,0xff242424);
        fill(menu,footer,0xffeeeeee);
        ScanState s;
        s.route=ScanRoute::Full;
        s.initialized=s.anchors.showingUi=true;
        s.anchors.screen=menu.hash(view,false);
        s.anchors.ui.begin(menu,s.anchors.screen,{{BlockKind::Ui,footer,L"戻る",L"돌아가기"}});
        bool skip=false;
        auto tick=[&](int ms, UINT32 color){
            fill(menu,{0,90,1280,540},color);
            auto hash=menu.hash(view,false);
            auto now=t+std::chrono::milliseconds(ms);
            bool refresh=s.observeUi(menu,view,hash,now,false,skip);
            if(refresh && s.scheduleRefresh(now,s.discontinuity(menu,hash,false)))s.anchors.showingUi=false;
            s.anchors.screen=hash;
            return refresh;
        };
        test(!tick(0,0xffbbbbbb) && !tick(40,0xff242424) &&
             !tick(80,0xffbbbbbb) && tick(120,0xffbbbbbb) && s.anchors.interiorRefresh && s.anchors.showingUi && !s.anchors.changes.replaced &&
             s.uiDue(t+290ms) && !tick(300,0xffbbbbbb),
             L"Visible unchanged footer survives a single flash and sustained interior replacement rearms in place");
    }
    {
        OwnedFrame scene(1280,720);
        auto view=scene.rect();
        Rect caption{520,340,240,40};
        fill(scene,view,0xffacacac);
        for(int x=caption.x;x<caption.right();x+=12)fill(scene,{x,caption.y,6,caption.h},0xffbcbcbc);
        StoryDisplay display;
        display.layer={{BlockKind::Dialogue,caption,L"〈数日後…〉",L"〈며칠 후…〉"}};
        display.layer.front().narration=true;
        display.rememberInk(scene,view);
        bool held=display.centered && !display.replaced(scene);
        fill(scene,caption,0xffbcbcbc);
        test(held && display.replaced(scene),
             L"Low contrast 188/172 narration stays visible until the actual fade to 188/188");
    }
    {
        GlossaryMatcher lexicon(L"# === 주요 등장인물 ===\n暁美ほむら => 아케미 호무라");
        test(lexicon.normalize(L"ほむちゃんと暁美ほむちゃん、ほむち",false)==L"ほむちゃんと暁美ほむちゃん、ほむら",
             L"Preserve the affectionate chan suffix");
        OwnedFrame f(1920,1080);
        auto v=f.rect();
        fill(f,v,0xff262626);
        auto accepted=[&](const Str& word,int height=36){
            Block b{BlockKind::Ui,{730,520,45,height},word,{}};
            return cleanUiLine(b,.60f,v,true);
        };
        test(accepted(L"設定") && accepted(L"売却") && accepted(L"編成") && !accepted(L"表光"),
             L"Short legitimate commands survive battlefield confidence filtering");
        if(hasFixture(glossary))
            test(knownUiTerm(L"必殺技") && accepted(L"必殺技") && !accepted(L"表光光"),
                 L"Three-character glossary command survives 0.60 confidence while unknown kanji do not");
        Blocks icon{{BlockKind::Ui,{40,15,200,42},L"メインクエスト",{}},{BlockKind::Ui,{914,560,45,35},L"設定",{}}};
        filterForeground(f,v,icon);
        test(icon.size()==2,L"Ornament filter retains real short commands");
        test(!accepted(L"ハツAー") && !accepted(L"AだA") && !accepted(L"火花だ",92) && accepted(L"A-Q"),
             L"C6 reject embedded single Latin glyph and oversized stage text");
        Blocks party{{BlockKind::Ui,{900,440,144,39},L"Party12",{}},{BlockKind::Ui,{900,482,141,39},L"次の行",{}}};
        arrangeUi(f,v,party);
        test(party.size()==2 && party[0].ja==L"パーティ12" && party[0].ko==L"파티 12" &&
             party[1].ja==L"次の行",L"Full party number isolated from adjacent rows");
        bool valid=previewKind(0)==BlockKind::Speaker && previewKind(4)==BlockKind::EpisodeTitle;
        for (double n:{-1.,4.5,1.5,1.e100,std::numeric_limits<double>::infinity(),
                       std::numeric_limits<double>::quiet_NaN()})
            valid &= !attempt([&]{return previewKind(n);});
        test(valid,L"Preview label kind validated before numeric conversion");
        SceneRouter router;
        router.combine(SceneKind::Unknown,Prediction{SceneKind::Story,.96f});
        auto confirmed=router.combine(SceneKind::Unknown,Prediction{SceneKind::Story,.96f});
        test(confirmed==SceneKind::Story && !allowNarration(NarrationScan::Auto,f,v) &&
             allowNarration(NarrationScan::Confirmed,f,v) && !allowNarration(NarrationScan::Skip,f,v),
             L"Confirmed neural Story enables narration without HUD anchors");
    }
    {
        OwnedFrame f(3840,2160),layer(f.w,f.h);
        fill(f,f.rect(),0xff343434);
        Rect detected{1696,1596,592,106};
        auto plate=safeCaption(detected,BlockKind::Speaker,f.rect(),false);
        Blocks words{{BlockKind::Speaker,detected,L"早乙女和子",L"사오토메 카즈코",{detected}}};
        test(plate.x+plate.right()==3840 && plate.x>=1682 && plate.right()<=2158 &&
             draw(layer,f,words,cfg) && clearOutside(layer,plate),
             L"C4 Korean speaker symmetric with zero pixels on either ornament");
    }
}

void TestSuite::finalFrames(TimedOcr& engine) {
    auto qa=dir/L"v4-final", frames=qa/L"fixtures";
    if(!fs::exists(frames/L"3961.3.png"))frames=root/L"build/qa/v4-final/fixtures";
    if(!hasFixture(frames/L"3961.3.png"))return;
    auto load=[&](const Str& key){return OwnedFrame::load(frames/(key+L".png"));};
    {
        auto base=load(L"3950.4"), flare=load(L"3961.3");
        ScanState s;
        s.anchors.screen=base.hash(base.rect(),false);
        auto boxes=engine.scan(base,base.rect(),cfg,true).value();
        s.anchors.ui.begin(base,s.anchors.screen,boxes);
        auto hash=flare.hash(flare.rect(),false);
        bool refresh=(s.anchors.changes=s.anchors.ui.observe(flare,hash,UiPhase::displayed)).stale;
        test(!boxes.empty() && refresh && !s.discontinuity(flare,hash,false),
             L"C1 real 3961.3 purple flare retains Christmas layer");
    }
    {
        auto f=load(L"1830");
        ScanState s;
        Cache local(scratch/L"guide-retry.json");
        auto t=Clock::time_point{}+1s;
        s.dialogue.refreshGuides(f,f.rect(),true,local,t);
        bool full=s.dialogue.guides.size()==5;
        if(full)s.dialogue.guides.pop_back();
        test(full && s.dialogue.refreshGuides(f,f.rect(),true,local,t+120ms) && s.dialogue.guides.size()==5,
             L"C4 missing guide slot reacquired with steady keyboard anchors");
        auto center=engine.scan(f,f.rect(),cfg,false,false,NarrationScan::Confirmed).value();
        test(!center.empty() && engine.scan(f,f.rect(),cfg,false,false,NarrationScan::Skip)->empty(),
             L"C4 center scan respects worker phase");
    }
    for (auto key:{L"3638",L"upload"}) {
        auto f=load(key);
        auto boxes=engine.scan(f,f.rect(),cfg,true).value();
        auto cut=(f.w*43+999)/1000;
        bool safe=!boxes.empty();
        for(auto& b:boxes) {
            safe &= b.box.x>=cut && b.ko==L"마기카 스톤 × 10";
        }
        OwnedFrame layer(f.w,f.h);
        test(safe && draw(layer,f,boxes,cfg) && clearOutside(layer,{cut,0,f.w-cut,f.h}),
             Str(L"C5A no gem pixels covered / ")+key);
    }
    if(hasFixture(frames/L"fade-356.png")) {
        auto f=load(L"1830");
        StoryDisplay visible;
        visible.layer=engine.scan(f,f.rect(),cfg,false,false,NarrationScan::Confirmed).value();
        visible.rememberInk(f,f.rect());
        int cleared=372;
        ReplayFrames fade(342,372,[&](int i){return frames/(L"fade-"+std::to_wstring(i)+L".png");});
        for (int i=342;i<372;++i) {
            if (visible.replaced(*fade.next())) { cleared=i;break; }
        }
        test(visible.centered && cleared>=346 && cleared<=358,
             L"C4 narration retires at F"+std::to_wstring(cleared)+L" during bright fade");
    }
    if(hasFixture(frames/L"1827-189.jpg")) {
        SceneRouter router;
        router.open(root/L"ocr_gpu");
        for(int start:{1590,1827}){
            ScanState s;
            Str log;
            bool force=true;
            std::array<int,3> scans{};
            ReplayFrames sequence(0,190,[&](int i){
                return frames/(std::to_wstring(start)+L"-"+std::to_wstring(1000+i).substr(1)+L".jpg");
            });
            for (int i=0;i<190;++i) {
                auto stamp=Clock::time_point{}+10s+100ms*i;
                auto owner=sequence.next();
                const auto& image=*owner;
                auto v=image.rect();
                auto kind=router.classify(image,v);
                if(kind!=SceneKind::Story){force=true;continue;}
                auto cinema=image.cinema(v);
                auto layout=cfg.layout(cinema,image.film(v));
                s.dialogue.observeStory(storyHashes(image,v,layout),stamp,force);
                force=false;
                bool diamond=image.hasAdvanceDiamond(v,cinema);
                auto step=s.dialogue.storyPass(stamp,210,diamond);
                if(!step)continue;
                s.dialogue.consumePass(*step);
                int frame=i*3;
                log+=std::to_wstring(frame)+(diamond?L" diamond\n":L" debounce\n");
                if(start==1590){
                    scans[0]+=frame>=92 && frame<150;
                    scans[1]+=frame>=245 && frame<342;
                    scans[2]+=frame>=529 && frame<570;
                }else scans[0]+=frame>=423 && frame<503;
            }
            saveFile(scratch/(L"lower-"+std::to_wstring(start)+L".txt"),log);
            test(scans[0] && (start==1827 || (scans[1] && scans[2])),
                 L"C3/C4 replay lower timer scan opportunities / "+std::to_wstring(start)+L" / "+
                 std::to_wstring(scans[0])+L" "+std::to_wstring(scans[1])+L" "+std::to_wstring(scans[2]));
        }
    }
    auto stage=load(L"2735.1");
    auto blocks=engine.scan(stage,stage.rect(),cfg,true).value();
    test(!blocks.empty() && std::ranges::none_of(blocks,[&](auto& b){
        return b.ja.contains(L"ハツAー") || (b.box.h>stage.h*.065 && inside(b.box,Roi{0,.24,1.,.54}.pixels(stage.rect())));
    }),L"C6 real 3D stage no oversized phantom");
    OwnedFrame layer(stage.w,stage.h);
    Blocks ultimate{{BlockKind::Ui,Roi{1766./3840,1305./2160,200./3840,90./2160}.pixels(stage.rect()),L"必殺技",L"필살기"}};
    test(draw(layer,stage,ultimate,cfg) && clearOutside(layer,ultimate.front().box),
         L"C6 ultimate caption stays off the adjacent number key");
    for(auto [key,needle]:std::initializer_list<std::pair<Str,Str>>{{L"1594",L"後ろから"},{L"1599.6",L"あ"},
        {L"1608.4",L"エイミー"},{L"1842.7",L"そう"}}) {
        auto f=load(key);
        auto found=engine.scan(f,f.rect(),cfg,false,false,NarrationScan::Skip).value();
        test(std::ranges::any_of(found,[&](auto& b){return b.kind==BlockKind::Dialogue && b.ja.contains(needle);}),
             L"C3/C4 missed dialogue / "+key);
    }
}
}

