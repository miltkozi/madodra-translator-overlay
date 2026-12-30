#include "video8.h"

namespace md {
Sweeps8::Source& Sweeps8::add(const Str& id,Fixture owner){
    auto& source=sources[id];
    if(!source.owner)source.owner=std::move(owner);
    else if(source.owner!=owner)
        require(source.owner->rect()==owner->rect() && source.owner->data==owner->data,"V8 source changed");
    return source;
}

static bool mouseAt(const Frame& f){
    int w=f.w,h=f.h;
    int top=h*guideInkTop/1000,bottom=h*guideInkEnd/1000;
    int last=-1;
    for(int x=w*605/1000;x<w*636/1000;++x)for(int y=top;y<bottom;++y)
        if(luminance(f.pixels()[size_t(y)*w+x])>=199)last=x;
    if(last<0)return false;
    int left=MulDiv(w,542,1000);
    bool good=true;
    for(int delta=-10;delta<=2;++delta){
        int end=MulDiv(w,724,1000)+delta;
        Blocks merged{{BlockKind::Ui,{left,top,end-left,bottom-top},L"クエスト選択",{}}};
        splitGuides(f,f.rect(),merged);
        if(merged.size()!=1 || merged.front().box.x<=last)good=false;
    }
    return good;
}

void Sweeps8::run(TestSuite& suite)const{
    constexpr int first=180;
    for(const auto& [id,source]:sources){
        const auto& original=*source.owner;
        const AreaScaler scaler(original);
        const bool coin=id.contains(L"coin"),player=id.starts_with(L"14_");
        std::array<bool,901> playerErrors{};
        std::array<bool,181> mouseErrors{};
        std::vector<std::array<bool,1981>> hoverErrors(source.hovers.size());
        const int last=!source.hovers.empty()?2160:source.player?1080:360;
        // Keep one immutable output per integral height alive only until
        // all of its consumers finish. Width rounding is intentionally 16:9.
        scaler.heights(first,last,[&](const Frame& f){
            int h=f.h;
            if(source.player && h<=1080)
                playerErrors[h-first]=(foreground(f,f.rect()).reward==RewardPanel::Player)!=player;
            if(source.mouse && h<=360)mouseErrors[h-first]=!mouseAt(f);
            if(source.hovers.empty())return;
            auto blank=f.clone();
            fill8(blank,(coin?coin8:acquire8).pixels(f.rect()),coin?0xffaaa9aa:0xff433b37);
            const auto baseline=screen8(blank),hash=screen8(f);
            for(size_t i=0;i<source.hovers.size();++i){
                const auto& tier=source.hovers[i];
                UiObserver snapshot;
                UiChangeSet snapshotChange;
                snapshot.begin(blank,baseline,scaledRows8(tier.initial,original.rect(),f.rect()));
                bool early=(snapshotChange=snapshot.observe(f,hash,UiPhase::displayed)).stale;
                hoverErrors[i][h-first]=early || !(snapshotChange=snapshot.observe(f,hash,UiPhase::displayed)).stale ||
                    !snapshotChange.popupAppeared || !snapshot.coversArrival(scaledRows8(tier.rows,original.rect(),f.rect()));
            }
        });
        auto detail=[](const auto& errors){
            Str list;
            for(size_t i=0;i<errors.size();++i)if(errors[i])list+=L" "+std::to_wstring(i+first);
            return std::to_wstring(std::ranges::count(errors,true))+L"/"+std::to_wstring(errors.size())+list;
        };
        if(source.player)suite.testAt(*source.player,!std::ranges::contains(playerErrors,true),
            L"V8 P2-1 "+id+(player?L" missed ":L" false positive ")+detail(playerErrors));
        if(source.mouse)suite.testAt(*source.mouse,!std::ranges::contains(mouseErrors,true),
            L"V8 5s "+id+L" P2-2 full mouse sweep 181 heights x 13 endpoints");
        for(size_t i=0;i<source.hovers.size();++i){
            const auto& tier=source.hovers[i];
            const auto& errors=hoverErrors[i];
            auto label=L"V8 "+tier.model+L" R6 P2-3 "+(coin?L"coin ":L"acquire ");
            size_t slot=tier.slot;
            suite.testAt(slot++,!std::ranges::contains(errors,true),label+L"misses "+detail(errors));
            for(int h:{180,360,668,720,1080,2160})
                suite.testAt(slot++,!errors[h-first],label+std::to_wstring(MulDiv(h,16,9))+L"x"+std::to_wstring(h));
        }
    }
}
}
