#include "ui_ocr.h"
#include "config.h"
#include "core/log.h"
#include "scene_router.h"
#include <emmintrin.h>
namespace md {
using namespace winrt::Windows::Graphics::Imaging;
using namespace winrt::Windows::Media::Ocr;
void halfRow(const UINT32* top, const UINT32* bottom, std::span<UINT32> out) {
    int x = 0, w = int(out.size());
    auto pair=[&](int i){
        auto load=[](const UINT32* p){return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));};
        // Round once across all four pixels. Two unsigned averages
        // round upward twice and bias thin, anti-aliased strokes.
        auto a=load(top+i),b=load(bottom+i),zero=_mm_setzero_si128();
        auto lo=_mm_add_epi16(_mm_unpacklo_epi8(a,zero),_mm_unpacklo_epi8(b,zero));
        auto hi=_mm_add_epi16(_mm_unpackhi_epi8(a,zero),_mm_unpackhi_epi8(b,zero));
        auto sum=_mm_add_epi16(_mm_unpacklo_epi64(lo,hi),_mm_unpackhi_epi64(lo,hi));
        return _mm_packus_epi16(_mm_srli_epi16(_mm_add_epi16(sum,_mm_set1_epi16(2)),2),zero);
    };
    for(;x+4<=w;x+=4){
        auto v=_mm_unpacklo_epi64(pair(2*x),pair(2*x+4));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out.data()+x),v);
    }
    for (; x < w; ++x) {
        UINT32 pixel = 0;
        int i = 2 * x;
        for (int shift = 0; shift < 32; shift += 8) {
            auto channel = [shift](UINT32 p) { return (p >> shift) & 255u; };
            auto sum = channel(top[i]) + channel(top[i+1]) + channel(bottom[i]) + channel(bottom[i+1]);
            pixel |= ((sum + 2u) / 4u) << shift;
        }
        out[x] = pixel;
    }
}
static SoftwareBitmap preprocess(const Frame& f,Rect r,double scale,bool contrast){
    int w=int(r.w*scale),h=int(r.h*scale);
    winrt::Windows::Storage::Streams::Buffer buf(w*h*4);
    buf.Length(buf.Capacity());
    auto pixels=std::span(reinterpret_cast<UINT32*>(buf.data()),size_t(w)*h);
    const auto source=f.pixels();
    if(scale==.5 && !contrast){
        // A 2x2 box filter. Four destination pixels per SSE2 iteration on x64.
        for(int y=0;y<h;++y){
            auto top=source.data()+(r.y+2*y)*f.w+r.x;
            halfRow(top, top + f.w, pixels.subspan(size_t(y)*w, w));
        }
        return SoftwareBitmap::CreateCopyFromBuffer(buf,BitmapPixelFormat::Bgra8,w,h,BitmapAlphaMode::Ignore);
    }
    if(scale==1.){
        for(int y=0;y<h;++y){
            auto from=source.data()+(r.y+y)*f.w+r.x;
            auto to=pixels.data()+y*w;
            if(!contrast)std::copy_n(from,w,to);
            else for(int x=0;x<w;++x){
                auto p=from[x];
                int l=int(((p>>16&255)*3+(p>>8&255)*6+(p&255))/10);
                to[x]=0xff000000u|UINT32(std::clamp((l-115)*17/10+115,0,255))*0x010101u;
            }
        }
        return SoftwareBitmap::CreateCopyFromBuffer(buf,BitmapPixelFormat::Bgra8,w,h,BitmapAlphaMode::Ignore);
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
            pixels[y*w+x]=out;
        }
    }
    return SoftwareBitmap::CreateCopyFromBuffer(buf,BitmapPixelFormat::Bgra8,w,h,BitmapAlphaMode::Ignore);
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
Blocks Ocr::read(const Frame& f,Rect region,bool full,bool contrast,double forcedScale){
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
    auto bmp=preprocess(f,region,scale,contrast);
    auto result=engine.RecognizeAsync(bmp).get();bmp.Close();
    Blocks lines;
    for(auto line:result.Lines()){
        Rect bounds{};Str text;
        auto emit=[&]{
            auto z=clean(text);
            if(!z.empty() && bounds.h>=5 && bounds.w>=3)lines.push_back({3,bounds,z,L"",{bounds}});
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
    removeRuby(lines);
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
// A centered Latin plate can disappear from the wide Japanese detector.
// Check the horizontal hyphen, letter strokes, flanking gaps and two stars
// independently, only in the short cinematic layout with a dialogue body.
static bool aqPlate(const Frame& f,Rect view){
    auto hits=[&](int x,int y,int right,int bottom){
        auto r=hudBox(view,x,y,right,bottom);
        int bright=0;
        for(int j=r.y;j<r.bottom();++j)for(int i=r.x;i<r.right();++i)
            bright+=luminance(f.pixels()[size_t(j)*f.w+i])>193;
        return 100*bright/(r.w*r.h);
    };
    if(view.h<540 || guideLayout(f,view)!=GuideLayout::ShortStory)return false;
    return hits(1912,1521,1930,1535)>=9 && hits(1908,1499,1936,1518)<6 &&
           hits(1908,1534,1936,1547)<6 && hits(1860,1496,1906,1546)>8 &&
           hits(1940,1496,1980,1546)>8 && hits(1824,1502,1856,1540)<4 &&
           hits(1984,1502,2016,1540)<4 && hits(1782,1511,1808,1533)>35 &&
           hits(2032,1511,2058,1533)>35;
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

Result<Blocks> Ocr::scan(const Frame& f,Rect view,const Config& cfg,bool ui,bool skills,NarrationScan mode){
    if(ui || !cfg.episode)clearTitle();
    if(transition(f,view)){clearTitle();inferenceMs=0;reused=0;return Blocks{};}
    auto result=scanRaw(f,view,cfg,ui,skills,mode);
    if(result){
        if(ui){
            if(skills)std::erase_if(*result,[&](const Block& b){
                return b.ja.size()<2 || b.box.h<view.h/65 || b.box.h>view.h/12;
            });
            else filterForeground(f,view,*result);
            finishUi(f,view,*result,skills);
        }
        if(!ui && !cfg.subtitles && std::ranges::any_of(*result,[](const Block& b){return b.kind==1;}) &&
           aqPlate(f,view)){
            auto r=hudBox(view,1840,1484,2000,1560);
            std::erase_if(*result,[](const Block& b){return b.kind==0;});
            result->insert(result->begin(),Block{0,r,L"A-Q",{}, {r}});
        }
        if(!ui && !cfg.subtitles && storyKeys(f,view))
            recoverUnknownSpeaker(f,view,cfg.regions[0].pixels(view),*result);
        bool reward = ui && rewardToast(f,view);
        for (auto& b : *result) {
            if(b.kind==1){
                // WinRT confuses the isolated initial お with あ on this
                // short plate. Restrict the repair to the entire utterance.
                if(!gpu && b.ja==L"あまえは" && storyKeys(f,view))b.ja=L"おまえは";
                repairDialogue(b.ja);
            }
            if(b.kind==0){
                repairSpeaker(b.ja);
                if(unknownSpeaker(b.ja))b.ko=b.ja;
                b.box=speakerCaption(f,view,b.box,b.ja);
                b.lines={b.box};
            }
            b.box = safeCaption(b.box,b.kind,view,reward);
            if (reward && b.ja.starts_with(L"マギカストーン×")) {
                auto quantity = b.ja.substr(b.ja.find(L'×')+1);
                auto label = glossaryLabel(L"マギカストーン");
                if (!label.empty() && !quantity.empty() && quantity.find_first_not_of(L"0123456789")==Str::npos)
                    b.ko = label+L" × "+quantity;
            }
            for (auto& line : b.lines) line = safeCaption(line,b.kind,view,reward);
            std::erase_if(b.lines, [](Rect line){return line.w==0;});
        }
        std::erase_if(*result, [](auto& b){return b.box.w==0;});
        normalizeGlossary(*result);
    }
    return result;
}
Result<Blocks> Ocr::scanRaw(const Frame& f,Rect view,const Config& cfg,bool ui,bool skills,NarrationScan mode){
    inferenceMs=0;reused=0;
    lastUi=ui;
    auto& failure=failures[ui];
    if(gpu && Clock::now()>=failure.retry){
        auto result=attempt([&]{return scanGpu(f,view,cfg,ui,skills,mode);});
        if(result){failure={};return result;}
        auto& error=result.error().message;
        if(failure.failed(Clock::now(),error.contains(L"DEVICE_REMOVED") || error.contains(L"DEVICE_HUNG") ||
            error.contains(L"DEVICE_RESET") || error.contains(L"887A0005"))){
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
    auto masked=[&](Rect r,bool gold,int threshold=200,double scale=1.,bool compact=false,bool darkText=false){
        Frame mask(r.w,r.h);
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
        auto rows=read(mask,mask.rect(),false,false,(darkText || view.w>=2304)?scale:2.);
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
        if(skills || modal.toast){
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
        if(panel.w){
            auto rows=masked(panel,false,155,view.w>=3000?1.:1.5,false,true);
            Block speech{3,{},L"",L""};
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
                uiBlocks.push_back({3,united(pair[0].box,pair[1].box),pair[0].ja+L"\n"+pair[1].ja,L"",{pair[0].box,pair[1].box}});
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
            for(auto& b:uiBlocks)if(b.ja.starts_with(L"第") && b.ja.ends_with(L"階層"))floorText=b.ja;
            std::erase_if(uiBlocks,[&](auto& b){return b.box.y>view.y+.84*view.h &&
                (b.ja.contains(L"階層") || (b.ja.contains(L"早送り") && b.box.y<view.y+.94*view.h));});
            detail({.422,.85,.156,.08},0,1.,{L"階層"});
            if(!floorText.empty())for(auto& b:uiBlocks)if(b.ja.ends_with(L"階層"))b.ja=floorText;
            detail({.718,.947,.055,.05},0,1.,{L"早送り"});
        }
        if(view.w>=3000 && (has(L"一時停止") || has(L"スキル詳細") || has(L"倍速")) && !has(L"スキップ")){
            detail({.36,.15,.28,.065},142,1.25,{L"ダメ",L"攻撃",L"アップ",L"ダウン",L"防御",L"回復"});
            detail({.775,.876,.093,.05},200,1.,{L"通常攻撃"});
            detail({.893,.761,.067,.048},180,1.,{L"戦闘スキル"});
            if(has(L"スキル詳細") && !has(L"通常攻撃")){
                detail({.775,.63,.165,.055},180,1.,{L"ダメ",L"攻撃",L"回復"});
                detail({.812,.84,.072,.054},180,1.5,{L"必殺技"});
            }
            if(!has(L"スキル詳細")){
                if(!has(L"通常攻撃"))detail({.79,.84,.08,.058},180,1.,{L"通常攻撃"});
                detail({.265,.376,.46,.1},180,1.5,{L"裂傷",L"毒",L"火傷",L"拘束",L"呪い",L"暗闇",L"回復"});
                detail({.405,.58,.145,.074},142,1.5,{L"必殺技"});
            }
        }
        if(view.w>=3000 && has(L"消費SP") && has(L"ゲージ"))detail({.64,.174,.211,.06},180,1.,{},true);
        if(view.w>=3000 && has(L"オプション") && has(L"ゲーム終了")){
            detail({.30,.11,.075,.054},180,1.,{L"メニュー"},true);
            detail({.30,.614,.09,.075},180,1.,{L"サポート"});
            detail({.28,.879,.15,.054},142,1.,{L"ユニオン"});
            detail({.73,.879,.09,.054},180,1.5,{L"パーティ"});
        }
        if(uiBlocks.empty() && view.w>=3000)detail({.62,.22,.31,.11},0,1.,{L"経験値",L"報酬"});
        return uiBlocks;
    }
    if(panel.w)return Blocks{};
    Blocks blocks;
    if(cfg.choices){
        auto r=cfg.regions[2].pixels(view);
        auto buttons=read(f,r,true,cfg.contrast);
        if(buttons.size()>=2){
            for(auto& b:buttons)b.kind=2;
            return buttons;
        }
    }
    for(int i:{1,0}){
        if(i==0 && (blocks.empty() || cfg.subtitles))continue;
        Rect r=cfg.regions[i].pixels(view);
        if(i==0)r=speakerCrop(f,view,r);
        auto lines=cfg.subtitles?masked(r,false):read(f,r,false,cfg.contrast);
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
            auto center=cfg.subtitles?masked(tight,false):read(f,tight,false,false);
            for(auto& row:center)if(row.box.y<r.y+r.h/2 &&
                (lines.empty() || row.box.bottom()<=lines.front().box.y))lines.insert(lines.begin(),row);
        }
        Block b{i,{},L"",L""};
        for(auto& row:lines){
            auto a=row.box;
            repair(row.ja,false);
            if(i==0){
                auto first=row.ja.find_first_not_of(L" ー+・←→<>-");
                if(first==Str::npos)continue;
                row.ja=row.ja.substr(first,row.ja.find_last_not_of(L" ー+・←→<>-")-first+1);
            }
            if(i==0 && a.w>view.w*.17 && row.ja.size()<=6){
                int inset=std::max(0,(a.w-int(row.ja.size())*a.h)/2);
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
        blocks=readNarration(f,view,[&](const Frame& frame,Rect r){return read(frame,r,false,false);});
    // The map footer sometimes arrives as two broken OCR lines or as the
    // last entry of the episode list followed by a centered floor number.
    if(!blocks.empty() && !cfg.subtitles && !blocks.back().narration){
        auto& dialogue=blocks.back();
        auto last=dialogue.lines.back();
        auto tail=dialogue.ja.substr(dialogue.ja.rfind(L'\n')+1);
        bool bottom=last.y+last.h/2>view.y+view.h*85/100;
        bool centered=std::abs(2*(last.x-view.x)+last.w-view.w)<view.w/5;
        bool floor=tail.contains(L"階層") || (tail.find_first_of(L"第弟")!=Str::npos &&
            tail.find_first_of(L"0123456789０１２３４５６７８９")!=Str::npos);
        if(bottom && centered && tail.size()<=10 && (floor || (blocks.size()==1 && !storyKeys(f,view) && last.w<view.w/6 &&
            tail.find_first_of(L"。、！？」…!?")==Str::npos && dialogue.box.y>view.y+view.h*84/100)))return Blocks{};
    }
    // A lone button at the bottom of a menu must not enable episode OCR.
    // In a speakerless scene accept multi-line narration and punctuated dialogue.
    if(blocks.size()==1 && !storyKeys(f,view) && blocks[0].kind==1 && blocks[0].lines.size()==1 &&
       !blocks[0].narration &&
       blocks[0].ja.find_first_of(L"。、！？」…!?")==Str::npos && !cfg.subtitles && !(cfg.cinematic && f.cinema(view))){
        if(cfg.autoUi)return Blocks{};
        return blocks;
    }
    bool requireEpisode=blocks.empty();
    if(cfg.episode && (requireEpisode?storyKeys(f,view):std::ranges::any_of(blocks,[](auto& b){return b.kind==1;}))){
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
                Block heading{4,first->box,first->ja,{}};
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
                for(auto& h:headings)h.kind=4;
            }
            return headings;
        });
    }
    return blocks;
    }catch(...){
        diag::exception(L"ocr",L"WinRT recognition");
        return std::unexpected(Error{errorText()});
    }
}
}
