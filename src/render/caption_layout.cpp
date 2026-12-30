#include "caption_detail.h"
#include "config.h"

namespace md {
bool drawCaption(Canvas& c,Rect r,const Block& b,const Config& cfg,int height,float em,UINT32 ink,TextStyle style){
    bool ok=true;
    if(cfg.original && b.kind<BlockKind::Choice && r.h>=8){
        int top=std::max(3,r.h/3);
        ok=c.text({r.x,r.y,r.w,top},b.ja,L"Yu Gothic UI",std::max(2.5f,height*.63f),
                  (ink&0xffffff)|0xd0000000,style);
        r.y+=top;r.h-=top;
    }
    return c.text(r,b.ko,cfg.font,em,ink,style) && ok;
}

namespace {
Rect paddedCaption(Rect r,const Frame& src,int height,int verticalLimit=INT_MAX){
    const int dx=std::max(2,height/4),dy=std::min(dx,verticalLimit);
    // Clamping the origin leaves both margins in the total extent.
    r.x=std::max(0,r.x-dx);
    r.y=std::max(0,r.y-dy);
    r.w=std::min(src.w-r.x,r.w+2*dx);
    r.h=std::min(src.h-r.y,r.h+2*dy);
    return r;
}

std::optional<RefreshLayer::LeadingLayout> leadingLimits(Canvas& canvas,Rect r,const Block& block,
        std::span<const Block> obstacles,const Frame& src,const EraseEnv& env,bool banner,const Str& font,float em){
    // DirectWrite's unwrapped layout width is the widest explicit line.
    const int width=int(std::ceil(canvas.textWidth(block.ko,font,em)));
    if(width<=r.w)return {};
    const int pad=std::clamp(int(em/8),3,8);
    const int edge=std::min(src.w,env.view.right());
    const int start=block.box.right();
    if(start<=0 || start>edge || r.y<0 || r.bottom()>src.h)return {};
    const int growth=std::min({r.w,env.view.w/6,int(std::ceil(4*em))});
    int end=std::min({edge,r.x+width+pad,r.right()+growth});
    for(const auto& other:obstacles){
        // The progress list contains copies. Compare geometry, not addresses.
        if(other.box.right()<=start)continue;
        auto a=env.caption(src,other,other.box);
        if(banner && other.kind==BlockKind::Ui && inside(a,bannerBody.pixels(env.view)))
            a=bannerBody.pixels(env.view);
        else if(!other.noErase && other.kind!=BlockKind::Speaker && !env.tight(other,a)){
            // Pending labels have no sampled vertical limit yet.
            a=paddedCaption(a,src,other.lines.empty()?a.h:other.lines.front().h);
        }
        if(a.bottom()<=r.y || a.y>=r.bottom())continue;
        const int left=other.leading?other.box.x:a.x;
        // A wider title can overlap by a pixel. Only a sibling starting
        // to our right on the same row can shorten a ragged paragraph.
        const bool sameRow=other.box.y<block.box.bottom() && other.box.bottom()>block.box.y;
        end=std::min(end,sameRow && left>r.x?left-pad:std::max(start,left-pad));
    }
    return RefreshLayer::LeadingLayout{r,std::max(r.x+2,end),pad,em};
}
}

Rect leadingLayout(const Frame& src,Rect view,const Block& block,const RefreshLayer::LeadingLayout& limits){
    auto r=limits.base;
    const int start=block.box.right(),pad=limits.pad;
    const int edge=std::min(src.w,view.right());
    int end=limits.rightLimit;
    // Inspect every column, including the usual text margin. Local edges
    // catch single-pixel rules and colored icons; the longer comparison
    // stops gradual transitions into another card but allows soft gradients.
    auto pixels=src.pixels();
    auto contrast=[](uint32_t a,uint32_t b,int threshold){
        for(int shift:{0,8,16})
            if(std::abs(int((a>>shift)&255)-int((b>>shift)&255))>threshold)return true;
        return false;
    };
    const int scanEnd=std::min(edge,end+pad);
    for(int x=start;x<scanEnd;++x){
        bool blocked=false;
        for(int y=r.y;y<r.bottom();++y){
            const auto row=pixels.data()+size_t(y)*src.w;
            auto p=row[x];
            if(contrast(p,row[x-1],20) || contrast(p,row[std::max(start,x-4)],28) ||
               contrast(p,row[start],44) || (y>r.y && contrast(p,pixels[size_t(y-1)*src.w+x],20))){
                blocked=true;
                break;
            }
        }
        if(blocked){end=std::min(end,x-pad);break;}
    }
    r.w=std::max(2,end-r.x);
    return r;
}

bool drawTextBlocks(TextRaster& dst,const Frame& src,const Blocks& blocks,const Config& cfg,const EraseEnv& env,
                    const std::vector<CaptionInk>& inks,std::span<RefreshLayer::Patch> patches,
                    std::span<const Block> obstacles){
    if(obstacles.empty())obstacles=blocks;
    Canvas c(dst,src.w,src.h);bool ok=true;size_t i=0;
    bool banner=gachaMenu(src,env.view);
    Rect view=env.view;
    for(auto& b:blocks){
        auto r=env.caption(src,b,b.box);
        int height=b.lines.empty()?r.h:b.lines.front().h;
        bool guide=b.kind==BlockKind::Ui && guideRow(r,view);
        if(guide)height=std::min(height,std::max(8,view.h/42));
        bool clipped=env.tight(b,r) || b.kind==BlockKind::Speaker;
        bool description=banner && b.kind==BlockKind::Ui && inside(r,bannerBody.pixels(view));
        auto& patch=patches[i];
        const auto& sampled=inks[i++];
        if(patch.leading){
            // Replay the staged geometry exactly. The original detection
            // list can include pending labels absent from this paint list.
            c.clip(patch.layout);
            ok&=drawCaption(c,patch.layout,b,cfg,height,patch.leading->em,sampled.color,TextStyle::Leading);
            c.unclip();
            continue;
        }
        if(b.noErase){
            // Measure the selected font, including the star and any Latin suffix.
            float em=float(r.h*cfg.scale*.58);
            int width=std::min(r.w,int(std::ceil(c.textWidth(b.ko,cfg.font,em)))+r.h);
            r.x+=(r.w-width)/2;r.w=width;
            c.panel(r,0x9e141624,0x44f2e0a8,float(std::max(6,r.h/3)));
            ok&=c.text(r,b.ko,cfg.font,em,sampled.color,TextStyle::SingleLine);
            continue;
        }
        bool centeredNarration=b.kind==BlockKind::Dialogue && !cfg.subtitles && b.narration;
        if(b.kind==BlockKind::Dialogue){
            auto zone=centeredNarration ? narrationBand.pixels(view) : cfg.regions[1].pixels(view);
            r.x=zone.x;r.w=zone.w;
            int wanted=std::min(zone.h,std::max(r.h+height/2,int(b.lines.size())*height*3/2));
            if(cfg.original || (!b.ja.empty() && b.ko.size()>b.ja.size()*13/10))wanted=zone.h;
            r.y=std::clamp(r.y+(r.h-wanted)/2,zone.y,zone.bottom()-wanted);r.h=wanted;
        }else if(description){
            auto band=bannerBody.pixels(view);
            r.x=band.x;r.w=band.w;
        }else if(!clipped){
            r=paddedCaption(r,src,height,sampled.margin);
        }
        // Limit the actual DirectWrite clip as well as the layout metrics.
        // Shadows may otherwise spill past a fitted baseline onto the track.
        if(b.eraseBottom){
            r.h=std::min(r.h,b.eraseBottom-r.y);
            if(r.h<2)continue;
            height=std::min(height,r.h);
            clipped=true;
        }
        auto ink=sampled.color;
        bool bounded=b.kind==BlockKind::Dialogue && !cfg.subtitles;
        if(bounded)c.clip({0,0,src.w,env.strip});
        if(clipped)c.clip(r);
        auto style=captionStyle(b,src,view,cfg,banner);
        if(guide && b.kind==BlockKind::Ui && b.ja.size()<=4)style=TextStyle::SingleLine;
        const double ratio=b.kind==BlockKind::Speaker ? .80 : b.kind==BlockKind::Dialogue ? .93 :
                           b.battleBanner ? .76 : 1.07;
        double em=height*cfg.scale*ratio;
        if(b.inkHeight)em=std::min(em,b.inkHeight*cfg.scale*1.10);
        bool resultGold=ink==0xfff2e0a8 && b.kind==BlockKind::Ui && b.lines.size()<=1 &&
                        b.box.x>=view.x+view.w/2 && b.box.h*100<=view.h*6;
        if(b.leading){
            style=TextStyle::Leading;
            r.w=r.right()-b.box.x;
            r.x=b.box.x;
        }
        if(sampled.span && (sampled.margin!=INT_MAX || resultGold))
            em=std::min(em,sampled.span*cfg.scale*(ink==0xfff2e0a8?1.10:1.0));
        if(b.kind==BlockKind::Ui && b.lines.size()>1 && b.ko.contains(L'\n') && style==TextStyle::Leading &&
           !clipped && !description && !b.noErase){
            patch.leading=leadingLimits(c,r,b,obstacles,src,env,banner,cfg.font,float(em));
            if(patch.leading){
                r=leadingLayout(src,view,b,*patch.leading);
                c.clip(r);
            }
        }
        patch.layout=r;
        // Preserve original vertical line spacing on centered multi-line narration.
        bool spacedNarration=false;
        if(centeredNarration && !cfg.original && b.lines.size()>=2 && b.ko.contains(L'\n')){
            std::vector<Str> koLines;
            for(size_t pos=0;pos<=b.ko.size();){
                auto nl=b.ko.find(L'\n',pos);
                auto seg=trim(b.ko.substr(pos,nl==Str::npos?Str::npos:nl-pos));
                if(!seg.empty())koLines.push_back(std::move(seg));
                if(nl==Str::npos)break;
                pos=nl+1;
            }
            if(koLines.size()==b.lines.size()){
                int pitch=INT_MAX;
                auto centerY=[](Rect line){return line.y+line.h/2;};
                for(size_t k=1;k<b.lines.size();++k)
                    pitch=std::min(pitch,centerY(b.lines[k])-centerY(b.lines[k-1]));
                if(pitch>=height*1.25){
                    spacedNarration=true;
                    int slotH=std::max(2,pitch-2);
                    auto zone=narrationBand.pixels(view);
                    for(size_t k=0;k<koLines.size();++k){
                        int cy=centerY(b.lines[k]);
                        int y0=std::clamp(cy-slotH/2,0,std::max(0,env.strip-slotH));
                        int h0=std::min(slotH,std::max(2,env.strip-y0));
                        Rect line{zone.x,y0,zone.w,h0};
                        patches[i-1].layout=united(patches[i-1].layout,line);
                        ok&=c.text(line,koLines[k],cfg.font,float(em),ink,TextStyle::Centered);
                    }
                }
            }
        }
        if(!spacedNarration)ok&=drawCaption(c,r,b,cfg,height,float(em),ink,style);
        if(clipped || bounded || patch.leading)c.unclip();
    }
    c.finish();return ok;
}
void refitCaption(TextRaster& text,RefreshLayer::Patch& patch,Rect plate,const Block& b,const Config& cfg){
    auto pixels=text.writable();
    int stride=text.view().w;
    auto old=patch.layout;
    for(int y=old.y;y<old.bottom();++y)
        std::fill_n(pixels.data()+size_t(y)*stride+old.x,old.w,0u);
    patch.layout=plate;
    if(!plate.w || !plate.h)return;
    OwnedFrame local(plate.w,plate.h);
    Canvas c(local,Canvas::Base::SpeakerPlate);
    int height=b.lines.empty()?plate.h:b.lines.front().h;
    const float em=patch.leading?patch.leading->em:float(height*cfg.scale*.80);
    const auto style=patch.leading?TextStyle::Leading:TextStyle::Speaker;
    require(drawCaption(c,local.rect(),b,cfg,height,em,patch.ink.color,style),"Caption refit failed");
    c.finish();
    for(int y=0;y<plate.h;++y)
        std::copy_n(local.data.data()+size_t(y)*plate.w,plate.w,pixels.data()+size_t(y+plate.y)*stride+plate.x);
}
}
