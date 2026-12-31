#include "caption_detail.h"
#include "config.h"
#include "portable/simd.h"

namespace md {
namespace {
// Compare against the last *painted* colors so small steps accumulate,
// while a one-bit crossing of a quantization boundary stays quiet.
template<class Emit>
static void borders(const Frame& f,const Block& b,const EraseEnv& env,const RefreshLayer::Patch& patch,Emit emit){
    auto add=[&](int x,int y){
        if(x>=0 && y>=0 && x<f.w && y<f.h)emit(size_t(y)*f.w+x);
    };
    auto sample=[&](Rect box){
        if(!box.w || !box.h)return;
        for(int i=0;i<12;++i){
            int x=box.x+(2*i+1)*box.w/24;
            add(x,box.y-3);add(x,box.bottom()+2);
            for(int j:{1,4,7})add(x,box.y+j*box.h/8);
        }
        for(int i=0;i<6;++i){
            int y=box.y+(2*i+1)*box.h/12;
            add(box.x-3,y);add(box.right()+2,y);
        }
    };
    sample(env.caption(f,b,b.box));
    if(b.lines.size()>1)for(auto r:b.lines)sample(env.caption(f,b,r));
    for(auto r:b.ruby)sample(env.caption(f,b,r));
    for(auto& line:patch.lines)sample(line.box);
}
static void rememberSamples(const Frame& f,const Block& b,const EraseEnv& env,RefreshLayer::Patch& patch){
    auto& samples=patch.samples;
    samples.clear();
    if(b.noErase)return;
    size_t glyphCount=0;
    for(const auto& line:patch.lines)glyphCount+=line.glyphs.size();
    samples.reserve(glyphCount+72*(1+b.lines.size()+b.ruby.size()+patch.lines.size()));
    auto pixels=f.pixels();
    for(const auto& line:patch.lines)for(auto offset:line.glyphs)samples.push_back(pixels[offset]);
    borders(f,b,env,patch,[&](size_t offset){samples.push_back(pixels[offset]);});
}

static bool colorsChanged(const Frame& f,const Block& b,const EraseEnv& env,const RefreshLayer::Patch& patch){
    const auto& samples=patch.samples;
    size_t pos=0;
    auto pixels=f.pixels();
    size_t first=SIZE_MAX;
    std::array<unsigned,6> tint{};
    auto changed=[&](size_t offset,bool glyph){
        if(pos==samples.size())return true;
        auto color=pixels[offset],old=samples[pos++];
        if(color==old)return false;
        for(int k:{0,8,16}){
            int delta=int(color>>k&255)-int(old>>k&255);
            if(abs(delta)<=2)continue;
            if(abs(delta)>6){
                if((first!=SIZE_MAX && first!=offset) || (glyph && abs(luminance(old)-luminance(color))>45))return true;
                first=offset;
                continue;
            }
            // A subtle tint must move in the same direction across
            // separate areas. Sampling a noisy pixel twice adds no vote.
            int x=std::clamp((int(offset%f.w)-b.box.x)*4/std::max(1,b.box.w),0,3);
            int y=std::clamp((int(offset/f.w)-b.box.y)*3/std::max(1,b.box.h),0,2);
            auto& sites=tint[k/4+(delta>0)];
            sites|=1u<<(y*4+x);
            if(std::popcount(sites)>=4)return true;
        }
        return false;
    };
    // Preserve the original sample order and stop as soon as the threshold is met.
    for(const auto& line:patch.lines)for(auto offset:line.glyphs)
        if(changed(offset,true))return true;
    bool dirty=false;
    borders(f,b,env,patch,[&](size_t i){if(!dirty)dirty=changed(i,false);});
    return dirty || pos!=samples.size();
}
// The translated raster can be wider than the detector box and can wrap
// differently. Recover the actual nontransparent runs, including shadows,
// once after drawing. Divide small gaps between adjacent lines equally.
static void measureLines(RefreshLayer::Patch& patch,RasterView text,Rect erase,int ceiling){
    auto r=patch.layout;
    patch.bounds=patch.leading?united(erase,r):erase;
    patch.lines.clear();
    if(!r.w || !r.h)return;
    // DirectWrite shadows and glyph overhangs can extend outside a
    // layout box. Restrict clipped plates to their true drawing area.
    int overhang=patch.leading || patch.layout==erase?0:std::clamp(r.h/16,2,8);
    int x0=std::max(0,r.x-overhang),y0=std::max(0,r.y-overhang);
    int limit=ceiling?std::min(text.h,ceiling):text.h;
    r={x0,y0,std::min(text.w,r.right()+overhang)-x0,std::min(limit,r.bottom()+overhang)-y0};
    auto pixels=text.pixels();
    for(int y=r.y;y<r.bottom();++y){
        auto row=pixels.data()+size_t(y)*text.w;
        int left=r.right(),right=r.x;
        for(int x=r.x;x<r.right();++x)if(row[x]>>24){
            left=std::min(left,x);
            right=x+1;
        }
        if(right<=left)continue;
        Rect strip{left,y,right-left,1};
        if(!patch.lines.empty() && y<=patch.lines.back().box.bottom()+1)
            patch.lines.back().box=united(patch.lines.back().box,strip);
        else patch.lines.push_back({strip});
        auto& glyphs=patch.lines.back().glyphs;
        for(int x=left;x<right;++x)if((row[x]>>24)>=96)
            glyphs.push_back(uint32_t(size_t(y)*text.w+x));
    }
    for(size_t i=0;i<patch.lines.size();++i){
        auto& line=patch.lines[i].box;
        int pad=std::max(2,line.h/5);
        int x=std::max(r.x,line.x-pad);
        int y=std::max(r.y,line.y-pad);
        if(i)y=std::max(y,patch.lines[i-1].box.bottom());
        int bottom=std::min(r.bottom(),line.bottom()+pad);
        if(i+1<patch.lines.size())bottom=std::min(bottom,(line.bottom()+patch.lines[i+1].box.y)/2);
        line={x,y,std::min(r.right(),line.right()+pad)-x,bottom-y};
        patch.bounds=patch.bounds.w?united(patch.bounds,line):line;
    }
}


// Evaluate the visible background after erasure, not the source glyphs.
// Hysteresis is per rendered line. Only a material contrast loss warrants
// extra opacity, even if a low-opacity theme crosses a luma bucket.
static void protectText(OwnedFrame& dst,const Frame& src,RefreshLayer::Patch& patch,double opacity,int ceiling){
    int ink=luminance(patch.ink.color);
    bool light=ink>=145;
    auto px=src.pixels();
    for(auto& line:patch.lines){
        Rect r=line.box;
        auto gap=[&](size_t i){
            auto d=dst.data[i];
            int bg=luminance(d)+(luminance(px[i])*(255-int(d>>24))+127)/255;
            return light?ink-bg:bg-ink;
        };
        int threshold=line.protectedInk?75:55;
        line.protectedInk=std::ranges::any_of(line.glyphs,[&](uint32_t i){return gap(i)<threshold;});
        if(!line.protectedInk)continue;
        UINT32 tint=light?0x181922u:0xfffdf9u;
        int best=abs(ink-luminance(tint));
        int target=std::min(best-1,108+int(16*opacity));
        // A bright flank must not darken the already legible interior of
        // a card. Supply only the missing contrast at each covered pixel,
        // with a soft feathered apron outside the line box so edges blend.
        const int apron=std::clamp(r.h/8,3,6);
        int y0=std::max(0,r.y-apron),y1=std::min(src.h,r.bottom()+apron);
        if(ceiling)y1=std::min(y1,ceiling);
        int x0=std::max(0,r.x-apron),x1=std::min(src.w,r.right()+apron);
        // Every write must be covered by the component and its damage.
        x0=std::max(x0,patch.bounds.x);x1=std::min(x1,patch.bounds.right());
        y0=std::max(y0,patch.bounds.y);y1=std::min(y1,patch.bounds.bottom());
        if(patch.leading){
            // Keep contrast protection inside the same obstacle-safe clip
            // as the text, including when the backdrop changes later.
            x0=std::max(x0,patch.layout.x);x1=std::min(x1,patch.layout.right());
            y0=std::max(y0,patch.layout.y);y1=std::min(y1,patch.layout.bottom());
        }
        for(int y=y0;y<y1;++y)for(int x=x0;x<x1;++x){
            size_t i=size_t(y)*src.w+x;
            int contrast=gap(i);
            if(contrast>=target)continue;
            int alpha=(255*(target-contrast)+best-contrast-1)/(best-contrast);
            int dx=x<r.x?r.x-x:(x>=r.right()?x-r.right()+1:0);
            int dy=y<r.y?r.y-y:(y>=r.bottom()?y-r.bottom()+1:0);
            if(dx || dy){
                double t=std::max(0.,1.-std::sqrt(double(dx*dx+dy*dy))/(apron+1));
                alpha=int(std::round(alpha*t*t*(3.-2.*t)));
                if(alpha<=0)continue;
            }
            auto& d=dst.data[i];
            UINT32 value=(alpha+((d>>24)*(255-alpha)+127)/255)<<24;
            for(int k:{0,8,16})value|=(((tint>>k&255)*alpha+(d>>k&255)*(255-alpha)+127)/255)<<k;
            d=value;
        }
    }
}

}

void compositeOverRect(OwnedFrame& dst,RasterView over,Rect r){
    int x0=std::max(0,r.x),y0=std::max(0,r.y);
    int x1=std::min({dst.w,over.w,r.right()}),y1=std::min({dst.h,over.h,r.bottom()});
    if(x1<=x0 || y1<=y0)return;
    auto pixels=over.pixels();
    for(int y=y0;y<y1;++y){
        auto* dRow=dst.data.data()+size_t(y)*dst.w;
        const auto* sRow=pixels.data()+size_t(y)*over.w;
        int x=x0;
#ifdef MADODRA_SSE2
        for(;x<=x1-4;x+=4){
            auto src=simd::load(sRow+x);
            auto alpha=_mm_srli_epi32(src,24);
            auto clear=_mm_cmpeq_epi32(alpha,_mm_setzero_si128());
            if(_mm_movemask_epi8(clear)==0xffff)continue;
            auto inv=_mm_sub_epi32(_mm_set1_epi32(255),alpha);
            if(_mm_movemask_epi8(_mm_cmpeq_epi32(inv,_mm_setzero_si128()))!=0xffff){
                // Even noncanonical transparent pixels must leave dst untouched.
                auto under=simd::scalePixels(simd::load(dRow+x),inv);
                src=_mm_adds_epu8(_mm_andnot_si128(clear,src),under);
            }
            simd::store(dRow+x,src);
        }
#endif
        for(;x<x1;++x){
            UINT32 s=sRow[x];
            UINT32 sa=s>>24;
            if(!sa)continue;
            if(sa==255){dRow[x]=s;continue;}
            UINT32 d=dRow[x];
            UINT32 inv=255u-sa;
            UINT32 oa=sa+((d>>24)*inv+127u)/255u;
            UINT32 out=std::min(255u,oa)<<24;
            for(int c:{0,8,16}){
                UINT32 sc=(s>>c)&255u,dc=(d>>c)&255u;
                out|=std::min(255u,sc+(dc*inv+127u)/255u)<<c;
            }
            dRow[x]=out;
        }
    }
}

OwnedFrame RefreshLayer::copyText()const{
    const auto source=text();
    const auto pixels=source.pixels();
    if(pixels.empty())return {};
    OwnedFrame owned;
    owned.w=source.w;
    owned.h=source.h;
    owned.data.assign(pixels.begin(),pixels.end());
    return owned;
}

// Use the same post-erasure, pre-composite contrast decision on the first
// presentation as on every subsequent refresh, including static previews.
bool composeCaptions(OwnedFrame& dst,const Frame& src,const Blocks& blocks,const Config& cfg,Rect view,
                            RefreshLayer& cache,bool retain,std::span<const Block> obstacles){
    auto env=makeEraseEnv(src,view);
    std::vector<CaptionInk> inks(blocks.size());
    cache.patches.resize(blocks.size());
    for(size_t i=0;i<blocks.size();++i){
        if(!eraseBlock(dst,src,blocks[i],blocks,cfg,env,inks[i]))return false;
        cache.patches[i].ink=inks[i];
    }
    releaseReconstructionScratch();
    struct InitialRead {
        TextRaster& text;
        ~InitialRead(){text.endInitialRead();}
    } initial{cache.textLayer};
    if(!drawTextBlocks(cache.textLayer,src,blocks,cfg,env,inks,cache.patches,obstacles))return false;
    const auto text=cache.text();
    for(size_t i=0;i<blocks.size();++i){
        auto& patch=cache.patches[i];
        measureLines(patch,text,env.dirtyBounds(src,blocks[i],cfg),blocks[i].eraseBottom);
        if(retain)rememberSamples(src,blocks[i],env,patch);
        protectText(dst,src,patch,cfg.opacity,blocks[i].eraseBottom);
    }
    compositeOverRect(dst,text,dst.rect());
    return true;
}

bool draw(OwnedFrame& dst,const Frame& src,const Blocks& blocks,const Config& cfg,Rect view,std::span<const Block> obstacles){
    if(blocks.empty())return true;
    if(!view.w)view=viewport(src.w,src.h);
    RefreshLayer temporary;
    return composeCaptions(dst,src,blocks,cfg,view,temporary,false,obstacles);
}

bool drawCached(RefreshLayer& cache,const Frame& src,const Blocks& blocks,const Config& cfg,Rect view,
                std::span<const Block> obstacles){
    cache.clear();
    if(blocks.empty())return true;
    if(!view.w)view=viewport(src.w,src.h);
    cache.composite=std::make_shared<RefreshLayer::Surface>(src.w,src.h);
    if(!composeCaptions(cache.composite->pixels,src,blocks,cfg,view,cache,true,obstacles))return false;
    cache.blocks=blocks;
    cache.cfg=cfg;
    cache.view=view;
    cache.lastAttempt=cache.lastRefresh=Clock::now();
    cache.valid=true;
    return true;
}

bool refreshBackground(RefreshLayer& cache,const Frame& src,Clock::time_point now,Clock::time_point deadline,
                       PaintAdmission admission)try{
    if(!cache.writable() || cache.cfg.bgRefresh<=0 || cache.blocks.empty())return false;
    auto& dst=cache.composite->pixels;
    if(dst.w!=src.w || dst.h!=src.h)return false;
    if(now-cache.lastRefresh<refreshInterval(cache.cfg.bgRefresh))return false;
    auto began=Clock::now();
    const bool live=deadline!=Clock::time_point::max();
    const auto reserve=paintReserve(src.w,src.h);
    if(live && admission==PaintAdmission::CheckDeadline && began+reserve>=deadline)return false;
    cache.lastAttempt=now;
    auto env=makeEraseEnv(src,cache.view);
    const size_t n=cache.blocks.size();
    auto& [current,bounds,layouts,dirty,included]=cache.work;
    current.resize(n);
    bounds.resize(n);
    layouts.resize(n);
    dirty.assign(n,false);
    included.resize(n);
    for(size_t i=0;i<n;++i){
        const auto& b=cache.blocks[i];
        if(b.noErase)continue;
        const auto& old=cache.patches[i];
        current[i]=env.dirtyBounds(src,b,cache.cfg);
        // Stage proposed layouts separately. A deferred component keeps its
        // original raster, layout and dirty baseline until it is painted.
        layouts[i]=old.layout;
        if(old.leading){
            layouts[i]=leadingLayout(src,cache.view,b,*old.leading);
            current[i]=united(current[i],layouts[i]);
        }else if(b.kind==BlockKind::Speaker)layouts[i]=current[i];
        else for(auto& line:old.lines)current[i]=current[i].w?united(current[i],line.box):line.box;
        bounds[i]=united(old.bounds,current[i]);
        dirty[i]=layouts[i]!=old.layout || current[i]!=old.bounds || colorsChanged(src,b,env,old);
    }
    // A refit can clear pixels owned by another caption. Replay the shared
    // raster in draw order once per pass if a refit overlaps a sibling, then
    // copy only committed regions so deferred components keep their baseline.
    TextRaster replay;
    auto refit=[&](size_t index){
        auto& patch=cache.patches[index];
        const auto change=united(patch.layout,layouts[index]);
        bool shared=false;
        for(size_t j=0;j<n && !shared;++j){
            if(j==index)continue;
            // noErase panels have no erasure bounds. Include their stroke
            // and ordinary captions' glyph overhangs in the overlap test.
            auto other=cache.blocks[j].noErase?cache.blocks[j].box:united(cache.patches[j].layout,layouts[j]);
            constexpr int fringe=8;
            shared=other.x-fringe<change.right() && other.right()+fringe>change.x &&
                   other.y-fringe<change.bottom() && other.bottom()+fringe>change.y;
        }
        if(!shared){
            refitCaption(cache.textLayer,patch,layouts[index],cache.blocks[index],cache.cfg);
            return;
        }
        if(replay.view().pixels().empty()){
            std::vector<CaptionInk> inks(n);
            std::vector<RefreshLayer::Patch> planned(n);
            for(size_t j=0;j<n;++j){
                inks[j]=cache.patches[j].ink;
                planned[j].layout=layouts[j];
                planned[j].leading=cache.patches[j].leading;
            }
            require(drawTextBlocks(replay,src,cache.blocks,cache.cfg,env,inks,planned),"Caption replay failed");
        }
        const auto from=replay.view().pixels();
        auto to=cache.textLayer.writable();
        for(int y=change.y;y<change.bottom();++y){
            auto offset=size_t(y)*src.w+change.x;
            std::copy_n(from.data()+offset,change.w,to.data()+offset);
        }
        patch.layout=layouts[index];
    };
    // Update an entire connected component atomically. Never blend a
    // shared edge twice, and never advance an unpainted patch's baseline.
    const size_t start=cache.cursor;
    const auto until=Clock::now()+cache.budget;
    // Extra groups also need time for overlap planning and publication.
    // Never spend the preparation extension on a second UHD group.
    const auto extraHeadroom=reserve>refreshBudget?reserve+refreshBudget:reserve;
    bool painted=false;
    for(size_t step=0;step<n;++step){
        auto index=(start+step)%n;
        if(!dirty[index])continue;
        // A connected group cannot yield once the first pixel is cleared.
        if(live && painted && (Clock::now()>=until || Clock::now()+extraHeadroom>=deadline)){
            cache.cursor=index; // next unpainted component, not the next member of a large group
            break;
        }
        Rect area=bounds[index];
        std::fill(included.begin(),included.end(),false);
        for(size_t i=0;i<n;){
            auto r=bounds[i];
            if(!included[i] && r.w && r.x<area.right() && r.right()>area.x &&
               r.y<area.bottom() && r.bottom()>area.y){
                included[i]=true;
                area=united(area,r);
                i=0;
            }else ++i;
        }
        // Unpublished updates and exceptions must not bridge revisions.
        if(!painted)cache.damage=Damage{0,cache.damage.revision};
        cache.damage.add(area);
        for(int y=area.y;y<area.bottom();++y)
            std::fill_n(dst.data.data()+size_t(y)*dst.w+area.x,area.w,0u);
        // Measure overlapping lines only after every new glyph is in place.
        bool refitted=false;
        for(size_t i=0;i<n;++i)if(included[i] && cache.patches[i].layout!=layouts[i]){
            refit(i);
            refitted=true;
        }
        for(size_t i=0;i<n;++i)if(included[i]){
            auto& patch=cache.patches[i];
            CaptionInk ignored;
            if(!eraseBlock(dst,src,cache.blocks[i],cache.blocks,cache.cfg,env,ignored,&patch.ink,false)){
                cache.clear();
                return false;
            }
            if(refitted)measureLines(patch,cache.text(),env.dirtyBounds(src,cache.blocks[i],cache.cfg),cache.blocks[i].eraseBottom);
            else patch.bounds=current[i];
            rememberSamples(src,cache.blocks[i],env,patch);
            dirty[i]=false;
        }
        for(size_t i=0;i<n;++i)if(included[i])
            protectText(dst,src,cache.patches[i],cache.cfg.opacity,cache.blocks[i].eraseBottom);
        compositeOverRect(dst,cache.text(),area);
        painted=true;
    }
    // The deadline, per-pass budget and rotating cursor already bound work.
    // An expensive component must not delay unrelated footer patches.
    if(painted)cache.lastRefresh=now;
    return painted;
}catch(...){
    // Refitting may have changed both the text raster and composite.
    cache.clear();
    throw;
}
}
