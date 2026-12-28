#include "video8.h"

namespace md {
// Keep the real header and footer. Only remove the card and compare two
// observations at each height, with exact area resampling before masking.
void hoverSweep(TestSuite& suite,const Frame& source,const Blocks& initial,const Blocks& rows,const Str& model,bool coin){
    constexpr int first=180,last=2160;
    std::array<bool,last-first+1> errors{};
    const AreaScaler scaler(source);
    parallelFor(first,last+1,[&](int h){
        int w=MulDiv(h,16,9);
        auto f=scaler.scale(w,h);
        auto blank=f;
        fill8(blank,(coin?coin8:acquire8).pixels(f.rect()),coin?0xffaaa9aa:0xff433b37);
        UiSnapshot snapshot;
        snapshot.begin(blank,screen8(blank),scaledRows8(initial,source.rect(),f.rect()));
        auto hash=screen8(f);
        bool early=snapshot.stale(f,hash,UiPhase::displayed);
        errors[h-first]=early || !snapshot.stale(f,hash,UiPhase::displayed) || !snapshot.popupAppeared ||
                          !snapshot.coversArrival(scaledRows8(rows,source.rect(),f.rect()));
    });
    auto count=std::ranges::count(errors,true);
    Str detail;
    for(int h=first;h<=last;++h)if(errors[h-first])detail+=L" "+std::to_wstring(h);
    auto label=L"V8 "+model+L" R6 P2-3 "+(coin?L"coin ":L"acquire ");
    suite.test(!count,label+L"misses "+std::to_wstring(count)+L"/1981"+detail);
    for(int h:{180,360,668,720,1080,2160})
        suite.test(!errors[h-first],label+std::to_wstring(MulDiv(h,16,9))+L"x"+std::to_wstring(h));
}
// Exercise the actual classifier on area-averaged frames. Generate width
// from each integral height: deriving height from width loses some rows.
void playerSweep(TestSuite& suite,const Frame& source,bool player,const Str& id){
    constexpr int first=180,last=1080;
    std::array<bool,last-first+1> errors{};
    const AreaScaler scaler(source);
    parallelFor(first,last+1,[&](int h){
        auto f=scaler.scale(MulDiv(h,16,9),h);
        errors[h-first]=(foreground(f,f.rect()).reward==RewardPanel::Player)!=player;
    });
    auto count=std::ranges::count(errors,true);
    Str detail;
    for(int h=first;h<=last;++h)if(errors[h-first])detail+=L" "+std::to_wstring(h);
    suite.test(!count,L"V8 P2-1 "+id+(player?L" missed ":L" false positive ")+
               std::to_wstring(count)+L"/901"+detail);
}

// Hold the detected word constant while jittering the merged OCR endpoint.
// Test every small integral height, including widths which round off 16:9.
bool mouseSweep(const Frame& source){
    const AreaScaler scaler(source);
    std::array<bool,181> errors{};
    parallelFor(180,361,[&](int h){
        int w=MulDiv(h,16,9);
        auto f=scaler.scale(w,h);
        int top=h*guideInkTop/1000,bottom=h*guideInkEnd/1000;
        int last=-1;
        for(int x=w*605/1000;x<w*636/1000;++x)for(int y=top;y<bottom;++y)
            if(luminance(f.data[size_t(y)*w+x])>=199)last=x;
        if(last<0){errors[h-180]=true;return;}
        int left=MulDiv(w,542,1000);
        for(int delta=-10;delta<=2;++delta){
            int end=MulDiv(w,724,1000)+delta;
            Blocks merged{{3,{left,top,end-left,bottom-top},L"クエスト選択",{}}};
            splitGuides(f,f.rect(),merged);
            if(merged.size()!=1 || merged.front().box.x<=last)errors[h-180]=true;
        }
    });
    return std::ranges::none_of(errors,[](bool error){return error;});
}
}
