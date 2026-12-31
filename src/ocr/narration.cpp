#include "ui_ocr.h"
#include "scene_router.h"
#include "japanese_char.h"

namespace md {
using View=std::wstring_view;
namespace {
bool clockLine(View s){
    auto digit=[](wchar_t c){return c>=L'0' && c<=L'9';};
    if(s.size()==4 && (s[1]==L':' || s[1]==L'：'))
        return digit(s[0]) && digit(s[2]) && digit(s[3]) && s[2]<L'6';
    if(s.size()!=5 || (s[2]!=L':' && s[2]!=L'：'))return false;
    return digit(s[0]) && digit(s[1]) && digit(s[3]) && digit(s[4]) &&
           (s[0]-L'0')*10+s[1]-L'0'<24 && s[3]<L'6';
}
}
// Validate language and centering only after the detector's horizontal
// fragments have been assembled, independently for each contrast pass.
Blocks joinNarration(Blocks pieces){
    std::ranges::sort(pieces,{},[](const Block& b){return b.box.x;});
    Blocks rows;
    auto latin=[](wchar_t c){return (c>=L'a' && c<=L'z') || (c>=L'A' && c<=L'Z');};
    for(auto& part:pieces){
        if(part.ja.empty())continue;
        auto r=part.box;
        auto it=std::ranges::find_if(rows,[&](const Block& row){
            auto a=row.box;
            int h=std::min(r.h,a.h),gap=r.x-a.right();
            return gap>=-h/3 && gap<=2*h && abs(2*(a.y-r.y)+a.h-r.h)<=h*2/3;
        });
        if(it==rows.end()){rows.push_back(std::move(part));continue;}
        if(latin(it->ja.back()) && latin(part.ja.front()))it->ja+=L' ';
        it->ja+=part.ja;
        it->box=united(it->box,r);
        it->lines={it->box};
        it->ruby.append_range(part.ruby);
        it->confidence=std::min(it->confidence,part.confidence);
    }
    std::ranges::sort(rows,{},[](const Block& row){return row.box.y;});
    return rows;
}
namespace {
bool narrationRow(const Block& b,Rect v){
    auto r=b.box;
    return (japanese(b.ja) || clockLine(b.ja)) && r.h>=v.h/50 && r.h<=v.h/12 &&
           std::abs(2*(r.x-v.x)+r.w-v.w)<=v.w/7;
}
float readingScore(const Block& row){
    float score=row.confidence;
    for(size_t i=1;i+1<row.ja.size();++i){
        auto c=row.ja[i];
        if((c==L'\ufffd' || (c>=L'0' && c<=L'9')) && jp(scalarAt(row.ja,i-1)) && jp(scalarAt(row.ja,i+1)))score-=.15f;
    }
    return score;
}
// Merge by baseline, not row count. Keep complete lines when the other
// pass splits them, and preserve native stroke detail on comparable reads.
Blocks reconcileRows(Blocks raw,Blocks masked,Rect v){
    Blocks selected;
    auto add=[&](Block& row,bool native){
        if(!narrationRow(row,v))return;
        auto a=row.box;
        for(auto& old:selected){
            auto b=old.box;
            if(abs(2*(a.y-b.y)+a.h-b.h)>std::max(a.h,b.h))continue;
            bool complete=a.w*4>b.w*5 && row.ja.size()>old.ja.size();
            bool fragment=b.w*4>a.w*5 && old.ja.size()>row.ja.size();
            if(complete || (!fragment && readingScore(row)+(native?.04f:0.f)>readingScore(old))){
                if(row.ruby.empty())row.ruby=std::move(old.ruby);
                old=std::move(row);
            }else if(old.ruby.empty())old.ruby=std::move(row.ruby);
            return;
        }
        selected.push_back(std::move(row));
    };
    for(auto& row:masked)add(row,false);
    for(auto& row:raw)add(row,true);
    std::ranges::sort(selected,{},[](auto& row){return row.box.y;});
    return selected;
}
// A phonetic reading above a centered place name can be wider than
// its base. Their separation is much smaller than the normal line pitch.
void removeCenteredRuby(Blocks& rows,const Frame* frame,bool black){
    auto ink=[&](Rect box){return rubyInkRows(*frame,box,black);};
    for(size_t i=1;i<rows.size();++i){
        auto& ruby=rows[i-1];
        auto a=ruby.box,b=rows[i].box;
        if(a.h*4>=b.h*3 || b.y-a.bottom()>b.h/3 || b.y<=a.y)continue;
        if(std::abs(2*(a.x-b.x)+a.w-b.w)>b.h)continue;
        if(hasRubyBase(rows[i].ja,b,a) && !ruby.ja.empty() && std::ranges::all_of(ruby.ja,[](wchar_t ch){
            return (ch>=0x3041 && ch<=0x3096) || ch==0x309d || ch==0x309e || (ch>=0x30a0 && ch<=0x30ff);
        })){
            // A centered dialogue line can pass the geometry check after
            // removeRuby has already rejected it at its actual ink height.
            if(frame && 100*a.h>=55*b.h && !rubyInkFits(ink(a),ink(b)))continue;
            rows[i].ruby.push_back(a);
            ruby.ja.clear();
        }
    }
}
bool blackBackground(const Frame::Hash& samples){
    return std::ranges::count_if(samples,[](int l){return l<20;})>int(samples.size())/2;
}
}
static Blocks assembleNarration(Blocks lines,Rect view,const Frame* frame,bool black);
Blocks narration(Blocks lines,Rect view,const Frame* frame){
    const auto band=narrationBand.pixels(view);
    const bool black=frame && lines.size()>1 && band.x>=0 && band.y>=0 && band.w>0 && band.h>0 &&
                     band.right()<=frame->w && band.bottom()<=frame->h && blackBackground(frame->hash(band,false));
    return assembleNarration(std::move(lines),view,frame,black);
}
// Dark intertitles use the same glyph outlines for white and saturated
// text. Normalize those to a single foreground before text detection.
Blocks readNarration(const Frame& f,Rect v,const ReadRegion& read){
    auto band=narrationBand.pixels(v);
    auto samples=f.hash(band,false);
    const bool black=blackBackground(samples);
    if(std::ranges::count_if(samples,[](int l){return l>160;})>int(samples.size())/9)
        return assembleNarration(joinNarration(read(f,band)),v,&f,black);
    OwnedFrame mask(band.w,band.h);
    for(int y=0;y<band.h;++y)for(int x=0;x<band.w;++x){
        auto p=f.pixels()[size_t(band.y+y)*f.w+band.x+x];
        int level=narrationInkLevel(p,black);
        mask.data[size_t(y)*band.w+x]=0xff000000u|uint32_t(level)*0x010101u;
    }
    auto lines=read(mask,mask.rect());
    for(auto& row:lines){
        row.box.x+=band.x;
        row.box.y+=band.y;
        for(auto& r:row.ruby){r.x+=band.x;r.y+=band.y;}
        row.lines={row.box};
    }
    // Classify centered ruby only after matching both passes, since the
    // mask may merge the reading into a taller detection than the original.
    auto merged=reconcileRows(joinNarration(read(f,band)),joinNarration(std::move(lines)),v);
    return assembleNarration(std::move(merged),v,&f,black);
}
static Blocks assembleNarration(Blocks lines,Rect view,const Frame* frame,bool black){
    removeCenteredRuby(lines,frame,black);
    Block text{BlockKind::Dialogue,{},L"",L""};
    text.narration=true;
    for (auto& line : lines) {
        auto r = line.box;
        if(!narrationRow(line,view))continue;
        if (!text.ja.empty()) text.ja += L'\n';
        text.ja += line.ja;
        text.box = text.box.w ? united(text.box,r) : r;
        text.lines.push_back(r);
        text.ruby.append_range(line.ruby);
    }
    if (!japanese(text.ja)) return {};
    auto& s = text.ja;
    if (s.front()==L'〈' || s.front()==L'<' || s.front()==L'《') {
        s.front()=L'〈';
        if(s.back()==L'>' || s.back()==L'》')s.back()=L'〉';
    }
    return {std::move(text)};
}
}
