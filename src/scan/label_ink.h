#pragma once
#include "frame.h"

namespace md {
// Signed edges with local variation on the other axis exclude continuous
// rules. Keep a spatial distribution so intact prefixes cannot hide a
// missing end of a line.
struct LabelInk {
    static constexpr int minimumBandEdges=6;
    struct Count { int total=0,kept=0; };
    Count axis[2]{};
    std::array<Count,6> bands{};

    template<class Samples>
    static LabelInk compare(const Samples& before,const Samples& after){
        LabelInk ink;
        auto changes=[&](size_t i,size_t step,size_t span){
            auto pos=i/step%span;
            return (pos && abs(int(before[i])-before[i-step])>=48) ||
                   (pos+1<span && abs(int(before[i])-before[i+step])>=48);
        };
        auto edge=[&](size_t i,size_t j,int direction){
            int a=int(before[i])-before[j];
            if(abs(a)<64)return;
            const size_t step=direction?1:48,span=direction?48:12;
            if(!changes(i,step,span) && !changes(j,step,span))return;
            int b=int(after[i])-after[j];
            int kept=(a>0?b:-b)>=std::max(32,abs(a)/3);
            auto& axis=ink.axis[direction];
            auto& band=ink.bands[i%48/8];
            ++axis.total;
            ++band.total;
            axis.kept+=kept;
            band.kept+=kept;
        };
        for(size_t i=0;i<before.size();++i){
            if(i%48)edge(i,i-1,0);
            if(i>=48)edge(i,i-48,1);
        }
        return ink;
    }
    bool lostBand()const{
        for(size_t i=0;i<bands.size();++i){
            auto c=bands[i];
            // A moving highlight can wash out the middle of a heading.
            // At either end even a partial loss can truncate the word.
            if(c.total>=minimumBandEdges && c.kept*((i==0 || i+1==bands.size())?2:3)<c.total)return true;
        }
        return false;
    }
    bool stationary()const{
        for(auto c:axis)if(c.total<8 || c.kept*100<c.total*78)return false;
        return !lostBand() && std::ranges::count_if(bands,[](Count c){return c.kept>=2;})>=4;
    }
    // To overrule a failed core comparison, one common displacement must
    // explain the entire plate. Sparse or empty bands cannot certify it.
    bool wholePlate()const{
        return stationary() && std::ranges::all_of(bands,[](Count c){
            return c.kept>=minimumBandEdges && 2*c.kept>=c.total;
        });
    }
    bool vanished()const{
        for(auto c:axis)if(c.total<8 || c.kept*100>=c.total*30)return false;
        return true;
    }
    bool lost()const{return vanished() || lostBand();}

    // Estimate the local backdrop from the lower quartile. The top of the
    // range follows the stroke brightness after client-area downsampling.
    struct BandLight {
        int background,peak;
        int core(int minimum)const{return background+std::max(minimum,(peak-background)/3);}
    };
    static BandLight light(const auto& samples,size_t left){
        std::array<uint8_t,8*12> values;
        for(size_t row=0;row<12;++row)
            std::copy_n(samples.begin()+row*48+left,8,values.begin()+row*8);
        auto low=values.begin()+values.size()/4;
        std::nth_element(values.begin(),low,values.end());
        return {*low,*std::max_element(low,values.end())};
    }

    // Compare the original bright stroke positions, not the brightest
    // pixels of each new frame. For white lettering with fractional pixel
    // coverage, contrast scales with the distance from backdrop to white.
    static std::optional<bool> registeredCores(const auto& before,const auto& after){
        Count total;
        for(size_t left=0;left<48;left+=8){
            auto source=light(before,left);
            auto live=light(after,left);
            int threshold=source.core(12);
            if(source.peak<threshold)return std::nullopt;
            Count hits;
            unsigned rows=0,cols=0;
            for(size_t y=0;y<12;++y)for(size_t x=0;x<8;++x){
                auto i=y*48+left+x;
                if(before[i]<threshold)continue;
                ++hits.total;
                int expected=(before[i]-source.background)*(255-live.background)/(255-source.background);
                if(after[i]-live.background<std::max(2,expected/2))continue;
                ++hits.kept;
                rows|=1u<<y;
                cols|=1u<<x;
            }
            // An uninformative original falls back to the ordinary edge
            // test. An informative original with a missing band must veto
            // repaint even if it had few full-contrast edges.
            if(hits.total<3)return std::nullopt;
            // Do not let the other five bands explain away a lost suffix,
            // or let a single vertical highlight stand in for a letter.
            if(hits.kept<3 || hits.kept*2<hits.total || std::popcount(rows)<2 || std::popcount(cols)<2)return false;
            total.total+=hits.total;
            total.kept+=hits.kept;
        }
        return total.kept*4>=total.total*3;
    }

    // Flash compression can reduce an original glyph edge to a few levels.
    // Match its bright endpoint at the original coordinate. Several edges
    // around one isolated highlight still count as a single sample.
    static bool recoveredStrokes(const auto& before,const auto& after,int height){
        const int contrast=std::clamp(4*height,32,64);
        const int core=std::clamp(56+10*height,120,200);
        for(size_t left=0;left<48;left+=8){
            int threshold=light(before,left).core(4);
            int horizontal=0,vertical=0,peak=0;
            unsigned rows=0,cols=0;
            for(size_t y=0;y<12;++y)for(size_t x=0;x<8;++x){
                size_t i=y*48+left+x;
                if(before[i]<threshold)continue;
                auto edge=[&](size_t j){
                    return before[i]-before[j]>=4 && after[i]-after[j]>=contrast;
                };
                bool h=(x && edge(i-1)) || (x<7 && edge(i+1));
                bool v=(y && edge(i-48)) || (y<11 && edge(i+48));
                if(!h && !v)continue;
                horizontal+=h;
                vertical+=v;
                rows|=1u<<y;
                cols|=1u<<x;
                peak=std::max(peak,int(after[i]));
            }
            // Area filtering on small clients leaves few pure white cores.
            // Require distributed stroke positions even with a single core.
            if(horizontal<2 || vertical<2 || peak<core || std::popcount(rows)<3 || std::popcount(cols)<3)return false;
        }
        return true;
    }
};
static_assert(std::is_trivially_copyable_v<LabelInk>);
}
