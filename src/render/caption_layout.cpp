#include "caption_detail.h"

namespace md {
bool drawCaption(Canvas& c,Rect r,const Block& b,const Config& cfg,int height,float em,UINT32 ink,TextStyle style){
    bool ok=true;
    if(cfg.original && b.kind<2 && r.h>=8){
        int top=std::max(3,r.h/3);
        ok=c.text({r.x,r.y,r.w,top},b.ja,L"Yu Gothic UI",std::max(2.5f,height*.63f),
                  (ink&0xffffff)|0xd0000000,style);
        r.y+=top;r.h-=top;
    }
    return c.text(r,b.ko,cfg.font,em,ink,style) && ok;
}

bool drawTextBlocks(TextRaster& dst,const Frame& src,const Blocks& blocks,const Config& cfg,const EraseEnv& env,
                    const std::vector<CaptionInk>& inks,std::span<RefreshLayer::Patch> patches){
    Canvas c(dst,src.w,src.h);bool ok=true;size_t i=0;
    bool banner=gachaMenu(src,env.view);
    Rect view=env.view;
    for(auto& b:blocks){
        auto r=env.caption(src,b,b.box);
        int height=b.lines.empty()?r.h:b.lines.front().h;
        bool guide=b.kind==3 && guideRow(r,view);
        if(guide)height=std::min(height,std::max(8,view.h/42));
        bool clipped=env.tight(b,r) || b.kind==0;
        bool description=banner && b.kind==3 && inside(r,bannerBody.pixels(view));
        const auto& sampled=inks[i++];
        if(b.noErase){
            // Measure the selected font, including the star and any Latin suffix.
            float em=float(r.h*cfg.scale*.58);
            int width=std::min(r.w,int(std::ceil(c.textWidth(b.ko,cfg.font,em)))+r.h);
            r.x+=(r.w-width)/2;r.w=width;
            c.panel(r,0x9e141624,0x44f2e0a8,float(std::max(6,r.h/3)));
            ok&=c.text(r,b.ko,cfg.font,em,sampled.color,TextStyle::SingleLine);
            continue;
        }
        int margin=std::max(2,height/4);
        bool centeredNarration=b.kind==1 && !cfg.subtitles && b.narration;
        if(b.kind==1){
            auto zone=centeredNarration ? narrationBand.pixels(view) : cfg.regions[1].pixels(view);
            r.x=zone.x;r.w=zone.w;
            int wanted=std::min(zone.h,std::max(r.h+height/2,int(b.lines.size())*height*3/2));
            if(cfg.original || (!b.ja.empty() && b.ko.size()>b.ja.size()*13/10))wanted=zone.h;
            r.y=std::clamp(r.y+(r.h-wanted)/2,zone.y,zone.bottom()-wanted);r.h=wanted;
        }else if(description){
            auto band=bannerBody.pixels(view);
            r.x=band.x;r.w=band.w;
        }else if(!clipped){
            r.x-=std::min(margin,r.x);r.w=std::min(src.w-r.x,r.w+margin*2);
            margin=std::min(margin,sampled.margin);
            r.y-=std::min(margin,r.y);r.h=std::min(src.h-r.y,r.h+margin*2);
        }
        auto ink=sampled.color;
        bool bounded=b.kind==1 && !cfg.subtitles;
        if(bounded)c.clip({0,0,src.w,env.strip});
        if(clipped)c.clip(r);
        auto style=captionStyle(b,src,view,cfg,banner);
        if(guide && b.kind==3 && b.ja.size()<=4)style=TextStyle::SingleLine;
        const double ratio=b.kind==0 ? .80 : b.kind==1 ? .93 :
                           b.battleBanner ? .76 : 1.07;
        double em=height*cfg.scale*ratio;
        bool resultGold=ink==0xfff2e0a8 && b.kind==3 && b.lines.size()<=1 &&
                        b.box.x>=view.x+view.w/2 && b.box.h*100<=view.h*6;
        if(b.leading){
            style=TextStyle::Leading;
            r.w=r.right()-b.box.x;
            r.x=b.box.x;
        }
        if(sampled.span && (sampled.margin!=INT_MAX || resultGold))
            em=std::min(em,sampled.span*cfg.scale*(ink==0xfff2e0a8?1.10:1.0));
        patches[i-1].layout=r;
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
        if(clipped || bounded)c.unclip();
    }
    c.finish();return ok;
}
void refitSpeaker(TextRaster& text,RefreshLayer::Patch& patch,Rect plate,const Block& b,const Config& cfg){
    auto pixels=text.writable();
    int stride=text.view().w;
    auto old=patch.layout;
    for(int y=old.y;y<old.bottom();++y)
        std::fill_n(pixels.data()+size_t(y)*stride+old.x,old.w,0u);
    patch.layout=plate;
    if(!plate.w || !plate.h)return;
    Frame local(plate.w,plate.h);
    Canvas c(local,Canvas::Base::SpeakerPlate);
    int height=b.lines.empty()?plate.h:b.lines.front().h;
    drawCaption(c,local.rect(),b,cfg,height,float(height*cfg.scale*.80),patch.ink.color,TextStyle::Speaker);
    c.finish();
    for(int y=0;y<plate.h;++y)
        std::copy_n(local.data.data()+size_t(y)*plate.w,plate.w,pixels.data()+size_t(y+plate.y)*stride+plate.x);
}
}
