#include "tests.h"
#include "caption_detail.h"
#include "frame_observations.h"
#include "scan_state.h"
#include "presentation.h"

namespace md {
namespace {
static_assert(!std::is_copy_constructible_v<TextRaster> && !std::is_copy_assignable_v<TextRaster>);
static_assert(std::is_nothrow_move_constructible_v<TextRaster> && std::is_nothrow_move_assignable_v<TextRaster>);
static_assert(std::is_same_v<decltype(std::declval<const RefreshLayer&>().text()),RasterView>);
static_assert(std::is_same_v<decltype(std::declval<const TextRaster&>().view()),RasterView>);
static_assert(std::is_trivially_copyable_v<RasterView> && !std::is_constructible_v<Frame,RasterView>);

bool textSnapshotLifetime(bool readback){
    ScopedWicReadback path(readback);
    Frame source(640,360);
    std::ranges::fill(source.data,0xff353535u);
    Rect box{62,95,164,30};
    Blocks rows{{3,box,L"表示",L"표시",{box}}};
    Config opt;
    RefreshLayer layer;
    if(!drawCached(layer,source,rows,opt) || layer.mappedText()==readback)return false;
    Frame saved=layer.copyText();
    if(saved.rect()!=source.rect() || !saved.dib.empty() || saved.data.size()!=source.data.size() ||
       saved.data.data()==layer.text().pixels().data() ||
       !std::ranges::any_of(saved.data,[](auto p){return p!=0;}))return false;
    const auto original=saved.data;
    if(!std::ranges::equal(original,layer.text().pixels()))return false;
    // Reuse the same size with different ink, then retire the replacement.
    rows.front().ko=L"다른 내용";
    if(!drawCached(layer,source,rows,opt) || layer.mappedText()==readback ||
       std::ranges::equal(original,layer.text().pixels()) || saved.data!=original)return false;
    Frame replacement=layer.copyText();
    const auto expected=replacement.data;
    if(!replacement.dib.empty() || !std::ranges::equal(expected,layer.text().pixels()))return false;
    layer.clear();
    releaseRenderScratch();
    return layer.text().pixels().empty() && layer.copyText().pixels().empty() &&
           std::ranges::equal(original,saved.pixels()) && std::ranges::equal(expected,replacement.pixels());
}

bool sameRaster(const RefreshLayer& a,const RefreshLayer& b){
    return a.mappedText() && !b.mappedText() &&
           a.text().pixels().size()==a.image()->data.size() &&
           std::ranges::equal(a.text().pixels(),b.text().pixels()) && a.image()->data==b.image()->data;
}

bool compareWicPaths(const Frame& initial,const Frame& changed,const Blocks& rows,const Config& opt,bool speaker){
    RefreshLayer mapped,copy;
    {
        ScopedWicReadback ordinary;
        if(!drawCached(copy,initial,rows,opt))return false;
    }
    if(!drawCached(mapped,initial,rows,opt) || !sameRaster(mapped,copy))return false;
    auto initialBox=mapped.regions().front().bounds;
    auto pixels=mapped.text().pixels().data();
    auto original=copy.image()->data;
    trimIdleCanvases(Clock::now()+6s);
    auto replay=[&](const Frame& source){
        if(!refreshBackground(mapped,source,mapped.refreshedAt()+1s) ||
           !refreshBackground(copy,source,copy.refreshedAt()+1s))return false;
        return mapped.text().pixels().data()==pixels && sameRaster(mapped,copy);
    };
    if(!replay(changed) || mapped.image()->data==original)return false;
    const auto& patch=mapped.regions().front();
    if(speaker){
        if(patch.bounds.w>=initialBox.w)return false;
    }else if(!std::ranges::any_of(patch.lines,&RefreshLayer::InkLine::protectedInk))return false;
    releaseRenderScratch();
    return replay(initial) && mapped.regions().front().bounds==initialBox;
}

bool nestedWic(){
    TextRaster first,second;
    Canvas outer(first,401,201);
    outer.panel({15,15,110,48},0x88338213,0,3);
    {
        Canvas nested(second,401,201);
        nested.panel({280,135,54,48},0xffb0a058,0,2);
        nested.panel({385,185,16,16},0xffffffff,0,0);
        nested.finish();
    }
    outer.finish();
    if(!first.mapped() || !second.mapped())return false;
    auto initial=first.view().pixels();
    std::vector<uint32_t> expected(initial.begin(),initial.end());
    first.endInitialRead();
    if(!std::ranges::equal(expected,first.view().pixels()))return false;
    auto a=first.view().pixels(),b=second.view().pixels();
    if(a.data()==b.data() || !a[30*401+30] || b[30*401+30] || a[150*401+300] ||
       !b[150*401+300] || !b.back())return false;
    TextRaster moved=std::move(first);
    second=std::move(moved);
    if(second.view().pixels().data()!=a.data() || !a[30*401+30])return false;
    // The released inner section can be leased again. A full clear must
    // discard all its old ink, including the last scanline and odd stride.
    TextRaster fresh;
    {Canvas cleared(fresh,401,201);cleared.finish();}
    return fresh.mapped() && std::ranges::all_of(fresh.view().pixels(),[](auto p){return p==0;}) &&
           a[30*401+30];
}

bool failedWicTarget(){
    TextRaster good;
    {Canvas initial(good,301,113);initial.panel({0,0,100,40},0xffffffff,0,2);initial.finish();}
    auto original=good.view().pixels();
    if(!good.mapped() || !original[10*301+10])return false;
    {Canvas abandoned(good,301,113);}
    for(bool force:{false,true}){
        ScopedWicReadback path(force);
        try{
            Canvas failed(good,301,113);
            failed.unclip(); // unmatched pop puts the D2D target in an error state
            failed.finish();
            return false;
        }catch(const winrt::hresult_error& e){
            if(e.code()!=D2DERR_POP_CALL_DID_NOT_MATCH_PUSH && e.code()!=D2DERR_PUSH_POP_UNBALANCED)return false;
        }
        if(good.view().pixels().data()!=original.data() || !original[10*301+10])return false;
        TextRaster next;
        Canvas recovered(next,301,113);
        recovered.finish();
        if(next.mapped()==force || !std::ranges::all_of(next.view().pixels(),[](auto p){return p==0;}))return false;
    }
    return true;
}

bool badgeDamage(){
    Frame src(1920,1080),staged(src.w,src.h);
    Rect box{1300,465,360,30},line{1370,465,220,30};
    Blocks badge{{3,box,L"PU率60%",L"픽업 60%",{line},true}};
    auto paint=[&](uint32_t rose){
        for(int y=box.y;y<box.bottom();++y){
            auto row=src.data.data()+size_t(y)*src.w;
            std::fill_n(row+box.x,box.w,rose);
            if(y>=469 && y<491)std::fill_n(row+1310,10,0xffffffffu);
        }
    };
    paint(0xffa04769u);
    Config cfg;
    RefreshLayer layer;
    PresentationHistory history;
    if(!drawCached(layer,src,badge,cfg))return false;
    history.stage(staged.data,*layer.image(),nullptr,src.rect(),1,layer.publication(1));
    history.accepted(nullptr,src.rect(),1,1);
    const size_t stroke=480*src.w+1315;
    auto before=staged.data[stroke];
    paint(0xffdc698du);
    if(!refreshBackground(layer,src,layer.refreshedAt()+1s))return false;
    auto damage=layer.publication(2);
    auto bytes=history.stage(staged.data,*layer.image(),nullptr,src.rect(),1,damage);
    return before && before!=staged.data[stroke] && damage.count==1 &&
           united(damage.areas[0],box)==damage.areas[0] && bytes<src.pixels().size_bytes() &&
           staged.data==layer.image()->data;
}

bool borrowedObservations(){
    Frame black(640,360),white(640,360);
    std::ranges::fill(white.data,0xffffffffu);
    auto view=black.rect();
    FrameAnalysis analysis;
    auto old=analysis.borrow(black);
    auto current=analysis.borrow(white);
    if(!old.cinema(view) || current.cinema(view) || !old.cinema(view))return false;
    // Reject both a different buffer with a matching stamp and an old
    // stamp at the same address. Neither may consume the active slot.
    auto rebound=current;
    rebound.dib=black.pixels();
    if(!rebound.cinema(view) || current.cinema(view))return false;
    auto latest=analysis.borrow(black);
    int reads=0;
    auto sample=[&](const Frame& f){
        return FrameAnalysis::get(f,view,&FrameAnalysis::command,[&]{
            ++reads;return CommandSelection::None;
        });
    };
    sample(latest);sample(old);sample(old);sample(latest);
    std::optional<MapHud> map;
    std::optional<BannerPage> page;
    FrameAnalysis::mapFor(old,view,map);
    FrameAnalysis::bannerFor(old,view,page);
    Rect band{100,170,200,20};
    int projections=0;
    auto measure=[&](const PlateProjection&){++projections;return band;};
    FrameAnalysis::plate(latest,view,band,measure);
    FrameAnalysis::plate(old,view,band,measure);
    FrameAnalysis::plate(latest,view,band,measure);
    return reads==3 && map && page && projections==2;
}

bool homeRetryBlank(bool lowContrast){
    Frame vacant(1920,1080);
    auto view=vacant.rect();
    for(int x:{395,650,842,1059,1687})for(int y=1030;y<1060;++y)
        std::fill_n(vacant.data.data()+y*vacant.w+x,24,0xffffffffu);
    auto slot=Roi{.123,.507,.033,.039}.pixels(view);
    if(lowContrast)for(int y=slot.y;y<slot.bottom();++y)
        std::fill_n(vacant.data.data()+y*vacant.w+slot.x,slot.w,0xffa0a0a0u);
    Frame label=vacant;
    for(int y=0;y<slot.h;++y)for(int x=0;x<slot.w;++x){
        auto& pixel=label.data[(slot.y+y)*label.w+slot.x+x];
        if(lowContrast){
            // 184 bright samples and 448 new edges, all within 32 of the vacant fill.
            if(x>=8 && x<56 && y>=4 && y<38)pixel=(x/3+y/4)%2?0xffc0c0c0u:0xff808080u;
        }else if((x/3)%2 && (y/4)%2)pixel=0xffffffffu;
    }
    if(guideLayout(vacant,view)!=GuideLayout::Home)return false;
    Rect guide{425,1030,100,30};
    Blocks controls{{3,guide,L"移動",L"이동",{guide}}};
    ScanState s;
    auto& ui=s.anchors.ui;
    s.initialized=s.anchors.showingUi=true;
    s.anchors.screen=vacant.hash(view,false);
    ui.begin(vacant,s.anchors.screen,controls);
    ui.published(controls);
    auto start=Clock::now();
    s.scheduler.scheduleManual(start+200ms);
    auto poll=[&](const Frame& f,Clock::time_point at){
        bool skip=false;
        auto hash=f.hash(view,false);
        s.observeUi(f,view,hash,at,false,skip);
        s.anchors.screen=hash;
        if(ui.popupAppeared)s.scheduleRefresh(at,false);
    };
    poll(label,start);poll(label,start+25ms);
    auto first=s.popupAt();
    if(!s.popupPending() || s.beginManual(first)!=ManualTrigger::Popup ||
       !s.deferPopup(controls,first,ManualTrigger::Popup,&label) || !s.popupRetried())return false;
    auto retry=s.popupAt();
    poll(vacant,retry);
    if(s.beginManual(retry)!=ManualTrigger::Popup ||
       !s.deferPopup(controls,retry,ManualTrigger::Popup,&vacant) || s.popupPending() ||
       !ui.hasRejectedCard() || s.manualDue(retry))return false;
    poll(label,retry+25ms);
    if(!ui.hasRejectedCard() || s.manualDue(retry+25ms))return false;
    poll(label,retry+50ms);
    if(!ui.hasRejectedCard() || s.popupPending() || s.manualDue(retry+50ms))return false;
    poll(vacant,retry+75ms);
    if(!ui.hasRejectedCard() || s.manualDue(retry+75ms))return false;
    poll(vacant,retry+100ms);
    if(ui.hasRejectedCard() || s.manualTrigger(retry+100ms)!=ManualTrigger::Ordinary)return false;
    poll(label,retry+125ms);poll(label,retry+150ms);
    if(!s.popupPending())return false;
    poll(vacant,retry+175ms);
    if(!s.popupPending())return false;
    poll(vacant,retry+200ms);
    return !s.popupPending() && !ui.hasArrival() && !ui.hasRejectedCard();
}
}

void TestSuite::refactor(){
    test(textSnapshotLifetime(false) && textSnapshotLifetime(true),
         L"C owned text snapshots survive replacement, clear and scratch release on both paths");
    {
        ScopedWicReadback automatic(false);
        test(nestedWic(),L"C nested mapped canvases, moves and reused transparent clears are isolated");
        test(failedWicTarget(),L"C abandoned and failed targets preserve published text and recover on both paths");
        Frame wide(1920,1080);
        std::ranges::fill(wide.data,0xff353535u);
        Frame narrow=wide;
        Rect plate{742,790,436,60};
        for(int x:{779,1140})for(int d=-7;d<=7;++d){
            wide.data[820*wide.w+x+d]=0xffb4b4b4;
            wide.data[(820+d)*wide.w+x]=0xffb4b4b4;
        }
        Blocks name{{0,plate,L"テスト",L"아주 긴 이름의 마법소녀",{plate}}};
        test(compareWicPaths(wide,narrow,name,Config{},true),
             L"C mapped and readback speaker contraction and expansion match every byte after trim");
        Frame dark(960,540),light(960,540);
        std::ranges::fill(dark.data,0xff151515u);
        std::ranges::fill(light.data,0xfffafafau);
        Rect line{438,438,84,42};
        Blocks dialogue{{1,line,L"台詞",L"같은 대사가 계속 보입니다\n두 번째 줄도 선명합니다",{line}}};
        Config opt;opt.opacity=.1;
        test(compareWicPaths(dark,light,dialogue,opt,false) && compareWicPaths(light,dark,dialogue,opt,false),
             L"C mapped and readback contrast reversals and restorations match every byte");
    }
    test(badgeDamage(),L"AB clipped pickup badge stages changed rose under stroke outside the OCR line");
    test(borrowedObservations(),L"AB old black frame cannot contaminate a newer white capture");
    test(homeRetryBlank(false),L"AB Home rejection survives one blank on retry and clears after two vacant polls");
    test(homeRetryBlank(true),L"AB rejected Home text matching the vacant backdrop blocks the overdue manual scan");
    test(validInkDensity(22000000,10000,5600) && validInkDensity(560000,10000,5600) &&
         !validInkDensity(559999,10000,5600) && validInkDensity(28000000,10000,5600) &&
         !validInkDensity(28000001,10000,5600),L"AB large erasure uses wide inclusive ink density limits");
    Frame frame(640,360);
    Frame dib(frame.w,frame.h);
    PresentationHistory history;
    const auto full=frame.pixels().size_bytes();
    auto view=frame.rect();
    auto stage=[&](const Damage& damage,unsigned id=1){
        return history.stage(dib.data,frame,nullptr,view,id,damage);
    };
    auto accept=[&](uint64_t revision,unsigned id=1){
        history.accepted(nullptr,view,id,revision);
    };
    auto paint=[](Frame& f,Rect r,uint32_t c){
        for(int y=r.y;y<r.bottom();++y)
            std::fill_n(f.data.begin()+size_t(y)*f.w+r.x,r.w,c);
    };
    paint(frame,view,0xff212427);
    test(stage({1})==full && frame.data==dib.data,L"AB unknown presentation requires full copy");
    accept(1);
    Damage next{2,1};
    next.add({12,14,26,13});next.add({638,359,2,1});
    paint(frame,next.areas[0],0u);
    paint(frame,next.areas[1],0x80402010);
    test(stage(next)==4*(26*13+2) && frame.data==dib.data,L"AB disjoint dirty spans including transparent clears");
    accept(2);
    paint(frame,{12,14,1,1},0xffffffff);
    next.revision=4;next.baseline=3;
    test(stage(next)==full && frame.data==dib.data,L"AB coalesced revision forces complete presentation");
    accept(4);
    next.revision=5;next.baseline=4;
    test(stage(next,2)==full,L"AB generation change forces complete presentation");
    accept(5,2);
    next.revision=6;next.baseline=5;
    view.w-=1;
    test(stage(next,2)==full,L"AB geometry mismatch forces complete presentation");
    view=frame.rect();
    accept(5);
    history.invalidate();
    test(stage(next)==full,L"AB editor transition invalidates presentation");
    accept(5);
    bool partial=stage(next)<full;
    // A failed ULW call leaves the staging transaction uncommitted.
    test(partial && stage(next)==full,L"AB failed presentation recovers using full copy");
    accept(5);
    Damage overflow{6,5};
    for(int i=0;i<17;++i)overflow.add({i,0,1,1});
    test(stage(overflow)==full,L"AB bounded damage overflow falls back");
    accept(5);
    next.add({640,0,1,1});
    test(stage(next)==full,L"AB out-of-range dirty rectangle falls back");

    // Compare a real erasure, shadow and contrast refresh against a
    // full transfer after each mutation, including one dropped publication.
    Rect a{122,120,128,26},b{340,210,118,25};
    Blocks captions{{3,a,L"重ね",L"겹침",{a}},{3,b,L"表示",L"표시",{b}}};
    Config opt;opt.opacity=.68;
    RefreshLayer layer;
    bool equal=drawCached(layer,frame,captions,opt);
    test(equal && layer.mappedText()!=ScopedWicReadback::active() &&
         layer.text().pixels().size_bytes()==full,L"C selected text backend exposes the complete packed raster");
    auto presentFrame=[&](uint64_t revision){
        auto change=layer.publication(revision);
        size_t bytes=history.stage(dib.data,*layer.image(),nullptr,view,1,change);
        accept(revision);
        equal&=dib.data==layer.image()->data;
        return bytes;
    };
    if(equal){
        equal&=presentFrame(7)==full;
        for(uint64_t i=8;i<=13;++i){
            auto r=i%2?a:b;
            paint(frame,{r.x-8,r.y-8,r.w+16,r.h+16},i%4<2?0xff777777:0xffb0a080);
            if(!refreshBackground(layer,frame,layer.refreshedAt()+1s)){equal=false;break;}
            if(i==10){(void)layer.publication(i);continue;}
            equal&=(presentFrame(i)==full)==(i==11);
        }
    }
    test(equal,L"AB live damage metadata matches full raster through dropped update");

    FrameAnalysis cache;
    auto capture=cache.borrow(frame);
    auto epoch=cache.captureEpoch();
    auto first=SceneRouter::anchors(capture,view);
    auto panel=capture.speechPanel(view);
    Rect inset{20,10,600,330};
    test(first==SceneRouter::anchors(frame,view) && panel==frame.speechPanel(view) &&
         foreground(capture,inset).bounds==foreground(frame,inset).bounds &&
         guideLayout(capture,inset)==guideLayout(frame,inset) &&
         guideLayout(capture,view)==guideLayout(frame,view),L"AB viewport-scoped observations");
    paint(frame,view,0xffffffff);
    auto again=cache.borrow(frame);
    test(again.pixels().data()==capture.pixels().data() && cache.captureEpoch()!=epoch &&
         SceneRouter::anchors(again,view)==SceneRouter::anchors(frame,view) &&
         SceneRouter::anchors(again,view)!=first,L"AB recapture at identical address invalidates observations");
    // Real viewport changes and restoration must also invalidate same-epoch slots.
    int reads=0;
    auto sense=[&](Rect roi){return FrameAnalysis::get(again,roi,&FrameAnalysis::command,[&]{
        ++reads;return CommandSelection::None;
    });};
    sense(view);sense(view);sense(inset);sense(inset);sense(view);
    test(reads==3,L"AB same capture caches one observation per current viewport");
    epoch=cache.captureEpoch();
    auto bad=cache.capture({0,0,0,0});
    test(!bad && cache.captureEpoch()!=epoch,L"AB failed capture advances observation epoch");

    IdleRelease idle;
    auto t=Clock::now();
    test(!idle.due(true,t) && !idle.due(true,t+4999ms) && idle.due(true,t+5s) &&
         !idle.due(true,t+6s) && !idle.due(false,t+7s) && !idle.due(true,t+8s) &&
         idle.due(true,t+13s),L"AB quiescent trim is one shot and re-arms on resume");
    auto old=layer.snapshot();
    trimIdleCanvases(Clock::now()+6s);
    releaseCaptureSurface();releaseDisplaySurface();releaseRenderScratch();
    RefreshLayer resumed;
    test(drawCached(resumed,frame,captions,opt) && old && layer.snapshot()==old &&
         !resumed.publication(14).baseline,L"AB idle release preserves published pixels and resumes cold");
    Frame blank(400,200), dirty(400,200);
    paint(dirty,dirty.rect(),0xff332211);
    { Canvas init(dirty);init.finish(); }
    bool preserve=std::ranges::all_of(dirty.data,[](auto p){return p==0xff332211;});
    { Canvas transparent(dirty,Canvas::Base::Transparent);transparent.finish(); }
    test(preserve && dirty.data==blank.data,L"AB prefilled canvas preserved and transparent reuse has zero alpha");
}
}
