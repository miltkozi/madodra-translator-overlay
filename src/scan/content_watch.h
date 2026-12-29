#pragma once
#include "scene_router.h"

namespace md {
// The first settled increase requests OCR. If publication still lacks the
// body, retain that rejected signature and allow one material improvement.
class ContentWatch {
    enum class Stage { Watching, Requested, Recovery, FinalRequest, Spent };
    struct Evidence {
        int added=0,held=0,structured=0;
        int stability()const{return added?100*held/added:0;}
        bool improves(const Evidence& rejected,bool scrolling)const{
            // An equally strong pattern moving to another location has
            // not gained text. A scrolling description can instead settle
            // with fewer characters than the rejected transition frame.
            return held>rejected.held+rejected.held/8 ||
                   structured>rejected.structured+rejected.structured/8 ||
                   (scrolling && stability()>=95 && stability()>=rejected.stability()+10);
        }
    };
    struct Probe {
        enum class Ink { Text, Outlined };
        Rect region;
        Ink ink;
        Frame::Hash baseline{},previous{};
        Evidence rejected{};
        int maxCovered=0;
        Clock::time_point since{};
        Stage stage=Stage::Watching;
        int minimum()const{
            // Below 320 physical pixels across the description, neighbouring
            // cells increasingly share the same outline samples.
            return ink==Ink::Outlined ? std::clamp(scaledInt(region.w,64,320),24,64) : 24;
        }
        Frame::Hash read(const Frame& f)const{
            // Gacha lettering has dark edges even over white video.
            // Reuse the outline sampler to reject broad promo flares.
            return f.hash(region,true,true,false,ink==Ink::Outlined);
        }
    };
    std::optional<Probe> probe;
public:
    bool triggered()const{
        return probe && (probe->stage==Stage::Requested || probe->stage==Stage::FinalRequest);
    }
    void seed(const Frame& f,Rect view,const Blocks& rows,bool modalGuides,bool banner,const ContentWatch* prior=nullptr){
        probe.reset();
        if(!supportedView(view.w,view.h))return;
        Rect region{};
        if(modalGuides)region=hudBox(view,2120,305,3590,1690);
        else if(banner)region=hudBox(view,2170,580,3400,745);
        else if(std::ranges::count_if(rows,[](const Block& b){return b.leading;})>=3 &&
                std::ranges::none_of(rows,[&](const Block& b){return b.ja==L"次へ" && !guideRow(b.box,view);}))
            region=hudBox(view,2750,1840,2970,1990);
        if(!region.w)return;
        auto& p=probe.emplace(region,banner?Probe::Ink::Outlined:Probe::Ink::Text);
        p.baseline=p.read(f);
        auto mask=[&](Rect line){
            if(line.right()<=region.x || line.x>=region.right() || line.bottom()<=region.y || line.y>=region.bottom())return;
            for(int j=0;j<24;++j){
                int y=region.y+(2*j+1)*region.h/48;
                if(y<line.y || y>=line.bottom())continue;
                for(int i=0;i<96;++i){
                    int x=region.x+(2*i+1)*region.w/192;
                    if(x>=line.x && x<line.right())p.baseline[j*96+i]=255;
                }
            }
        };
        if(banner)for(const auto& b:rows){
            if(b.lines.empty())mask(b.box);
            else for(auto line:b.lines)mask(line);
        }
        p.maxCovered=int(std::ranges::count(p.baseline,255));
        if(!prior || !prior->probe)return;
        const auto& old=*prior->probe;
        if(old.region!=region || old.ink!=p.ink)return;
        // 255 marks covered cells (the sampler peaks at 240). OCR spelling
        // outside the surface cannot renew its budget. A strip already
        // recovered on this page cannot earn credit a second time.
        bool progress=p.maxCovered>=old.maxCovered+2*96;
        p.maxCovered=std::max(p.maxCovered,old.maxCovered);
        if(progress || old.stage==Stage::Watching)return;
        if(old.stage==Stage::FinalRequest || old.stage==Stage::Spent){
            p.stage=Stage::Spent;
            return;
        }
        p.stage=Stage::Recovery;
        p.rejected=old.rejected;
        const auto& rejected=old.stage==Stage::Requested?old.previous:old.baseline;
        for(size_t i=0;i<p.baseline.size();++i)
            if(p.baseline[i]!=255 && old.baseline[i]!=255)p.baseline[i]=rejected[i];
    }
    bool settled(const Frame& f,Clock::time_point now){
        if(!probe || triggered() || probe->stage==Stage::Spent)return false;
        auto& p=*probe;
        auto ink=p.read(f);
        Evidence current;
        for(size_t i=0;i<ink.size();++i){
            const int increase=int(ink[i])-p.baseline[i];
            if(increase<60)continue;
            ++current.added;
            if(p.previous[i]<p.baseline[i]+60 || abs(int(ink[i])-p.previous[i])>60)continue;
            ++current.held;
            // Each of four subsamples contributes at most 60. A second
            // attempt requires some multi-sample ink, not just moving dots.
            current.structured+=increase>60 && p.previous[i]>p.baseline[i]+60;
        }
        const bool retry=p.stage==Stage::Recovery;
        // Every insufficient pair advances the reference, including a
        // weaker frame followed by a clearer version of the same text.
        if(current.held<p.minimum() || current.stability()<75 || now<p.since ||
           (retry && (current.structured*4<p.minimum() ||
                      !current.improves(p.rejected,p.ink==Probe::Ink::Outlined)))){
            p.previous=ink;
            p.since=now;
            return false;
        }
        // Compare to the start of the stable interval. Duplicate captures
        // of a 30 fps transition at 25 ms must not spend an OCR opportunity.
        if(now-p.since<90ms)return false;
        p.previous=ink;
        if(!retry)p.rejected=current;
        p.stage=retry?Stage::FinalRequest:Stage::Requested;
        return true;
    }
};
static_assert(std::is_trivially_copyable_v<ContentWatch>);
}
