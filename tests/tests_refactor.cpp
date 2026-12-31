#include "translation.h"
#include "tests.h"
#include "caption_detail.h"
#include "ocr_preprocess.h"
#include "frame_observations.h"
#include "scan_state.h"
#include "presentation.h"
#include "worker.h"

namespace md {
namespace {
uint32_t scalarOcrPixel(const Frame& f,Rect r,double scale,bool contrast,int x,int y){
    auto at=[&](int u,int v){return f.pixels()[(r.y+v)*f.w+r.x+u];};
    if(scale==1.){
        auto p=at(x,y);
        if(!contrast)return p;
        return 0xff000000u|uint32_t(std::clamp((luminance(p)-115)*17/10+115,0,255))*0x010101u;
    }
    const double sx=std::max(0.,(x+.5)/scale-.5),sy=std::max(0.,(y+.5)/scale-.5);
    int l=int(sx),t=int(sy),u=int((sx-l)*256),v=int((sy-t)*256);
    int right=std::min(l+1,r.w-1),bottom=std::min(t+1,r.h-1);
    bool box=scale==.5 && !contrast;
    uint32_t result=box?0:0xff000000u;
    for(int k=0;k<(box?32:24);k+=8){
        auto get=[&](int a,int b){return int(at(a,b)>>k&255);};
        auto row=[&](int j){return (256-u)*get(l,j)+u*get(right,j);};
        int c=((256-v)*row(t)+v*row(bottom)+32768)/65536;
        if(contrast)c=std::clamp((c-115)*17/10+115,0,255);
        result|=uint32_t(c)<<k;
    }
    return result;
}

bool exactOcrPlane(double scale,bool contrast){
    using namespace winrt::Windows::Graphics::Imaging;
    OwnedFrame f(267,39);
    uint32_t seed=1;
    for(auto& p:f.data)p=seed=seed*1664525u+1013904223u;
    Rect r{4,2,263,37};
    int w=int(r.w*scale),h=int(r.h*scale);
    BitmapPlaneDescription plane{12,w,h,4*w+20};
    std::vector<uint8_t> bytes(plane.StartIndex+plane.Stride*(h-1)+4*w,0xcd);
    auto expected=bytes;
    for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        auto value=scalarOcrPixel(f,r,scale,contrast,x,y);
        std::memcpy(expected.data()+plane.StartIndex+y*plane.Stride+4*x,&value,4);
    }
    if(ocr_detail::writePlane(f,r,scale,contrast,{bytes.data(),bytes.size()-1},plane) ||
       ocr_detail::writePlane(f,r,scale,contrast,bytes,{-1,w,h,4*w}) ||
       ocr_detail::writePlane(f,r,scale,contrast,bytes,{0,w,h,4*w-4}) ||
       ocr_detail::writePlane(f,r,scale,contrast,bytes,{1,w,h,4*w}) ||
       !ocr_detail::writePlane(f,r,scale,contrast,bytes,plane) || bytes!=expected)return false;
    for(auto make:{ocr_detail::tryDirect,ocr_detail::copied}){
        auto bitmap=make(f,r,scale,contrast);
        if(!bitmap || bitmap.BitmapPixelFormat()!=BitmapPixelFormat::Bgra8 ||
           bitmap.BitmapAlphaMode()!=BitmapAlphaMode::Ignore || bitmap.PixelWidth()!=w || bitmap.PixelHeight()!=h)return false;
        winrt::Windows::Storage::Streams::Buffer readback(w*h*4);
        readback.Length(readback.Capacity());
        bitmap.CopyToBuffer(readback);
        for(int y=0;y<h;++y)
            if(std::memcmp(readback.data()+4*w*y,expected.data()+plane.StartIndex+y*plane.Stride,4*w))return false;
        bitmap.Close();
    }
    return true;
}

bool invalidOcrSources(){
    OwnedFrame f(8,2);
    std::array<uint8_t,64> bytes{};
    auto rejected=[&](Rect r,double scale){
        int w=scale==.5?4:8,h=scale==.5?1:2;
        return !ocr_detail::writePlane(f,r,scale,false,bytes,{0,w,h,4*w}) &&
               !ocr_detail::tryDirect(f,r,scale,false) &&
               !attempt([&]{ocr_detail::copied(f,r,scale,false);});
    };
    for(double scale:{.5,1.})for(Rect r:{Rect{1,0,8,2},Rect{0,1,8,2},Rect{-1,0,8,2},
                                        Rect{0,-1,8,2},Rect{INT_MAX,0,8,2},Rect{0,0,0,2}})
        if(!rejected(r,scale))return false;
    for(double scale:{0.,-1.,1e300,double(NAN),double(INFINITY)})
        if(!rejected(f.rect(),scale))return false;
    f.data.pop_back();
    return rejected(f.rect(),.5) && rejected(f.rect(),1.) && std::ranges::all_of(bytes,[](auto b){return !b;});
}

bool exactWinrtRecognition(){
    OwnedFrame f(3840,2160);
    std::ranges::fill(f.data,0xff303040);
    Canvas canvas(f);
    canvas.text({700,300,900,128},L"魔法少女の記憶",L"Yu Gothic UI",76,0xfff6f7fb);
    canvas.finish();
    auto engine=winrt::Windows::Media::Ocr::OcrEngine::TryCreateFromLanguage(winrt::Windows::Globalization::Language(L"ja"));
    auto direct=ocr_detail::tryDirect(f,f.rect(),.5,false);
    auto copied=ocr_detail::copied(f,f.rect(),.5,false);
    if(!engine || !direct)return false;
    auto text=engine.RecognizeAsync(direct).get().Text();
    return !text.empty() && text==engine.RecognizeAsync(copied).get().Text();
}
static_assert(!std::is_copy_constructible_v<TextRaster> && !std::is_copy_assignable_v<TextRaster>);
static_assert(std::is_nothrow_move_constructible_v<TextRaster> && std::is_nothrow_move_assignable_v<TextRaster>);
static_assert(std::is_same_v<decltype(std::declval<const RefreshLayer&>().text()),RasterView>);
static_assert(std::is_same_v<decltype(std::declval<const TextRaster&>().view()),RasterView>);
static_assert(std::is_trivially_copyable_v<RasterView> && !std::is_constructible_v<OwnedFrame,RasterView>);

bool textSnapshotLifetime(bool readback){
    ScopedWicReadback path(readback);
    OwnedFrame source(640,360);
    std::ranges::fill(source.data,0xff353535u);
    Rect box{62,95,164,30};
    Blocks rows{{BlockKind::Ui,box,L"表示",L"표시",{box}}};
    Config opt;
    RefreshLayer layer;
    if(!drawCached(layer,source,rows,opt) || layer.mappedText()==readback)return false;
    OwnedFrame saved=layer.copyText();
    if(saved.rect()!=source.rect() || saved.data.size()!=source.data.size() ||
       saved.data.data()==layer.text().pixels().data() ||
       !std::ranges::any_of(saved.data,[](auto p){return p!=0;}))return false;
    const auto original=saved.data;
    if(!std::ranges::equal(original,layer.text().pixels()))return false;
    // Reuse the same size with different ink, then retire the replacement.
    rows.front().ko=L"다른 내용";
    if(!drawCached(layer,source,rows,opt) || layer.mappedText()==readback ||
       std::ranges::equal(original,layer.text().pixels()) || saved.data!=original)return false;
    OwnedFrame replacement=layer.copyText();
    const auto expected=replacement.data;
    if(!std::ranges::equal(expected,layer.text().pixels()))return false;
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

void leadingUiLayout(TestSuite& suite){
    OwnedFrame src(960,540);
    constexpr uint32_t backdrop=0xff4c4850;
    std::ranges::fill(src.data,backdrop);
    // Same two detector rectangles and text as the 2000x1125 character
    // header, translated horizontally into a smaller synthetic frame.
    Block header{BlockKind::Ui,{417,177,154,98},L"桜隠れ\n天音月夜",L"벚꽃 숨기\n아마네 츠쿠요",
                 {{417,177,154,52},{421,231,150,44}}};
    const int originalRight=header.box.right()+header.lines.front().h/4;
    Config cfg;
    RefreshLayer layer;
    require(drawCached(layer,src,{header},cfg),"Leading UI render");
    const auto& patch=layer.regions().front();
    auto layout=patch.layout;
    auto text=layer.text().pixels();
    bool inside=true;
    size_t tail=0;
    for(int y=0;y<src.h;++y)for(int x=0;x<src.w;++x){
        auto offset=size_t(y)*src.w+x;
        if(!(text[offset]>>24))continue;
        inside&=x>=layout.x && x<layout.right() && y>=layout.y && y<layout.bottom();
        if(x>=originalRight+20 && (text[offset]>>24)>200)tail=offset;
    }
    suite.test(patch.lines.size()==2 && inside && tail && layout.right()>originalRight &&
               united(patch.bounds,layout)==patch.bounds,
               L"Tsukuyo stays on the second line with all ink and shadows inside the leading layout");

    PresentationHistory history;
    OwnedFrame staged(src.w,src.h);
    history.stage(staged.data,*layer.image(),nullptr,src.rect(),1,layer.publication(1));
    history.accepted(nullptr,src.rect(),1,1);
    auto initial=staged.data;
    // Change only the backdrop beyond the source erase area. The extended
    // name must participate in contrast refresh and partial presentation.
    auto paint=[&](Rect box,uint32_t color){
        for(int y=box.y;y<box.bottom();++y)
            std::fill_n(src.data.begin()+size_t(y)*src.w+box.x,box.w,color);
    };
    int flank=originalRight+20;
    paint({flank,layout.y,layout.right()-flank,layout.h},0xfffafafa);
    bool refreshed=refreshBackground(layer,src,layer.refreshedAt()+1s);
    auto damage=layer.publication(2);
    auto bytes=history.stage(staged.data,*layer.image(),nullptr,src.rect(),1,damage);
    history.accepted(nullptr,src.rect(),1,2);
    suite.test(refreshed && damage.count==1 && united(damage.areas[0],layout)==damage.areas[0] &&
               bytes<src.pixels().size_bytes() && staged.data!=initial && staged.data==layer.image()->data,
               L"Leading UI extended glyphs refresh with complete partial damage");
    std::ranges::fill(src.data,backdrop);
    bool restored=refreshBackground(layer,src,layer.refreshedAt()+1s);
    history.stage(staged.data,*layer.image(),nullptr,src.rect(),1,layer.publication(3));
    history.accepted(nullptr,src.rect(),1,3);
    suite.test(restored && staged.data==initial && staged.data==layer.image()->data,
               L"Leading UI contrast refresh leaves no stale shading");
    // A one-pixel separator may miss every old glyph sample. Recheck the
    // entire possible extension on a refresh, without another drawCached.
    const int stop=originalRight+52;
    const auto initialText=layer.copyText();
    auto refreshAndStage=[&](uint64_t revision){
        if(!refreshBackground(layer,src,layer.refreshedAt()+1s))return false;
        auto change=layer.publication(revision);
        auto copied=history.stage(staged.data,*layer.image(),nullptr,src.rect(),1,change);
        history.accepted(nullptr,src.rect(),1,revision);
        return change.count==1 && united(change.areas[0],layout)==change.areas[0] &&
               copied<src.pixels().size_bytes() && staged.data==layer.image()->data;
    };
    Rect separator{stop,layout.y,1,layout.h};
    paint(separator,0xffededed);
    bool shrank=refreshAndStage(4);
    auto narrower=layer.regions().front().layout;
    bool clean=true;
    auto narrowedText=layer.text().pixels();
    for(int y=layout.y;y<layout.bottom();++y)for(int x=stop;x<layout.right();++x){
        auto offset=size_t(y)*src.w+x;
        if(narrowedText[offset] || staged.data[offset])clean=false;
    }
    suite.test(shrank && narrower.right()<=stop-3 && narrower.x==layout.x && clean,
               L"Leading UI retracts on a live separator and clears the full old raster and presentation");
    paint(separator,backdrop);
    suite.test(refreshAndStage(5) && layer.regions().front().layout==layout &&
               layer.regions().front().lines.size()==2 && staged.data==initial &&
               std::ranges::equal(layer.text().pixels(),initialText.data) &&
               !refreshBackground(layer,src,layer.refreshedAt()+1s),
               L"Tsukuyo returns to the original two-line raster after the separator disappears");
    // Shared text can include a noErase badge outside the erasure graph.
    // Both draw orders must survive contraction and expansion unchanged.
    Block badge{BlockKind::Ui,{430,150,110,26},L"注目",L"추천"};
    badge.noErase=true;
    for(bool badgeFirst:{false,true}){
        Blocks overlap{header,badge};
        if(badgeFirst)std::ranges::reverse(overlap);
        RefreshLayer live;
        require(drawCached(live,src,overlap,cfg),"Overlapping header render");
        auto index=badgeFirst?1u:0u;
        auto matchesFresh=[&](uint32_t color,uint64_t revision){
            const auto old=live.regions()[index].layout;
            paint(separator,color);
            if(!refreshBackground(live,src,live.refreshedAt()+1s))return false;
            RefreshLayer fresh;
            if(!drawCached(fresh,src,overlap,cfg))return false;
            const auto next=live.regions()[index].layout;
            auto change=live.publication(revision);
            return old!=next && next==fresh.regions()[index].layout && change.count==1 &&
                   united(change.areas[0],united(old,next))==change.areas[0] &&
                   std::ranges::equal(live.text().pixels(),fresh.text().pixels()) &&
                   live.image()->data==fresh.image()->data;
        };
        live.publication(1);
        auto order=badgeFirst?L" / badge first":L" / header first";
        suite.test(matchesFresh(0xffededed,2),Str(L"Leading UI overlapping badge matches fresh contraction")+order);
        suite.test(matchesFresh(backdrop,3),Str(L"Leading UI overlapping badge matches fresh expansion")+order);
    }
    auto shortLabel=header;
    shortLabel.ko=L"새\n화면";
    require(drawCached(layer,src,{shortLabel},cfg),"Leading UI replacement");
    history.stage(staged.data,*layer.image(),nullptr,src.rect(),2,layer.publication(6));
    suite.test(tail && !staged.data[tail] && staged.data==layer.image()->data &&
               layer.regions().front().layout.right()==originalRight,
               L"Leading UI shorter replacement clears the previous name extension");

    auto bounded=[&]{
        const auto& region=layer.regions().front();
        return region.layout.right()>originalRight && region.layout.right()<=stop-3 &&
               region.bounds.right()<stop;
    };
    // The top margin clamps to zero, leaving both margins below the label.
    auto topHeader=header;
    const int shift=layout.y-50;
    topHeader.box.y-=shift;
    for(auto& line:topHeader.lines)line.y-=shift;
    Block top{BlockKind::Ui,{600,0,80,40},L"隣人",L"이웃"};
    suite.test(drawCached(layer,src,{topHeader,top},cfg) && layer.regions()[1].layout==Rect{590,0,100,60} &&
               layer.regions()[0].layout.y==50 && layer.regions()[0].layout.right()<590,
               L"Leading UI reserves the full top-clamped sibling through y=60");
    top.box.x=0;
    suite.test(drawCached(layer,src,{top},cfg) && layer.regions()[0].layout==Rect{0,0,100,60},
               L"Leading UI padding preserves both margins at the top left");
    Block preceding{BlockKind::Ui,{400,146,200,32},L"見出し",L"제목"};
    suite.test(drawCached(layer,src,{preceding,header},cfg) &&
               layer.regions()[1].layout.x==404 && layer.regions()[1].layout.w>=167,
               L"Leading UI keeps full width under a wider title overlapping by one pixel");
    Block adjacent{BlockKind::Ui,{header.box.right()+1,190,80,32},L"隣人",L"이웃"};
    suite.test(drawCached(layer,src,{header,adjacent},cfg) &&
               layer.regions()[0].layout.right()<=layer.regions()[1].layout.x &&
               layer.regions()[1].layout.x==adjacent.box.x-adjacent.box.h/4,
               L"Leading UI leaves the adjacent column's full painted margin clear");
    auto ragged=header;
    ragged.lines.front().w=151;
    adjacent.box={570,190,80,32};
    suite.test(drawCached(layer,src,{ragged,adjacent},cfg) &&
               layer.regions()[0].layout.right()<=layer.regions()[1].layout.x &&
               layer.regions()[1].layout.x==562,
               L"Leading UI reserves a sibling beside the shorter first line of a ragged header");
    Block sibling{BlockKind::Ui,{stop,249,80,32},L"隣",L"옆",{},true};
    suite.test(drawCached(layer,src,{header,sibling},cfg) && bounded(),
               L"Leading UI stops before a sibling overlapping only its lower rows");
    // Pending and failed labels aren't part of the progress list. Their
    // full layout, including an unclipped left margin, is still reserved.
    sibling.clipped=false;
    sibling.ja=L"隣人";
    sibling.ko.clear();
    Blocks detected{header,sibling};
    Cache cache(suite.scratch/L"leading-progress.json",20,true);
    Rect pendingLayout{},completeLayout{};
    bool parity=true;
    auto show=[&](const Blocks& visible){
        OwnedFrame plain(src.w,src.h);
        require(drawCached(layer,src,visible,cfg,{},detected),"Progressive layout");
        parity&=draw(plain,src,visible,cfg,{},detected) && plain.data==layer.image()->data;
        (visible.size()==1?pendingLayout:completeLayout)=layer.regions().front().layout;
    };
    auto progress=translateUi(detected,cache,[](auto&,auto&){return Str(L"이웃");},
                              []{return false;},show,1);
    int siblingLeft=sibling.box.x-sibling.box.h/4;
    suite.test(progress && parity && pendingLayout==completeLayout && pendingLayout.right()>originalRight &&
               pendingLayout.right()<=siblingLeft-3 && layer.regions().back().layout.x==siblingLeft,
               L"Leading UI reserves the pending sibling margin through progressive rendering");
    detected.back().ko.clear();
    Cache failedCache(suite.scratch/L"leading-failed.json",20,true);
    pendingLayout={};
    auto failed=translateUi(detected,failedCache,[](auto&,auto&)->Str{throw std::runtime_error("offline");},
                            []{return false;},show,1,true);
    paint({flank,layout.y,1,layout.h},0xffededed);
    bool reduced=refreshBackground(layer,src,layer.refreshedAt()+1s) &&
                 layer.regions().front().layout.right()<flank;
    std::ranges::fill(src.data,backdrop);
    suite.test(!failed && parity && pendingLayout==completeLayout && reduced &&
               refreshBackground(layer,src,layer.refreshedAt()+1s) &&
               layer.regions().front().layout==pendingLayout,
               L"Leading UI preserves a failed sibling's limit when re-expanding on refresh");
    paint({stop,180,1,85},0xffededed);
    suite.test(drawCached(layer,src,{header},cfg) && bounded(),
               L"Leading UI detects a one-pixel card separator");
    std::ranges::fill(src.data,backdrop);
    paint({stop,232,48,21},0xffa68940);
    suite.test(drawCached(layer,src,{header},cfg) && bounded(),
               L"Leading UI stops before a colored badge without an OCR box");
    std::ranges::fill(src.data,backdrop);
    header.leading=true;
    suite.test(drawCached(layer,src,{header},cfg,{0,0,stop,src.h}) &&
               layer.regions().front().layout.right()==stop && layer.regions().front().layout.x==header.box.x,
               L"Leading UI respects the viewport and explicit left edge");
    auto roster=header;
    roster.box=roster.lines.front();
    roster.lines={roster.box};
    roster.ja=L"天音月夜";
    roster.ko=L"아마네 츠쿠요";
    suite.test(drawCached(layer,src,{roster},cfg) && !layer.regions().front().leading &&
               layer.regions().front().layout.right()==originalRight,
               L"Leading UI single-line roster labels retain their original width");
    auto flattened=header;
    flattened.ko=L"벚꽃 숨기 아마네 츠쿠요";
    suite.test(drawCached(layer,src,{flattened},cfg) && !layer.regions().front().leading &&
               layer.regions().front().layout.right()==originalRight,
               L"Leading UI requires an explicit translated line break");
    header.clipped=true;
    suite.test(drawCached(layer,src,{header},cfg) && layer.regions().front().layout==header.box,
               L"Leading UI leaves clipped labels in their original boxes");
}

bool badgeDamage(){
    OwnedFrame src(1920,1080),staged(src.w,src.h);
    Rect box{1300,465,360,30},line{1370,465,220,30};
    Blocks badge{{BlockKind::Ui,box,L"PU率60%",L"픽업 60%",{line},true}};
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
    OwnedFrame black(640,360),white(640,360);
    std::ranges::fill(white.data,0xffffffffu);
    auto view=black.rect();
    FrameAnalysis analysis;
    auto old=analysis.borrow(black);
    auto current=analysis.borrow(white);
    if(!old.cinema(view) || current.cinema(view) || !old.cinema(view))return false;
    static_assert(!std::is_copy_constructible_v<BorrowedFrame> &&
                  !std::is_constructible_v<OwnedFrame,BorrowedFrame>);
    // A clone has no observation attachment and cannot alias either buffer.
    auto rebound=current.clone();
    std::ranges::fill(rebound.data,0u);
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

OwnedFrame vacantHome(){
    OwnedFrame vacant(1920,1080);
    for(int x:{395,650,842,1059,1687})for(int y=1030;y<1060;++y)
        std::fill_n(vacant.data.data()+y*vacant.w+x,24,0xffffffffu);
    return vacant;
}

bool observationDeadlines(bool speech){
    auto idle=vacantHome();
    auto changed=idle;
    auto view=idle.rect();
    auto region=(speech?hud::homeSpeech:hud::partyWatch).pixels(view);
    for(int y=region.y;y<region.bottom();++y)for(int x=region.x;x<region.right();++x)
        if((x/5+y/4)%2 && (!speech || x<region.x+region.w/3))changed.data[y*changed.w+x]=0xffffffffu;
    if(guideLayout(idle,view)!=GuideLayout::Home || homeSpeechVisible(changed,view)!=speech)return false;
    Blocks rows;
    for(int x:{425,680,880}){
        rows.push_back({BlockKind::Ui,{x,1030,85,30},L"移動",L"이동"});
        rows.back().leading=true;
    }
    UiObserver observer;
    observer.begin(idle,idle.hash(view,false),rows);
    observer.published(rows);
    auto hash=changed.hash(view,false);
    auto start=Clock::time_point{}+10s;
    auto deadline=start+(speech?85ms:90ms);
    auto analysis=[&](Clock::time_point time){
        return observer.observe(changed,hash,UiPhase::displayed,false,time);
    };
    auto settled=[&](const UiChangeSet& change){return speech?change.speechReady:change.bodyArrived;};
    if(settled(analysis(start)))return false;
    for(int n=0;n<3;++n){
        if(observer.snapshot().canRepaint(changed)==speech)return false;
        if(settled(observer.observe(changed,hash,UiPhase::displayed)) ||
           settled(observer.observe(changed,hash,UiPhase::autoRequest,false,deadline)))return false;
    }
    if(settled(analysis(deadline-1ms)))return false;
    auto due=analysis(deadline);
    return due.stale && settled(due);
}

enum class HomeCase { RetryBlank, LateArrival, AlreadyTranslated, Untranslated };
bool homeRetryBlank(bool lowContrast,HomeCase scenario=HomeCase::RetryBlank){
    auto vacant=vacantHome();
    auto view=vacant.rect();
    auto slot=Roi{.123,.507,.033,.039}.pixels(view);
    if(lowContrast)for(int y=slot.y;y<slot.bottom();++y)
        std::fill_n(vacant.data.data()+y*vacant.w+slot.x,slot.w,0xffa0a0a0u);
    OwnedFrame label=vacant;
    for(int y=0;y<slot.h;++y)for(int x=0;x<slot.w;++x){
        auto& pixel=label.data[(slot.y+y)*label.w+slot.x+x];
        if(lowContrast){
            // 184 bright samples and 448 new edges, all within 32 of the vacant fill.
            if(x>=8 && x<56 && y>=4 && y<38)pixel=(x/3+y/4)%2?0xffc0c0c0u:0xff808080u;
        }else if((x/3)%2 && (y/4)%2)pixel=0xffffffffu;
    }
    if(guideLayout(vacant,view)!=GuideLayout::Home)return false;
    Rect guide{425,1030,100,30};
    Blocks controls{{BlockKind::Ui,guide,L"移動",L"이동",{guide}}};
    ScanState s;
    auto& ui=s.anchors.ui;
    s.initialized=s.anchors.showingUi=true;
    s.anchors.screen=vacant.hash(view,false);
    ui.begin(vacant,s.anchors.screen,controls);
    ui.published(controls);
    auto start=Clock::now();
    if(scenario!=HomeCase::RetryBlank){
        UiAttempt attempt(s.ticket(ManualTrigger::Ordinary,false));
        auto hash=label.hash(view,false);
        const bool detected=scenario!=HomeCase::LateArrival;
        auto found=controls;
        if(detected)found.push_back({BlockKind::Ui,slot,L"受取",scenario==HomeCase::AlreadyTranslated?L"수령":L"",{slot}});
        const auto& rendered=scenario==HomeCase::AlreadyTranslated?found:controls;
        attempt.candidate.begin(detected?label:vacant,detected?hash:s.anchors.screen,found,&ui);
        for(int pass=0;pass<2;++pass){
            if(!attempt.canPublish(s,found,rendered) ||
               attempt.candidate.observe(label,hash,UiPhase::autoRequest).stale)return false;
            auto change=ui.observe(label,hash,UiPhase::displayed);
            if(change.popupAppeared!=(pass==1) || change.hasArrival!=(pass==1))return false;
            if(pass && change.arrivalGeneration<=attempt.ticket.capturedThrough)return false;
        }
        auto generation=ui.arrivalGeneration();
        if(!attempt.canPublish(s,found,rendered))return false;
        attempt.commit(s,found,rendered,view,start);
        if(!attempt.finish(s,found,start) || ui.arrivalGeneration()!=generation)return false;
        if(scenario==HomeCase::AlreadyTranslated){
            for(int poll=0;poll<4;++poll)
                if(ui.observe(label,hash,UiPhase::displayed,false,start+100ms*poll).popupAppeared)return false;
            return !ui.hasArrival() && !s.popupPending() && !s.uiDue(start+1s) && !ui.hasRejectedCard() &&
                   s.manualTrigger(start+1s)==ManualTrigger::Ordinary;
        }
        if(!ui.hasArrival() ||
           s.uiDue(start+114ms) || !s.uiDue(start+115ms))return false;
        if(!s.deferPopup(controls,start+115ms,s.ticket(ManualTrigger::Popup,false),&label) ||
           !s.popupRetried() || !s.uiDue(start+285ms))return false;
        auto rows=controls;
        rows.push_back({BlockKind::Ui,slot,L"受取",L"수령",{slot}});
        UiAttempt retry(s.ticket(ManualTrigger::Popup,false));
        if(s.deferPopup(rows,start+285ms,retry.ticket,&label) ||
           retry.canPublish(s,rows,controls) || !retry.canPublish(s,rows,rows))return false;
        retry.candidate.begin(label,hash,rows,&ui);
        retry.commit(s,rows,rows,view,start+285ms);
        return retry.finish(s,rows,start+285ms) && !ui.hasArrival() && !s.popupPending();
    }
    s.scheduler.scheduleManual(start+200ms);
    auto poll=[&](const Frame& f,Clock::time_point at){
        bool skip=false;
        auto hash=f.hash(view,false);
        s.observeUi(f,view,hash,at,false,skip);
        s.anchors.screen=hash;
        if(s.anchors.changes.popupAppeared)s.scheduleRefresh(at,false);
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
    {
        OwnedFrame src(1920,1080);
        std::ranges::fill(src.data,0xff181818u);
        Rect gem{8,126,72,48};
        Blocks rows{{BlockKind::Ui,gem,L"石",L"돌",{gem}}};
        RefreshLayer layer;
        Config options;
        options.bgRefresh=1;
        bool prepared=drawCached(layer,src,rows,options);
        // A newly visible stone reward reserves the first 4.3% of the screen,
        // leaving the original glyph box empty after safeCaption clips it.
        for(int y=135;y<168;++y)std::fill_n(src.data.begin()+y*src.w+120,50,0xffeeeeeeu);
        src.data[88*src.w+210]=src.data[207*src.w+210]=0xffffffffu;
        auto env=makeEraseEnv(src,src.rect());
        test(prepared && env.reward && !env.caption(src,rows[0],gem).w &&
             !refreshBackground(layer,src,layer.refreshedAt()+1s) && !layer.ready() && !layer.snapshot(),
             L"Failed erasure invalidates the entire partially repainted layer");
    }
    test(invalidOcrSources(),L"WinRT rejects invalid crop, scale and truncated source before rendering");
    for(double scale:{.5,1.,1.5,2.})for(bool contrast:{false,true})
        test(exactOcrPlane(scale,contrast),std::format(L"WinRT scalar, padded, direct and copied BGRA scale {} contrast {}",scale,contrast));
    test(exactWinrtRecognition(),L"WinRT 4K direct and copied half-scale recognition agree");
    {
        OwnedFrame original(640,360),live(640,360);
        FrameAnalysis analysis;
        auto stale=analysis.borrow(original);
        int captures=0;
        auto current=[&]() -> std::optional<BorrowedFrame>{
            original.data.front()=99;
            live.data.front()=++captures;
            if(captures==4)return {};
            return analysis.borrow(live);
        };
        auto render=[&](const Frame& frame){
            test(frame.pixels().data()==live.data.data() &&
                 frame.pixels().front()==unsigned(captures) && stale.pixels().front()==99,
                 L"Progressive UI renders the live validated DIB before recapture");
        };
        test(renderValidatedUi(current,render) && captures==2 && !renderValidatedUi(current,render) && captures==4,
             L"Progressive UI rechecks publication after every render");
    }
    {
        OwnedFrame book(960,540);
        for(int y:{177,868})std::fill_n(book.data.begin()+(y/2)*book.w,book.w,0xffffffffu);
        auto area=hudBox(book.rect(),1060,732,2120,864);
        Blocks rows{{BlockKind::Ui,area,L"記憶の光 Episode",L""}};
        int calls=0;
        float score=.899f;
        auto read=[&](const Frame&,Rect box){
            ++calls;
            Blocks hits{{BlockKind::Ui,box,L"記憶の光 Episode12",L""}};
            hits.front().confidence=score;
            return hits;
        };
        recoverUiRegions(book,book.rect(),rows,read,false);
        test(!calls && !numberedEpisode(rows.front().ja),L"WinRT skips confidence-only masked book OCR");
        recoverUiRegions(book,book.rect(),rows,read,true);
        test(calls==1 && !numberedEpisode(rows.front().ja),L"Book recovery rejects scores below 0.9");
        score=.9f;
        recoverUiRegions(book,book.rect(),rows,read,true);
        test(calls==2 && numberedEpisode(rows.front().ja) && rows.front().box==area,
             L"Book recovery accepts exactly 0.9 and restores screen coordinates");
    }
    test(textSnapshotLifetime(false) && textSnapshotLifetime(true),
         L"C owned text snapshots survive replacement, clear and scratch release on both paths");
    {
        ScopedWicReadback automatic(false);
        test(nestedWic(),L"C nested mapped canvases, moves and reused transparent clears are isolated");
        test(failedWicTarget(),L"C abandoned and failed targets preserve published text and recover on both paths");
        OwnedFrame wide(1920,1080);
        std::ranges::fill(wide.data,0xff353535u);
        OwnedFrame narrow=wide;
        Rect plate{742,790,436,60};
        for(int x:{779,1140})for(int d=-7;d<=7;++d){
            wide.data[820*wide.w+x+d]=0xffb4b4b4;
            wide.data[(820+d)*wide.w+x]=0xffb4b4b4;
        }
        Blocks name{{BlockKind::Speaker,plate,L"テスト",L"아주 긴 이름의 마법소녀",{plate}}};
        test(compareWicPaths(wide,narrow,name,Config{},true),
             L"C mapped and readback speaker contraction and expansion match every byte after trim");
        OwnedFrame dark(960,540),light(960,540);
        std::ranges::fill(dark.data,0xff151515u);
        std::ranges::fill(light.data,0xfffafafau);
        Rect line{438,438,84,42};
        Blocks dialogue{{BlockKind::Dialogue,line,L"台詞",L"같은 대사가 계속 보입니다\n두 번째 줄도 선명합니다",{line}}};
        Config opt;opt.opacity=.1;
        test(compareWicPaths(dark,light,dialogue,opt,false) && compareWicPaths(light,dark,dialogue,opt,false),
             L"C mapped and readback contrast reversals and restorations match every byte");
    }
    leadingUiLayout(*this);
    test(badgeDamage(),L"AB clipped pickup badge stages changed rose under stroke outside the OCR line");
    test(borrowedObservations(),L"AB old black frame cannot contaminate a newer white capture");
    test(observationDeadlines(true),L"Revalidation and paint preserve the 85 ms Home speech deadline");
    test(observationDeadlines(false),L"Revalidation and paint preserve the 90 ms content deadline");
    test(homeRetryBlank(false,HomeCase::LateArrival),L"Home collection arriving during publication keeps its first read and retry");
    test(homeRetryBlank(false,HomeCase::AlreadyTranslated),L"Translated Home collection leaves no phantom popup or manual suppression");
    test(homeRetryBlank(false,HomeCase::Untranslated),L"Detected but untranslated Home collection keeps its first read and retry");
    test(homeRetryBlank(false),L"AB Home rejection survives one blank on retry and clears after two vacant polls");
    test(homeRetryBlank(true),L"AB rejected Home text matching the vacant backdrop blocks the overdue manual scan");
    test(validInkDensity(22000000,10000,5600) && validInkDensity(560000,10000,5600) &&
         !validInkDensity(559999,10000,5600) && validInkDensity(28000000,10000,5600) &&
         !validInkDensity(28000001,10000,5600),L"AB large erasure uses wide inclusive ink density limits");
    OwnedFrame frame(640,360);
    OwnedFrame dib(frame.w,frame.h);
    PresentationHistory history;
    const auto full=frame.pixels().size_bytes();
    auto view=frame.rect();
    auto stage=[&](const Damage& damage,unsigned id=1){
        return history.stage(dib.data,frame,nullptr,view,id,damage);
    };
    auto accept=[&](uint64_t revision,unsigned id=1){
        history.accepted(nullptr,view,id,revision);
    };
    auto paint=[](OwnedFrame& f,Rect r,uint32_t c){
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
    Blocks captions{{BlockKind::Ui,a,L"重ね",L"겹침",{a}},{BlockKind::Ui,b,L"表示",L"표시",{b}}};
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
    {
        FrameAnalysis other;
        constexpr Rect sample{0,0,2,2};
        auto lease=cache.capture(sample);
        require(lease.has_value(),"Desktop DIB capture failed");
        auto saved=lease->clone();
        auto nextLease=other.capture(sample);
        require(nextLease.has_value(),"Desktop DIB recapture failed");
        test(nextLease->pixels().size()==4 && !attempt([&]{return lease->pixels();}),
             L"Another analyzer's capture expires the previous desktop DIB lease");
        releaseCaptureSurface();
        test(!attempt([&]{return nextLease->pixels();}) && saved.pixels().size()==4 &&
             again.pixels().data()==frame.data.data(),
             L"Releasing the capture surface expires only DIB leases, preserving clones and replay pixels");
    }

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
    OwnedFrame blank(400,200), dirty(400,200);
    paint(dirty,dirty.rect(),0xff332211);
    { Canvas init(dirty);init.finish(); }
    bool preserve=std::ranges::all_of(dirty.data,[](auto p){return p==0xff332211;});
    { Canvas transparent(dirty,Canvas::Base::Transparent);transparent.finish(); }
    test(preserve && dirty.data==blank.data,L"AB prefilled canvas preserved and transparent reuse has zero alpha");
}
}
