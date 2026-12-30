#include "ui_layout.h"
#include "video8.h"
#include "caption_detail.h"

namespace md {
namespace {
bool exactComposite(RasterView source){
    OwnedFrame initial(source.w+3,source.h+1);
    uint32_t seed=17;
    for(auto& p:initial.data)p=seed=seed*1664525u+1013904223u;
    for(Rect r:{initial.rect(),Rect{-9,-1,38,6},Rect{1,1,source.w-2,source.h-2},
                Rect{source.w-7,source.h-3,99,50},Rect{2,1,3,4},Rect{-8,2,3,6}}){
        auto expected=initial,actual=initial;
        for(int y=0;y<source.h;++y)for(int x=0;x<source.w;++x){
            if(x<r.x || x>=r.right() || y<r.y || y>=r.bottom())continue;
            auto s=source.pixels()[y*source.w+x],a=s>>24;
            if(!a)continue;
            auto& dest=expected.data[y*expected.w+x];
            uint32_t result=0;
            for(int k:{0,8,16,24}){
                auto channel=(s>>k&255)+((dest>>k&255)*(255-a)+127)/255;
                result|=std::min(channel,255u)<<k;
            }
            dest=result;
        }
        compositeOverRect(actual,source,r);
        if(expected.data!=actual.data)return false;
    }
    return true;
}
bool premultiplied(const auto& f){
    return std::ranges::all_of(f.pixels(),[](UINT32 p){
        return std::max({p&255,p>>8&255,p>>16&255})<=(p>>24);
    });
}
bool closePixels(const Frame& a,const Frame& b){
    if(a.w!=b.w || a.h!=b.h)return false;
    for(size_t i=0;i<a.pixels().size();++i)
        for(int c:{0,8,16,24})
            if(abs(int(a.pixels()[i]>>c&255)-int(b.pixels()[i]>>c&255))>2)return false;
    return true;
}
}
void TestSuite::video8(){
    // Release the unit fixtures before the nested frame and OCR replays.
    if(selected(L"video8"))video8Units();
    video8Frames();
}

void TestSuite::video8Units(){
    auto check=[&](bool ok,Str label){test(ok,L"V8 "+label);};
    {
        OwnedFrame src(259,257);
        for(int y=0;y<src.h;++y)for(int x=0;x<src.w;++x){
            // Include noncanonical transparent RGB, saturation and mixed blocks.
            auto alpha=uint32_t(y==256?(x%2?0:255):y);
            src.data[y*src.w+x]=(alpha<<24)|((uint32_t(x)*0x010101)&0xffffff);
        }
        check(exactComposite({src.w,src.h,src.pixels()}),L"Exact SIMD source-over, alpha 0..255 and clipping");
        for(bool fallback:{false,true}){
            ScopedWicReadback path(fallback);
            OwnedFrame f(640,360);
            std::ranges::fill(f.data,0xff404040);
            RefreshLayer layer;
            Rect box{122,98,175,37};
            check(drawCached(layer,f,{{BlockKind::Ui,box,L"表示",L"표시",{box}}},Config{}) &&
                  layer.mappedText()!=fallback && exactComposite(layer.text()),
                  fallback?L"Exact readback raster composition":L"Exact mapped raster composition");
        }
    }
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
        OwnedFrame f(960,540);
        fill8(f,f.rect(),0xff1e1e1e);
        Rect r{300,290,192,48};
        auto dark=f;
        // Exactly 40/576 sampled pixels, balanced across the four quarters.
        for(int i=0;i<40;++i)fill8(f,{r.x+4*(i%4*12+i/4),r.y+4*(i/4),4,4},0xfffafafa);
        UiObserver snap;
        UiChangeSet snapChange;
        snap.begin(f,screen8(f),{{BlockKind::Ui,r,L"美国織莉子",{}}});
        auto dust=f;
        fill8(dust,{r.x+40,r.y+40,8,4},0xffffffff);
        check(!(snapChange=snap.observe(f,screen8(f),UiPhase::displayed)).stale && !(snapChange=snap.observe(dust,screen8(dust),UiPhase::displayed)).stale,
              L"18 stationary thin ink and dust");
        check((snapChange=snap.observe(dark,screen8(dark),UiPhase::displayed)).stale && snapChange.replaced,L"18 dark-to-dark loss of 6.94% ink");
        auto uniform=dark;
        fill8(uniform,r,0xff787878u);
        check((snapChange=snap.observe(uniform,screen8(uniform),UiPhase::displayed)).stale,L"P2-2 thin white text to uniform 120");
        auto glint=dark;
        fill8(glint,{r.x,r.y,12,16},0xfffafafau);
        UiObserver spark;
        spark.begin(glint,screen8(glint),{{BlockKind::Ui,r,L"小さな光",{}}});
        check(!spark.observe(dark,screen8(dark),UiPhase::displayed).stale,L"P2-2 localized sparkle is not distributed ink");
        auto state=std::make_unique<ScanState>();
        auto& s=*state;
        s.route=ScanRoute::Map;
        s.anchors.panel=r;
        s.anchors.dualPanel=true;
        for(auto dt=0ms;dt<600ms;dt+=30ms)s.scheduler.automatic.request(t+dt);
        check(!s.uiDue(t+599ms) && s.uiDue(t+600ms),L"10 moving bubble deadline");
        s.anchors.dualPanel=false;
        check(!s.uiDue(t+600ms) && s.uiDue(t+735ms),L"10 single panel still waits for typing");
        auto reads=[&](Str clock){
            auto rows=narration({{BlockKind::Dialogue,{380,152,200,26},L"9月16日",{}},{BlockKind::Dialogue,{426,198,108,26},clock,{}},
                                 {BlockKind::Dialogue,{380,244,200,26},L"月軌道上",{}}},f.rect());
            return !rows.empty() && rows.front().lines.size()==3;
        };
        check(reads(L"0:00") && reads(L"9：59") && reads(L"23:59") && !reads(L"9:60") &&
              !reads(L"24:00") && !reads(L"9:3"),L"16 clock ranges");
        Blocks ordinary{{BlockKind::Ui,{44,22,170,27},L"ミッション",{}}, {BlockKind::Ui,{61,220,97,27},L"チャレンジ",{}},
                        {BlockKind::Ui,{489,220,84,24},L"推奨",{}},{BlockKind::Ui,{256,192,140,30},L"メインクエスト",{}}};
        arrangeUi(f,f.rect(),ordinary);
        auto same=[&](Str ja,int x){
            auto it=std::ranges::find(ordinary,ja,&Block::ja);
            return it!=ordinary.end() && it->box.x==x;
        };
        check(same(L"推奨",489) && same(L"チャレンジ",61) && same(L"メインクエスト",256) &&
              std::ranges::none_of(ordinary,&Block::noErase),L"8/9/13 no carousel or sword clipping without anchors");
        Blocks unrecognized{{BlockKind::Ui,{8,8,200,30},L"らメインクエスト",{}},{BlockKind::Ui,{310,143,250,40},L"UNKNOWN",{}}};
        arrangeUi(f,f.rect(),unrecognized);
        check(unrecognized.size()==1 && unrecognized.front().ja==L"メインクエスト" &&
              unrecognized.front().clipped && !unrecognized.front().noErase,L"8/22 unknown logo and arrow prefix");
    }
    {
        OwnedFrame uhd(3840,2160);
        fill8(uhd,uhd.rect(),0xff242424u);
        Rect a{800,450,620,96},b{2100,1600,620,96};
        // Use two independent UI regions. Story rows share a dialogue layout.
        Blocks words{{BlockKind::Ui,a,L"台詞",L"첫 대사",{a}},{BlockKind::Ui,b,L"続き",L"다음 대사",{b}}};
        RefreshLayer layer;
        bool ok=drawCached(layer,uhd,words,Config{});
        const auto baseline=layer.refreshedAt();
        fill8(uhd,uhd.rect(),0xffaaaaaau);
        const auto reserve=paintReserve(uhd.w,uhd.h);
        // A synthetic clock keeps the exercise independent of GPU/CPU load.
        // Simulate three unadmitted wakes and setup longer than the entire
        // extended window, then allow exactly one validated group per pass.
        const auto start=Clock::now()-100ms;
        for(int i=1;i<=3;++i)
            ok=ok && !refreshBackground(layer,uhd,baseline+i*100ms,start+reserve);
        check(ok && layer.refreshedAt()==baseline,L"UHD repeated deferrals preserve baseline");
        const auto deadline=liveRefreshDeadline(start,start,uhd.w,uhd.h);
        const auto last=layer.regions().back().samples;
        check(deadline-start==refreshBudget+reserve && deadline<Clock::now(),
              L"UHD setup has exhausted the extended live deadline");
        for(int i=0;i<2;++i){
            auto at=baseline+(4+i)*100ms;
            bool advanced=refreshBackground(layer,uhd,at,deadline,PaintAdmission::Validated);
            auto shown=layer.snapshot();
            check(advanced && shown && layer.refreshedAt()==at &&
                  (i==0 ? layer.nextPatch()==1 && layer.regions().back().samples==last :
                          layer.regions().back().samples!=last),
                  i==0?L"UHD validated first component published after setup overrun":
                       L"UHD deferred component published on next validated pass");
        }
        check(!refreshBackground(layer,uhd,baseline+600ms),L"UHD both baselines committed");
    }
    {
        OwnedFrame base(960,540);
        fill8(base,base.rect(),0xff1f1f1fu);
        OwnedFrame pan=base;
        fill8(pan,pan.rect(),0xff676767u);
        Config opt;
        Rect r{246,438,468,42};
        Blocks words{{BlockKind::Dialogue,r,L"変わらない台詞",L"같은 대사",{r}}};
        auto state=std::make_unique<ScanState>();
        auto& s=*state;
        s.route=ScanRoute::Dialogue;
        s.dialogue.display.commit(StoryDisplay::identity(words),t);
        s.initialized=true;
        s.anchors.screen=screen8(base);
        bool skip=false;
        auto hash=screen8(pan);
        bool motion=s.observeUi(pan,pan.rect(),hash,t,false,skip);
        RefreshLayer layer;
        bool ok=drawCached(layer,base,words,opt);
        auto now=layer.refreshedAt()+100ms;
        s.scheduler.automatic.request(t);
        auto shown=s.refreshFrame(layer,pan,true,now,Clock::now()+25ms);
        check(ok && Frame::changed(s.anchors.screen,hash,false) && !motion && shown &&
              !s.backgroundReady(false),L"P1-1 pan keeps unchanged story refreshed despite pending UI");
        s.dialogue.dirtyStory(t);
        check(!s.backgroundReady(true) && !refreshBackground(layer,base,now+100ms),
              L"P1-2 published buffer remains immutable during presentation");
        shown.reset();
        check(!refreshBackground(layer,base,now+100ms,Clock::now()-1ms),L"P1-2 exhausted capture budget skips work");
        fill8(base,base.rect(),0xff686868u);
        check(!refreshBackground(layer,base,now+200ms),L"P1-2 one-bit bucket crossing stays quiet");
        fill8(base,base.rect(),0xfffafafau);
        check(paintReserve(1920,1080)==refreshBudget && paintReserve(3840,2160)==2*refreshBudget &&
              paintReserve(2160,3840)==2*refreshBudget &&
              !refreshBackground(layer,base,now+250ms,Clock::now()+refreshBudget),
              L"P1-2 defer atomic group without a full paint budget");
        bool refreshed=refreshBackground(layer,base,now+300ms);
        check(refreshed && !layer.regions().front().lines.empty() &&
              layer.regions().front().lines.front().protectedInk,L"P1-8 white text preserves dark backing");
        Rect narrow{438,438,84,42};
        Blocks wide{{BlockKind::Dialogue,narrow,L"台詞",L"같은 대사가 계속 보입니다\n두 번째 줄도 선명합니다",{narrow}}};
        Config translucent;
        translucent.opacity=.1;
        auto composite=[](OwnedFrame background,const Frame& overlay){
            for(size_t i=0;i<background.data.size();++i){
                auto over=overlay.pixels()[i];
                int inv=255-int(over>>24);
                UINT32 color=0xff000000;
                for(int k:{0,8,16})color|=std::min(255u,(over>>k&255)+((background.data[i]>>k&255)*inv+127)/255)<<k;
                background.data[i]=color;
            }
            return background;
        };
        for(bool light:{true,false}){
            OwnedFrame source(960,540),reverse(960,540);
            fill8(source,source.rect(),light?0xff151515:0xfffafafa);
            fill8(reverse,reverse.rect(),light?0xfffafafa:0xff151515);
            RefreshLayer local;
            auto patchFrame=source;
            Rect patchArea{320,432,76,13};
            fill8(patchFrame,patchArea,light?0xfffafafa:0xff151515);
            bool detected=drawCached(local,source,wide,translucent) &&
                          refreshBackground(local,patchFrame,local.refreshedAt()+1s);
            auto& firstLine=local.regions().front().lines.front();
            int affected=0;
            for(auto offset:firstLine.glyphs){
                int x=int(offset)%source.w,y=int(offset)/source.w;
                affected+=x>=patchArea.x && x<patchArea.right() && y>=patchArea.y && y<patchArea.bottom();
            }
            composite(patchFrame,*local.image()).save(scratch/(light?L"v8-local.png":L"v8-local-dark.png"));
            check(detected && affected>=50 && firstLine.protectedInk &&
                  !local.regions().front().lines.back().protectedInk &&
                  refreshBackground(local,source,local.refreshedAt()+1s) && !firstLine.protectedInk,
                  light?L"P1-E localized white reversal under light glyphs":L"P1-E localized black reversal under dark glyphs");
            RefreshLayer cache;
            bool covered=drawCached(cache,source,wide,translucent) &&
                         refreshBackground(cache,reverse,cache.refreshedAt()+1s);
            const auto& patch=cache.regions().front();
            int extended=0;
            auto preview=composite(reverse,*cache.image());
            auto textPixels=cache.text().pixels();
            for(int y=0;y<source.h;++y)for(int x=0;x<source.w;++x){
                size_t i=size_t(y)*source.w+x;
                if(!(textPixels[i]>>24))continue;
                extended+=x<narrow.x || x>=narrow.right();
                covered&=std::ranges::any_of(patch.lines,[&](const auto& line){
                    auto a=line.box;
                    return line.protectedInk && x>=a.x && x<a.right() && y>=a.y && y<a.bottom();
                });
            }
            for(auto& line:patch.lines){
                auto i=size_t(line.box.y)*source.w+line.box.x;
                int gap=luminance(patch.ink.color)-luminance(preview.data[i]);
                covered&=(light?gap:-gap)>=105 && (cache.image()->data[i]>>24)<255;
            }
            check(covered && extended>200 && patch.lines.size()>=2 && premultiplied(*cache.image()),
                  light?L"P1-E wide wrapped light ink on white":L"P1-E wide wrapped dark ink on black");
            preview.save(scratch/(light?L"v8-contrast.png":L"v8-contrast-dark.png"));
        }
        fill8(base,base.rect(),0xff7d7d7d);
        fill8(pan,pan.rect(),0xff858585);
        RefreshLayer subtle;
        check(drawCached(subtle,base,wide,translucent) && refreshBackground(subtle,pan,subtle.refreshedAt()+1s) &&
              std::ranges::none_of(subtle.regions().front().lines,[](const auto& line){return line.protectedInk;}) &&
              (subtle.image()->data[size_t(narrow.y+4)*base.w+narrow.x+4]>>24)<=26,
              L"P2-I low opacity 125 to 133 never snaps to opaque");
        // A stationary Japanese stroke directly under a Korean glyph
        // must be treated identically on first draw and first refresh.
        auto stroke=std::ranges::find_if(subtle.regions().front().lines.front().glyphs,[&](uint32_t i){
            int x=int(i)%base.w,y=int(i)/base.w;
            return x>=narrow.x+4 && x<narrow.right()-4 && y>=narrow.y+2 && y<narrow.bottom()-3;
        });
        bool consistent=stroke!=subtle.regions().front().lines.front().glyphs.end();
        if(consistent){
            Rect line{int(*stroke)%base.w,int(*stroke)/base.w,2,3};
            fill8(base,line,0xfffafafa);
            fill8(pan,line,0xfffafafa);
            RefreshLayer initial,repaint;
            OwnedFrame plain(base.w,base.h);
            consistent=drawCached(initial,base,wide,translucent) && draw(plain,base,wide,translucent) &&
                       plain.data==initial.image()->data && drawCached(repaint,pan,wide,translucent);
            auto start=*initial.image();
            consistent&=initial.regions().front().lines.front().protectedInk &&
                        refreshBackground(initial,pan,initial.refreshedAt()+1s) &&
                        initial.image()->data==repaint.image()->data;
            for(size_t i=0;i<start.data.size();++i)
                consistent&=abs(int(start.data[i]>>24)-int(initial.image()->data[i]>>24))<=3;
        }
        check(consistent,L"P2-I stationary stroke keeps initial and refreshed alpha consistent");
        Rect left{60,100,128,32},right{602,100,128,32};
        Blocks group(10,Block{BlockKind::Ui,left,L"共有",L"공유",{left}});
        group.push_back({BlockKind::Ui,right,L"別",L"별도",{right}});
        RefreshLayer fair;
        bool drawn=drawCached(fair,base,group,opt);
        fair.setBudget(0ms);
        auto last=fair.regions().back().samples;
        bool deferred=refreshBackground(fair,pan,fair.refreshedAt()+1s,Clock::now()+1s) &&
                      fair.nextPatch()==10 && fair.regions().back().samples==last;
        fill8(pan,pan.rect(),0xff656565);
        check(drawn && deferred && refreshBackground(fair,pan,fair.refreshedAt()+1s,Clock::now()+1s) &&
              fair.nextPatch()==0 && fair.regions().back().samples!=last,L"P2-A deferred component first next pass");
        auto dialogue=words.front();
        dialogue.box={210,378,540,32};dialogue.lines={dialogue.box};
        opt.regions[1]={.18,.70,.64,.06};opt.original=true;
        OwnedFrame layer73(960,540);
        check(draw(layer73,pan,{dialogue},opt) && clear8(layer73,{0,0,960,355}) &&
              !clear8(layer73,dialogue.box) && captionStyle(dialogue,pan,pan.rect(),opt)==TextStyle::Dialogue,
              L"P2-7 original dialogue centered at 73 percent stays in custom ROI");
        auto nar=narration({{BlockKind::Dialogue,{340,192,280,32},L"一行目",{}},{BlockKind::Dialogue,{340,270,280,32},L"二行目",{}}},pan.rect());
        nar.front().ko=L"하나\n둘\n셋";
        OwnedFrame mismatch(960,540);
        check(nar.front().narration && draw(mismatch,pan,nar,cfg) && clear8(mismatch,{0,400,960,140}),
              L"P2-7 narration with a different translation line count fits the band");
        for(Str title:{L"コラボガチャ",L"らミッション"}){
            Blocks header{{BlockKind::Ui,{12,12,210,32},title,{}}};
            arrangeUi(pan,pan.rect(),header);
            check(header.size()==1 && header.front().ja==(title.starts_with(L"ら")?L"ミッション":title),
                  L"P2-9 preserve legitimate header prefixes "+title);
        }
        for(Str title:{L"START",L"TART MAGICA"}){
            Blocks logo{{BlockKind::Ui,{66,11,163,32},L"メインクエスト",{}},{BlockKind::Ui,{360,126,240,44},title,{}}};
            filterForeground(pan,pan.rect(),logo);
            check(std::ranges::any_of(logo,&Block::noErase)==title.starts_with(L"TART"),L"P2-8 whole series token "+title);
        }
    }
    {
        OwnedFrame wide(1920,1080);
        fill8(wide,wide.rect(),0xff353535u);
        OwnedFrame narrow=wide;
        Rect plate{742,790,436,60};
        for(int x:{779,1140})for(int d=-7;d<=7;++d){
            wide.data[820*wide.w+x+d]=0xffb4b4b4;
            wide.data[(820+d)*wide.w+x]=0xffb4b4b4;
        }
        RefreshLayer layer;
        Block name{BlockKind::Speaker,plate,L"テスト",L"아주 긴 이름의 마법소녀",{plate}};
        bool ok=drawCached(layer,wide,{name},cfg);
        auto old=layer.regions().front().bounds;
        bool changed=refreshBackground(layer,narrow,layer.refreshedAt()+100ms);
        auto cur=layer.regions().front().bounds;
        check(ok && changed && old.w>cur.w && clear8(*layer.image(),{old.x,old.y,cur.x-old.x,old.h}),
              L"P2-6 narrower speaker erases previous footprint");
        auto fits=[&](Rect r){
            return !clear8(layer.text(),r) && clear8(layer.text(),{0,0,r.x,wide.h}) &&
                   clear8(layer.text(),{r.right(),0,wide.w-r.right(),wide.h}) &&
                   clear8(layer.text(),{0,0,wide.w,r.y}) && clear8(layer.text(),{0,r.bottom(),wide.w,wide.h-r.bottom()});
        };
        check(fits(cur) && refreshBackground(layer,wide,layer.refreshedAt()+1s) && fits(old) &&
              !clear8(layer.text(),{old.x,old.y,cur.x-old.x,old.h}),L"P2-G speaker refits after contraction and expansion");
    }
    for(int mode:{0,1,2}){
        Config opt;
        opt.bgRefresh=mode;
        opt.opacity=.68;
        auto file=scratch/L"refresh.json";
        opt.save(file);
        Config loaded;
        loaded.load(file);
        OwnedFrame f(640,360);
        fill8(f,f.rect(),0xff344658);
        Rect a{170,110,186,38},b{180,132,168,35};
        Blocks captions{{BlockKind::Ui,a,L"推奨",L"추천",{a}},{BlockKind::Ui,b,L"パーティ",L"파티",{b}}};
        RefreshLayer layer;
        OwnedFrame direct(f.w,f.h);
        bool ok=drawCached(layer,f,captions,loaded) && draw(direct,f,captions,loaded);
        check(ok && loaded.bgRefresh==mode && premultiplied(layer.text()) && premultiplied(*layer.image()) &&
              closePixels(*layer.image(),direct),L"12 PBGRA overlapping feather and D2D "+std::to_wstring(mode));
        auto start=layer.refreshedAt();
        auto next=f;
        fill8(next,{138,92,248,91},0xff614223);
        for(int x=200;x<315;x+=12)fill8(next,{x,128,4,26},0xffeeeeee);
        auto interval=mode==2?33ms:66ms;
        bool early=refreshBackground(layer,next,start+interval-1ms);
        bool changed=refreshBackground(layer,next,start+interval);
        RefreshLayer fresh;
        check(!early && changed==(mode!=0) && !refreshBackground(layer,next,start+interval*2) &&
              !refreshBackground(layer,OwnedFrame(320,180),start+1s) &&
              drawCached(fresh,mode?next:f,captions,loaded) && premultiplied(*layer.image()) &&
              layer.image()->data==fresh.image()->data,L"12 partial refresh equals fresh ink mask "+std::to_wstring(mode));
    }
    if(fs::exists(dir/L"v6-C07/46.png") && fs::exists(dir/L"v6-C07/72.png")){
        auto base=replayFixture(dir/L"v6-C07/46.png");
        auto next=*replayFixture(dir/L"v6-C07/72.png");
        Rect name{1692,1458,552,84};
        Blocks grid{{BlockKind::Ui,name,L"エンハンスグロウ",L"인핸스 글로우",{name}},
                    {BlockKind::Ui,{260,33,218,80},L"交換所",{}},{BlockKind::Ui,{170,1833,483,96},L"まとめて交換",{}}};
        UiObserver snap;
        UiChangeSet snapChange;
        snap.begin(*base,screen8(*base),grid);
        bool stable=!(snapChange=snap.observe(next,screen8(next),UiPhase::displayed)).stale;
        fill8(next,{name.x,name.y,name.w/4,name.h},0xff302820);
        check(stable && (snapChange=snap.observe(next,screen8(next),UiPhase::displayed)).stale,
              L"11 exchange art shifts under fixed letters but missing glyphs still retire");
    }
    else recordSkip(L"V8 C07 Exchange timing fixtures");
}
}
