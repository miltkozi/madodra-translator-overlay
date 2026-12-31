#include "ocr_cancel.h"
#include "frame_observations.h"
#include "ocr_preprocess.h"
#include <MemoryBuffer.h>
#include "ui_ocr.h"
#include "config.h"
#include "core/log.h"
#include "scene_router.h"
#include "madodra_text_rules.h"

namespace md {
using namespace winrt::Windows::Graphics::Imaging;
using namespace winrt::Windows::Media::Ocr;
namespace ocr_detail {
struct Dimensions {int w,h;};
static std::optional<Dimensions> dimensions(const Frame& f,Rect r,double scale){
    // Check the borrowed plane as well as its declared extent. Subtractions
    // avoid overflow even for corrupt coordinates at the signed limit.
    if(f.w<=0 || f.h<=0 || f.w>16384 || f.h>16384 || size_t(f.w)*f.h>f.pixels().size() ||
       r.x<0 || r.y<0 || r.w<=0 || r.h<=0 || r.x>f.w-r.w || r.y>f.h-r.h ||
       !std::isfinite(scale) || scale<=0)return {};
    double width=r.w*scale,height=r.h*scale;
    if(width<1 || height<1 || width>16384 || height>16384)return {};
    return Dimensions{int(width),int(height)};
}

static void render(const Frame& f,Rect r,double scale,bool contrast,UINT32* pixels,size_t stride){
    int w=int(r.w*scale),h=int(r.h*scale);
    const auto source=f.pixels();
    if(scale==.5 && !contrast){
        // A 2x2 box filter. Four destination pixels per SSE2 iteration on x64.
        for(int y=0;y<h;++y){
            auto top=source.data()+(r.y+2*y)*f.w+r.x;
            halfRow(top, top + f.w, {pixels+size_t(y)*stride,size_t(w)});
        }
        return;
    }
    if(scale==1.){
        for(int y=0;y<h;++y){
            auto from=source.data()+(r.y+y)*f.w+r.x;
            auto to=pixels+size_t(y)*stride;
            if(!contrast)std::copy_n(from,w,to);
            else for(int x=0;x<w;++x){
                auto p=from[x];
                int l=int(((p>>16&255)*3+(p>>8&255)*6+(p&255))/10);
                to[x]=0xff000000u|UINT32(std::clamp((l-115)*17/10+115,0,255))*0x010101u;
            }
        }
        return;
    }
    auto at=[&](int x,int y){return source[(r.y+y)*f.w+r.x+x];};
    for(int y=0;y<h;++y){
        double sy=std::max(0.,(y+.5)/scale-.5);
        int top=int(sy),bottom=std::min(top+1,r.h-1),v=int((sy-top)*256);
        for(int x=0;x<w;++x){
            double sx=std::max(0.,(x+.5)/scale-.5);
            int l=int(sx),right=std::min(l+1,r.w-1),u=int((sx-l)*256);
            auto a=at(l,top),b=at(right,top),c=at(l,bottom),d=at(right,bottom);
            UINT32 out=0xff000000;
            for(int shift:{0,8,16}){
                auto mix=[&](UINT32 m,UINT32 n){return int((m>>shift)&255)*(256-u)+int((n>>shift)&255)*u;};
                int ch=(mix(a,b)*(256-v)+mix(c,d)*v+32768)>>16;
                if(contrast)ch=std::clamp((ch-115)*17/10+115,0,255);
                out|=ch<<shift;
            }
            pixels[size_t(y)*stride+x]=out;
        }
    }
}

bool writePlane(const Frame& f,Rect r,double scale,bool contrast,std::span<uint8_t> bytes,BitmapPlaneDescription plane){
    auto size=dimensions(f,r,scale);
    if(!size)return false;
    auto [w,h]=*size;
    if(plane.Width!=w || plane.Height!=h || plane.StartIndex<0 ||
       plane.Stride<=0 || plane.Stride%4 || size_t(plane.Stride)<size_t(w)*4)return false;
    // Last row may end without stride padding. Validate before pointer arithmetic.
    uint64_t end=uint64_t(plane.StartIndex)+uint64_t(h-1)*plane.Stride+uint64_t(w)*4;
    if(end>bytes.size())return false;
    auto start=bytes.data()+plane.StartIndex;
    if(reinterpret_cast<uintptr_t>(start)%alignof(UINT32))return false;
    render(f,r,scale,contrast,reinterpret_cast<UINT32*>(start),size_t(plane.Stride)/4);
    return true;
}

SoftwareBitmap tryDirect(const Frame& f,Rect r,double scale,bool contrast){
    auto size=dimensions(f,r,scale);
    if(!size)return nullptr;
    try{
        SoftwareBitmap bitmap(BitmapPixelFormat::Bgra8,size->w,size->h,BitmapAlphaMode::Ignore);
        auto buffer=bitmap.LockBuffer(BitmapBufferAccessMode::Write);
        auto reference=buffer.CreateReference();
        auto access=reference.try_as<::Windows::Foundation::IMemoryBufferByteAccess>();
        BYTE* data=nullptr;
        UINT32 capacity=0;
        bool written=access && SUCCEEDED(access->GetBuffer(&data,&capacity)) && data &&
                     writePlane(f,r,scale,contrast,{data,capacity},buffer.GetPlaneDescription(0));
        reference.Close();
        buffer.Close();
        if(written)return bitmap;
    }catch(const winrt::hresult_error&){
        // Older bitmap providers can reject writable locks or byte access.
    }
    return nullptr;
}

SoftwareBitmap copied(const Frame& f,Rect r,double scale,bool contrast){
    auto size=dimensions(f,r,scale);
    require(size.has_value(),"Invalid OCR source or scale");
    auto [w,h]=*size;
    winrt::Windows::Storage::Streams::Buffer buf(w*h*4);
    buf.Length(buf.Capacity());
    render(f,r,scale,contrast,reinterpret_cast<UINT32*>(buf.data()),w);
    return SoftwareBitmap::CreateCopyFromBuffer(buf,BitmapPixelFormat::Bgra8,w,h,BitmapAlphaMode::Ignore);
}
}
// Contextual corrections for the thin game font. Keep ordinary Japanese
// and English intact (in particular, never replace a single kana globally).
static void joinFragments(Blocks& lines){
    Blocks joined;
    for(auto& b:lines){
        auto r=b.box;
        auto it=std::find_if(joined.rbegin(),joined.rend(),[&](auto& g){
            auto a=g.box;int h=std::max(a.h,r.h);
            int gap=std::max(r.x-a.right(),a.x-r.right());
            return std::abs(a.h-r.h)<=h/3 && std::abs(a.y*2+a.h-r.y*2-r.h)<=h/2 &&
                gap>=-h/6 && gap<=(g.ja.ends_with(L"、")?h:h*3/4) && japanese(b.ja) && japanese(g.ja);
        });
        if(it==joined.rend())joined.push_back(b);
        else{
            it->ja=r.x<it->box.x?b.ja+it->ja:it->ja+b.ja;
            it->box=united(it->box,r);it->lines={it->box};
        }
    }
    lines=std::move(joined);
}
static bool suspicious(std::wstring_view s){
    for(auto part:{L"、ン",L"、ツ",L"ンヨ",L"べー、",L"ノヾ",L"まY",L"ジプル"})
        if(s.contains(part))return true;
    auto kana=[](wchar_t c){return c>=L'ァ' && c<=L'ー';};
    for(size_t i=1;i+1<s.size();++i)
        if(s[i]==L'、' && kana(s[i-1]) && kana(s[i+1]))return true;
    return false;
}
void Ocr::refineLabels(const Frame& f,Rect view,Blocks& lines){
    // Small captions frequently lose their first or last kana in the full
    // frame. Retry individual baselines, before vertical grouping, at 1:1
    // or enlarged resolution. Never join across an adjacent control.
    int budget=24;
    auto bubble=f.speechPanel(view);
    for(auto& b:lines){
        if(!budget)break;
        auto r=b.box;
        if(!japanese(b.ja) || r.h<view.h/100 || r.h>view.h/16 || r.w<r.h)continue;
        if(bubble.w && r.x>=bubble.x && r.x<bubble.right() && r.y>=bubble.y && r.y<bubble.bottom())continue;
        int light=0;
        for(int i=0;i<12;++i){
            int x=r.x+(2*i+1)*r.w/24;
            auto v=f.pixels()[std::max(0,r.y-2)*f.w+x];
            light+=(v>>8&255)>185;
        }
        bool odd=suspicious(b.ja);
        if(!odd && r.h*1000>view.h*26 && light<8)continue;
        int margin=std::max(3,r.h*2/5);
        int left=std::max(0,r.x-r.h*(light>=8?3:1)),right=std::min(f.w,r.right()+r.h*5);
        int top=std::max(0,r.y-margin),bottom=std::min(f.h,r.bottom()+margin);
        for(auto& other:lines){
            auto a=other.box;
            if(a.y>=r.bottom() || a.bottom()<=r.y)continue;
            if(a.right()<r.x-r.h/2)left=std::max(left,a.right());
            if(a.x>r.right()+r.h)right=std::min(right,a.x);
        }
        --budget;
        auto retry=read(f,{left,top,right-left,bottom-top},false,light>=8,r.h<32?1.5:1.);
        joinFragments(retry);
        for(auto& candidate:retry){
            auto a=candidate.box;
            if(candidate.ja.starts_with(L"ー") || candidate.ja.find_first_of(L"①②③④⑤⑥⑦⑧⑨⑩")!=Str::npos)continue;
            if(!uiLabel(candidate.ja) || suspicious(candidate.ja) || a.h<r.h*2/3 ||
                std::min(a.right(),r.right())-std::max(r.x,a.x)<r.w*3/4)continue;
            bool expanded=candidate.ja.size()>b.ja.size() && (a.w>r.w+r.h/3 || odd);
            if(!expanded && !(odd && candidate.ja.size()+1>=b.ja.size()))continue;
            if(!odd && !candidate.ja.contains(b.ja) && candidate.ja.substr(0,2)!=b.ja.substr(0,2))continue;
            b=std::move(candidate);
            break;
        }
    }
}
Blocks Ocr::read(const Frame& f,Rect region,bool full,bool contrast,double forcedScale,RubyMode mode){
    ocr_detail::checkpoint();
    if(!engine){
        engine=OcrEngine::TryCreateFromLanguage(winrt::Windows::Globalization::Language(L"ja"));
        if(!engine){
            diag::error(L"ocr",L"Windows Japanese OCR (ja) is unavailable");
            throw std::runtime_error("Windows Japanese OCR (ja) is unavailable");
        }
    }
    double desired=f.w>=2304 || (full && region.w>=1920)?1.:2.;
    if(full && region.w>=3200 && region.h>=1700)desired=.5;
    if(forcedScale>0)desired=forcedScale;
    const auto scale=std::min(desired,double(OcrEngine::MaxImageDimension())/std::max(region.w,region.h));
    require(region.w*scale>=1 && region.h*scale>=1,"OCR region too small");
    auto bmp=ocr_detail::tryDirect(f,region,scale,contrast);
    if(!bmp)bmp=ocr_detail::copied(f,region,scale,contrast);
    ocr_detail::checkpoint();
    auto operation=engine.RecognizeAsync(bmp);
    using winrt::Windows::Foundation::AsyncStatus;
    while(operation.Status()==AsyncStatus::Started){
        if(ocr_detail::cancelled()){
            operation.Cancel();
            throw std::runtime_error("OCR cancelled");
        }
        std::this_thread::sleep_for(5ms);
    }
    auto result=operation.GetResults();
    bmp.Close();
    Blocks lines;
    for(auto line:result.Lines()){
        Rect bounds{};Str text;
        auto emit=[&]{
            auto z=clean(text);
            if(!z.empty() && bounds.h>=5 && bounds.w>=3)lines.push_back(
                {mode==RubyMode::WinrtStory?BlockKind::Dialogue:BlockKind::Ui,bounds,z,L"",{bounds}});
            bounds={};text.clear();
        };
        for(auto word:line.Words()){
            auto q=word.BoundingRect();
            int x=int(q.X/scale),y=int(q.Y/scale);
            int right=std::min(region.w,int(std::ceil((q.X+q.Width)/scale)));
            int bottom=std::min(region.h,int(std::ceil((q.Y+q.Height)/scale)));
            Rect b{region.x+x,region.y+y,right-x,bottom-y};
            if(b.h<2 || b.w<1)continue;
            int gap=b.x-bounds.right();
            if(full && !bounds.w && word.Text().size()==1){
                wchar_t ch=word.Text().c_str()[0];
                if((ch>=L'①' && ch<=L'⑳') || ch==L'*' || ch==L'%')continue;
            }
            if(full && bounds.w && gap>std::max(7,std::max(b.h,bounds.h)*4/5))emit();
            if(bounds.w && gap>std::max(1,b.h/6))text+=L' ';
            text+=std::wstring_view(word.Text());
            bounds=bounds.w?united(bounds,b):b;
        }
        emit();
    }
    std::sort(lines.begin(),lines.end(),[](auto& a,auto& b){return a.box.y<b.box.y;});
    removeRuby(lines,mode,{},&f);
    if(!full)return lines;
    joinFragments(lines);
    if(region==f.rect()){
        auto area=viewport(f.w,f.h);
        refineLabels(f,area,lines);
        recoverUiRegions(f,area,lines,[&](const Frame& frame,Rect crop){return read(frame,crop,false,false);},false);
        for(auto& b:lines)repair(b.ja,true);
        arrangeUi(f,area,lines);return lines;
    }
    Blocks grouped;
    for(auto& b:lines){
        repair(b.ja,true);
        if(!uiLabel(b.ja) || b.box.h>b.box.w*2)continue;
        auto r=b.box;
        auto match=std::find_if(grouped.rbegin(),grouped.rend(),[&](auto& g){
            if(guideRow(r,viewport(f.w,f.h)))return false;
            auto prev=g.lines.back();int dy=r.y-prev.bottom(),size=std::max(r.h,prev.h);
            return dy>=-size/8 && dy<=(g.ja.size()>10 && !g.ja.ends_with(L"。")?size:size/2) && std::abs(prev.h-r.h)<=size/3 &&
                (std::abs(r.x-prev.x)<size/2 || std::abs(r.x*2+r.w-prev.x*2-prev.w)<size/2);
        });
        if(match==grouped.rend())grouped.push_back(b);
        else{
            match->lines.push_back(r);match->box=united(match->box,r);match->ja+=L"\n"+b.ja;
        }
    }
    return grouped;
}
void Ocr::clearTitle(){
    titleHash.reset();
    titleBounds={};
    title.clear();
    cachedInk={};
}

// Both recognition backends must reject fade fragments before caching.
// A matching coarse ROI hash alone cannot validate the cached glyphs.
void Ocr::appendHeading(const Frame& f,Rect box,bool requireEpisode,Blocks& out,
                        const std::function<Blocks()>& readRows){
    auto signature=f.episodeHash(box);
    if(cachedInk.lost(f))clearTitle();
    if(requireEpisode && !signature.front())return;
    if(!titleHash || titleBounds!=box || titleHash->front()!=signature.front() ||
       Frame::changed(*titleHash,signature,true)){
        clearTitle();
        auto headings=readRows();
        // Only the last baseline of a wrapped heading carries the episode
        // number. Validate both gold runs before caching one title identity.
        for(auto& row:headings)repairEpisode(row.ja);
        if(headings.size()==2 && numberedEpisode(headings.back().ja) &&
           !headings.front().ja.contains(L"Epis") && japanese(headings.front().ja)){
            auto& first=headings.front();
            auto& last=headings.back();
            auto a=first.box,b=last.box;
            int h=std::max(a.h,b.h),gap=b.y-a.bottom();
            if(abs(a.x-b.x)<=h/2 && gap>=-h/5 && gap<=h*2/3 && std::min(a.h,b.h)*3>=2*h){
                TitleInk upper,lower;
                upper.remember(f,first);
                lower.remember(f,last);
                if(upper.fresh() && lower.fresh()){
                    first.ja+=L"\n"+last.ja;
                    first.box=united(a,b);
                    first.lines={a,b};
                    headings.pop_back();
                }
            }
        }
        for(auto& row:headings){
            // The right edge can disappear before the rest of the
            // heading, leaving just "Episod" or a Japanese suffix.
            bool numbered=numberedEpisode(row.ja);
            if(!numbered && (requireEpisode || row.ja.contains(L"Epis")))continue;
            if(numbered || signature.front()){
                TitleInk candidate;
                candidate.remember(f,row);
                if(!candidate.fresh())continue;
                cachedInk=std::move(candidate);
            }
            title.push_back(std::move(row));
        }
        // Retry a rejected fragment even if the next full title has
        // the same coarse signature against a bright background.
        if(!title.empty() || headings.empty()){
            titleHash=signature;
            titleBounds=box;
        }
    }
    for(const auto& row:title)if(!requireEpisode || numberedEpisode(row.ja))out.push_back(row);
}

Result<Blocks> Ocr::scan(const Frame& f,Rect view,const RecognitionConfig& cfg,bool ui,bool skills,NarrationScan mode){
    if(ui || !cfg.episode)clearTitle();
    if(transition(f,view)){clearTitle();inferenceMs=0;reused=0;return Blocks{};}
    auto result=scanRaw(f,view,cfg,ui,skills,mode);
    if(result)finishOcr(f,view,cfg,ui,skills,!gpu,*result);
    return result;
}
Result<Blocks> Ocr::scanRaw(const Frame& f,Rect view,const RecognitionConfig& cfg,bool ui,bool skills,NarrationScan mode){
    inferenceMs=0;reused=0;
    lastUi=ui;
    auto& failure=failures[ui];
    if(gpu && Clock::now()>=failure.retry){
        auto result=attempt([&]{return scanGpu(f,view,cfg,ui,skills,mode);});
        if(ocr_detail::cancelled())return std::unexpected(Error{L"OCR cancelled"});
        if(result){failure={};return result;}
        auto& error=result.error().message;
        if(failure.failed(Clock::now(),gpuDeviceLost(error))){
            diag::error(L"ocr",L"Recognition failed, falling back to WinRT: {}",diag::detail(error));
            fallback();
        }else{
            diag::warn(L"ocr",L"Recognition retry {}: {}",failure.count,diag::detail(error));
            return result;
        }
    }else if(gpu){
        return std::unexpected(Error{L"OCR 재시도 대기 중"});
    }
    try {

    // Native-size, high contrast masks for the gold title and video subtitles.
    auto masked=[&](Rect r,bool gold,int threshold=200,double scale=1.,bool compact=false,bool darkText=false,
                    RubyMode rubyMode=RubyMode::EraseOnly){
        OwnedFrame mask(r.w,r.h);
        for(int y=0;y<r.h;++y)for(int x=0;x<r.w;++x){
            auto v=f.pixels()[(r.y+y)*f.w+r.x+x];
            int red=v>>16&255,g=v>>8&255,b=v&255;
            int l=(red*3+g*6+b)/10;
            int inv=gold?(red>185 && red-b>38 && red-g>8?0:255):std::clamp(128+(threshold-l)*(darkText?-5:6),0,255);
            mask.data[y*r.w+x]=0xff000000u|UINT32(inv)*0x010101u;
        }
        // Compress tracking on widely spaced headers, then map word bounds
        // through the retained columns so the overlay stays in native pixels.
        std::vector<int> sourceX;
        if(compact){
            int blank=0;
            for(int x=0;x<r.w;++x){
                bool ink=false;
                for(int y=0;y<r.h && !ink;++y)ink=(mask.data[y*r.w+x]&255)<128;
                if(ink)blank=0;else ++blank;
                if(blank>std::max(4,r.h/14))continue;
                for(int y=0;y<r.h;++y)mask.data[y*r.w+sourceX.size()]=mask.data[y*r.w+x];
                sourceX.push_back(x);
            }
            for(int y=0;y<r.h;++y)std::fill(mask.data.begin()+y*r.w+sourceX.size(),mask.data.begin()+(y+1)*r.w,0xffffffff);
        }
        auto rows=read(mask,mask.rect(),false,false,(darkText || view.w>=2304)?scale:2.,rubyMode);
        for(auto& row:rows){
            auto& a=row.box;
            if(!sourceX.empty()){
                int last=int(sourceX.size())-1;
                int end=sourceX[std::min(last,a.right()-1)];
                a.x=sourceX[std::min(last,a.x)];a.w=end-a.x+1;
            }
            a.x+=r.x;a.y+=r.y;row.lines={a};
            for(auto& ruby:row.ruby){ruby.x+=r.x;ruby.y+=r.y;}
        }
        return rows;
    };
    auto panel=f.speechPanel(view);
    if(ui){
        auto modal=foreground(f,view);
        if(skills || modal.toast || modal.bounds==hud::skillCard.pixels(view)){
            Blocks cropped;
            auto crop=[&](Rect r){
                for(auto& b:read(f,r,false,false)){repair(b.ja,true);cropped.push_back(std::move(b));}
            };
            if(skills)for(auto roi:skillAreas)crop(roi.pixels(view));
            else{
                crop(modal.bounds);
                if(modal.reward!=RewardPanel::None){
                    auto stones=stoneBand.pixels(view);
                    std::erase_if(cropped,[&](const Block& b){return inside(b.box,stones);});
                    crop(stones);
                }
            }
            arrangeUi(f,view,cropped);return cropped;
        }
        if(!modal.bounds.w && panel.w && f.dualBubble(view).w){
            auto rows=masked(panel,false,155,view.w>=3000?1.:1.5,false,true);
            for(auto& row:rows)repair(row.ja,true);
            rows.append_range(read(f,bubbleGuide(view),true,false));
            arrangeUi(f,view,rows);
            return rows;
        }
        auto uiBlocks=read(f,f.rect(),true,false);
        recoverTower(f,view,uiBlocks,[&](const Frame& frame,Rect r){return read(frame,r,false,false);});
        if(panel.w){
            auto rows=masked(panel,false,155,view.w>=3000?1.:1.5,false,true);
            Block speech{BlockKind::Ui,{},L"",L""};
            for(auto& b:uiBlocks)if(b.ja==L"ん?" && b.box.x>=panel.x && b.box.right()<=panel.right() &&
                b.box.y>=panel.y && b.box.bottom()<=panel.bottom() && !rows.empty() && b.box.bottom()<rows.front().box.y)
                rows.insert(rows.begin(),b);
            for(auto& row:rows){
                if(!uiLabel(row.ja))continue;
                repair(row.ja,true);
                // A missed glyph leaves a full-width gap between あ and 程.
                if(row.ja==L"あ程度" && row.box.w>row.box.h*7/2)row.ja.insert(1,L"る");
                if(!speech.ja.empty())speech.ja+=L'\n';
                speech.ja+=row.ja;speech.lines.push_back(row.box);
                speech.box=speech.box.w?united(speech.box,row.box):row.box;
            }
            if(!speech.ja.empty()){
                std::erase_if(uiBlocks,[&](auto& b){
                    auto r=b.box;
                    return r.right()>panel.x-view.w/40 && r.x<panel.right()+view.w/40 &&
                        r.bottom()>panel.y-view.h/30 && r.y<panel.bottom()+view.h/30;
                });
                uiBlocks.push_back(std::move(speech));
            }
        }
        std::erase_if(uiBlocks,[&](const Block& b){
            auto& s=b.ja;
            return b.lines.front().h>view.h/9 || s.starts_with(L"△") || s==L"。ルん" || s==L"。れん" ||
                s==L"闘ス" || s==L"常攻" || s==L"常政" || s==L"第参を" || s==L"亠=ロ几ス" ||
                s.starts_with(L"(ポ火") || s==L"ツ73" || s==L"写イ-" || s==L"第)の" || s==L"0一";
        });
        auto has=[&](std::wstring_view key){
            return std::ranges::any_of(uiBlocks,[&](auto& b){return b.ja.contains(key);});
        };
        // Result titles and names share a single left-aligned column. Reading
        // each pair with its own margin keeps small trailing kana off the XP row.
        auto resultRow=[&](const Block& b){
            return std::abs(b.box.x-view.x-int(view.w*.609))<view.w/70 &&
                b.box.y>=view.y+view.h*.175 && b.box.y<view.y+view.h*.76;
        };
        if(std::ranges::count_if(uiBlocks,resultRow)>=3){
            for(int i=0;i<5;++i){
                auto r=Roi{.602,.172+.126*i,.209,.09}.pixels(view);
                auto pair=read(f,r,false,false,1.);
                joinFragments(pair);
                if(pair.size()!=2 || !uiLabel(pair[0].ja) || !uiLabel(pair[1].ja) ||
                   pair[1].box.y<=pair[0].box.y || !resultRow(pair[0]))continue;
                repair(pair[0].ja,true);repair(pair[1].ja,true);
                auto match=[&](const Block& b){return resultRow(b) && b.box.y>=r.y && b.box.y<r.bottom();};
                if(std::ranges::any_of(uiBlocks,[&](auto& b){return match(b) &&
                    b.ja.substr(0,b.ja.find(L'\n')).size()>pair[0].ja.size() && !suspicious(b.ja);}))continue;
                // WinRT sometimes deskews the two-line crop. Restore the actual
                // top/bottom of each baseline from its bright strokes, excluding XP.
                for(int j=0;j<2;++j){
                    auto& a=pair[j].box;
                    int first=r.bottom(),last=r.y;
                    for(int y=r.y+j*r.h/2;y<r.y+(j+1)*r.h/2;++y){
                        int count=0;
                        for(int x=a.x;x<std::min(a.right(),r.x+r.w/2);++x)
                            count+=((f.pixels()[y*f.w+x]>>8)&255)>168;
                        if(count>=2){first=std::min(y,first);last=y;}
                    }
                    if(last-first>=a.h/2){a.y=first-1;a.h=last-first+3;}
                }
                std::erase_if(uiBlocks,match);
                uiBlocks.push_back({BlockKind::Ui,united(pair[0].box,pair[1].box),pair[0].ja+L"\n"+pair[1].ja,L"",{pair[0].box,pair[1].box}});
            }
        }
        // Only zoom the small HUD labels on a recognized combat screen. Text
        // must come from OCR and match the relevant control vocabulary.
        auto detail=[&](Roi roi,int threshold,double scale,std::initializer_list<std::wstring_view> keys,bool compact=false){
            auto r=roi.pixels(view);
            auto extra=threshold?masked(r,false,threshold,scale,compact):read(f,r,false,false,scale);
            for(auto& b:extra){
                repair(b.ja,true);
                if(!uiLabel(b.ja) || (keys.size() && !std::ranges::any_of(keys,[&](auto k){return b.ja.contains(k);})))continue;
                if(b.box.h>view.h/16 || b.box.w<view.w/64)continue;
                std::erase_if(uiBlocks,[&](auto& old){
                    return std::min(b.box.right(),old.box.right())>std::max(b.box.x,old.box.x) &&
                        std::min(b.box.bottom(),old.box.bottom())>std::max(b.box.y,old.box.y);
                });
                uiBlocks.push_back(b);
            }
        };
        if(panel.w){
            // The tilted map can skew WinRT's full-frame word coordinates.
            Str floorText;
            for(auto& b:uiBlocks)if(b.ja.starts_with(L"第") && b.ja.ends_with(textRules::floorSuffix))floorText=b.ja;
            std::erase_if(uiBlocks,[&](auto& b){return b.box.y>view.y+.84*view.h &&
                (b.ja.contains(textRules::floorSuffix) || (b.ja.contains(L"早送り") && b.box.y<view.y+.94*view.h));});
            detail(hud::floorBand,0,1.,{textRules::floorSuffix});
            if(!floorText.empty())for(auto& b:uiBlocks)if(b.ja.ends_with(textRules::floorSuffix))b.ja=floorText;
            detail(hud::detail::fastForward,0,1.,{L"早送り"});
        }
        if(view.w>=3000 && (has(L"一時停止") || has(L"スキル詳細") || has(L"倍速")) && !has(L"スキップ")){
            detail(hud::detail::actionEffects,142,1.25,{L"ダメ",L"攻撃",L"アップ",L"ダウン",L"防御",L"回復"});
            detail(hud::detail::normalAttack,200,1.,{L"通常攻撃"});
            detail(hud::detail::battleSkill,180,1.,{L"戦闘スキル"});
            if(has(L"スキル詳細") && !has(L"通常攻撃")){
                detail(hud::detail::actionSummary,180,1.,{L"ダメ",L"攻撃",L"回復"});
                detail(hud::detail::ultimate,180,1.5,{L"必殺技"});
            }
            if(!has(L"スキル詳細")){
                if(!has(L"通常攻撃"))detail(hud::detail::compactAttack,180,1.,{L"通常攻撃"});
                detail(hud::detail::statusEffects,180,1.5,{L"裂傷",L"毒",L"火傷",L"拘束",L"呪い",L"暗闇",L"回復"});
                detail(hud::detail::ultimateTitle,142,1.5,{L"必殺技"});
            }
        }
        if(view.w>=3000 && has(L"消費SP") && has(L"ゲージ"))detail(hud::detail::gauge,180,1.,{},true);
        if(view.w>=3000 && has(L"オプション") && has(L"ゲーム終了")){
            detail(hud::detail::menu,180,1.,{L"メニュー"},true);
            detail(hud::detail::support,180,1.,{L"サポート"});
            detail(hud::detail::unionLink,142,1.,{L"ユニオン"});
            detail(hud::detail::party,180,1.5,{L"パーティ"});
        }
        if(uiBlocks.empty() && view.w>=3000)detail(hud::detail::rewards,0,1.,{L"経験値",L"報酬"});
        return uiBlocks;
    }
    if(panel.w)return Blocks{};
    Blocks blocks;
    if(cfg.choices){
        auto r=cfg.regions[2].pixels(view);
        auto buttons=read(f,r,true,cfg.contrast);
        if(buttons.size()>=2){
            for(auto& b:buttons)b.kind=BlockKind::Choice;
            return buttons;
        }
    }
    for(int i:{1,0}){
        if(i==0 && (blocks.empty() || cfg.subtitles))continue;
        Rect r=cfg.regions[i].pixels(view);
        if(i==0)r=speakerCrop(f,view,r);
        auto rubyMode=i==1?RubyMode::WinrtStory:RubyMode::Speaker;
        auto lines=cfg.subtitles?masked(r,false,200,1.,false,false,rubyMode):read(f,r,false,cfg.contrast,0,rubyMode);
        if(i==0 && r.w>=view.w/10){
            // Decorative diamonds at both ends confuse a short Latin name.
            int width=std::min(r.w,view.w*48/1000);
            auto center=read(f,{r.x+(r.w-width)/2,r.y,width,r.h},false,false,1.);
            if(center.size()==1){
                auto& text=center.front().ja;
                std::erase(text,L' ');
                if(text==L"A-Q" || text==L"AーQ"){text=L"A-Q";lines=std::move(center);}
            }
        }
        // A very short reaction can disappear when it occupies only a few percent
        // of the dialogue crop. Retry the center when the top row was missed.
        if(i==1 && r.w>view.w*(cfg.subtitles?.44:.42) && (lines.empty() || lines.front().box.y>r.y+r.h/2)){
            int width=int(std::round(view.w*(cfg.subtitles?.44:.42)));
            Rect tight{r.x+(r.w-width)/2,r.y,width,r.h};
            auto center=cfg.subtitles?masked(tight,false,200,1.,false,false,rubyMode):read(f,tight,false,false,0,rubyMode);
            for(auto& row:center)if(row.box.y<r.y+r.h/2 &&
                (lines.empty() || row.box.bottom()<=lines.front().box.y))lines.insert(lines.begin(),row);
        }
        Block b{i==0?BlockKind::Speaker:BlockKind::Dialogue,{},L"",L""};
        for(auto& row:lines){
            auto a=row.box;
            repair(row.ja,false);
            if(i==0){
                auto first=row.ja.find_first_not_of(L" ー+・←→<>-");
                if(first==Str::npos)continue;
                row.ja=row.ja.substr(first,row.ja.find_last_not_of(L" ー+・←→<>-")-first+1);
            }
            if(i==0 && a.w>view.w*.17 && scalarCount(row.ja)<=6){
                int inset=(a.w-fittedGlyphWidth(row.ja,a.h,100,a.w))/2;
                a.x+=inset;a.w-=2*inset;
            }
            if(i==1 && row.ja.ends_with(L"…"))a.w=std::min(r.right()-a.x,a.w+a.h/2);
            if(a.h<std::max(5,view.h/70) || a.h>view.h/12)continue;
            if(!japanese(row.ja) && !(i==0 && (latinSpeaker(row.ja) || unknownSpeaker(row.ja))))continue;
            if(cfg.subtitles && !subtitleCandidate(f,view,row))continue;
            if(i==1 && !cfg.subtitles && !uiLabel(row.ja) && row.ja.find_first_of(L"！？。…!?")==Str::npos)continue;
            if(!b.ja.empty())b.ja+=L'\n';
            b.ja+=row.ja;b.lines.push_back(a);b.box=b.box.w?united(b.box,a):a;
            b.ruby.append_range(row.ruby);
        }
        if(!b.ja.empty())blocks.insert(blocks.begin(),b);
    }
    if(blocks.empty() && !cfg.subtitles && allowNarration(mode,f,view))
        blocks=readNarration(f,view,[&](const Frame& frame,Rect r){return read(frame,r,false,false,0,RubyMode::WinrtStory);});
    // The map footer sometimes arrives as two broken OCR lines or as the
    // last entry of the episode list followed by a centered floor number.
    if(!blocks.empty() && !cfg.subtitles && !blocks.back().narration){
        auto& dialogue=blocks.back();
        auto last=dialogue.lines.back();
        auto tail=dialogue.ja.substr(dialogue.ja.rfind(L'\n')+1);
        bool bottom=last.y+last.h/2>view.y+view.h*85/100;
        bool centered=std::abs(2*(last.x-view.x)+last.w-view.w)<view.w/5;
        bool floor=tail.contains(textRules::floorSuffix) || (tail.find_first_of(L"第弟")!=Str::npos &&
            tail.find_first_of(L"0123456789０１２３４５６７８９")!=Str::npos);
        if(bottom && centered && tail.size()<=10 && (floor || (blocks.size()==1 && !storyKeys(f,view) && last.w<view.w/6 &&
            tail.find_first_of(L"。、！？」…!?")==Str::npos && dialogue.box.y>view.y+view.h*84/100)))return Blocks{};
    }
    // A lone button at the bottom of a menu must not enable episode OCR.
    // In a speakerless scene accept multi-line narration and punctuated dialogue.
    if(blocks.size()==1 && !storyKeys(f,view) && blocks[0].kind==BlockKind::Dialogue && blocks[0].lines.size()==1 &&
       !blocks[0].narration &&
       blocks[0].ja.find_first_of(L"。、！？」…!?")==Str::npos && !cfg.subtitles && !(cfg.cinematic && f.cinema(view))){
        if(cfg.autoUi)return Blocks{};
        return blocks;
    }
    bool requireEpisode=blocks.empty();
    if(cfg.episode && (requireEpisode?storyKeys(f,view):std::ranges::any_of(blocks,[](auto& b){return b.kind==BlockKind::Dialogue;}))){
        auto box=cfg.regions[3].pixels(view);
        appendHeading(f,box,requireEpisode,blocks,[&]{
            auto rows=masked(box,true);
            // WinRT can split the gold text into words. Sort horizontally
            // within each baseline only, keeping the upper line first.
            std::erase_if(rows,[&](const Block& row){
                return row.box.h<view.h/85 || row.box.h>view.h/20 ||
                       (!japanese(row.ja) && !row.ja.contains(L"Episode"));
            });
            std::ranges::sort(rows,{},[](const Block& row){return row.box.y+row.box.h/2;});
            Blocks headings;
            for(auto first=rows.begin();first!=rows.end();){
                auto end=first+1;
                auto base=first->box;
                while(end!=rows.end() && end->box.y+end->box.h/2<base.bottom())++end;
                std::sort(first,end,[](const Block& a,const Block& b){return a.box.x<b.box.x;});
                Block heading{BlockKind::EpisodeTitle,first->box,first->ja,{}};
                for(auto it=first+1;it!=end;++it){
                    if(it->box.x-heading.box.right()>2*base.h)break;
                    heading.ja+=it->ja;
                    heading.box=united(heading.box,it->box);
                }
                if(uiLabel(heading.ja)){
                    repair(heading.ja,false);
                    heading.lines={heading.box};
                    headings.push_back(std::move(heading));
                }
                first=end;
            }
            if(headings.empty()){
                headings=read(f,box,true,false);
                for(auto& h:headings)h.kind=BlockKind::EpisodeTitle;
            }
            return headings;
        });
    }
    return blocks;
    }catch(...){
        if(!ocr_detail::cancelled())diag::exception(L"ocr",L"WinRT recognition");
        return std::unexpected(Error{errorText()});
    }
}
}
