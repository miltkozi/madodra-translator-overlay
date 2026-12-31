#pragma once
namespace md {
namespace {
// Only narrow the default cinematic band if the outer margins have no white
// lettering. A long line, custom ROI or bright background keeps the wide pass.
Rect cinematicBand(const Frame& f,Rect view,Rect band){
    Rect center=hud::dialogueCrop.pixels(view);
    const auto defaults=LayoutConfig{}.layout(true).regions;
    if(band!=united(defaults[0].pixels(view),defaults[1].pixels(view)))return band;
    auto pixels=f.pixels();
    int pad=std::max(1,view.h/25);
    for(int y=band.y;y<band.bottom();y+=2){
        auto row=pixels.data()+size_t(y)*f.w;
        auto white=[&](int start,int end){
            for(int x=start;x<end;x+=2){
                auto rgb=row[x];
                if((rgb&255)>190 && (rgb>>8&255)>190 && (rgb>>16&255)>190)return true;
            }
            return false;
        };
        if(white(band.x,center.x+pad) || white(center.right()-pad,band.right()))return band;
    }
    return center;
}
}
// The wide detector can merge a short reaction with a costume, omit it
// entirely, or stop at the first of two punctuation marks. Check the upper
// baseline even when the lower line or the speaker was already recognized.
void recoverStoryHead(const Frame& f,Rect view,Rect band,Blocks& rows,const ReadRegion& read){
    const int h=view.h/27,cy=view.y+view.h*831/1000;
    if(h<12 || cy-h<band.y || cy+h>band.bottom() || !storyKeys(f,view) ||
       !f.hasAdvanceDiamond(view,false))return;
    const auto upper=Rect{band.x,band.y,band.w,band.h/2};
    Block* first=nullptr;
    const Block* second=nullptr;
    for(auto& row:rows){
        if(!validStoryHeight(row.box,view) || !inside(row.box,band) || !japanese(row.ja))continue;
        if(!inside(row.box,upper)){second=&row;continue;}
        // Don't replace a split ruby baseline or a long sentence.
        if(first || !row.ruby.empty() || row.box.w>h*20)return;
        first=&row;
    }
    auto ink=storyBaselineInk(f,upper);
    if(!ink.w || ink.w>h*13 || abs(ink.y+ink.h/2-cy)>h/4)return;
    if(first){
        auto r=first->box;
        if(r.h<h*7/4 && r.w<ink.w+h*2 && r.x<=ink.x && r.right()>ink.right()+h/10)return;
    }
    // A short first line of a pair is left aligned. A standalone reaction
    // is centered. Keep distant highlights, cursors and guide labels out.
    bool paired=second && abs(second->box.x-ink.x)<h;
    if(!paired && abs(2*(ink.x-view.x)+ink.w-view.w)>h*2)return;
    const int pad=(paired?4:2)*h;
    Rect crop{ink.x-pad,cy-h,ink.w+2*pad,2*h};
    if(crop.x<band.x || crop.right()>band.right())return;
    Blocks retry;
    if(paired){
        // Retain fine kana detail, especially the size of つ versus っ.
        retry=read(f,crop);
    }else{
        OwnedFrame mask(crop.w,crop.h);
        for(int y=0;y<crop.h;++y)for(int x=0;x<crop.w;++x){
            auto p=f.pixels()[size_t(y+crop.y)*f.w+crop.x+x];
            int value=std::clamp((luminance(p)-125)*2,0,255);
            mask.data[size_t(y)*crop.w+x]=0xff000000u|uint32_t(value)*0x010101u;
        }
        retry=read(mask,mask.rect());
        for(auto& row:retry){
            row.box.x+=crop.x;
            row.box.y+=crop.y;
            row.lines={row.box};
        }
    }
    for(auto& row:retry){
        auto r=row.box;
        if(!validStoryHeight(r,view) || !inside(r,upper) || row.confidence<.65f ||
           !japanese(row.ja) || !row.ruby.empty() || r.w>ink.w+h*2 ||
           r.x>ink.x+h/8 || r.right()<ink.right()-h/8 || abs(r.y+r.h/2-cy)>h/3)continue;
        // A padded primary can straddle the midpoint and be assigned to
        // the lower bucket. Compare actual overlap with every detection.
        Block* match=nullptr;
        for(auto& old:rows){
            auto a=old.box;
            int dx=std::min(a.right(),r.right())-std::max(a.x,r.x);
            int dy=std::min(a.bottom(),r.bottom())-std::max(a.y,r.y);
            if(dx<=0 || dy<=0 || 3LL*dx*dy<std::min(int64_t(a.w)*a.h,int64_t(r.w)*r.h))continue;
            // A costume merge can even absorb the name as ruby. Such
            // invalid-height boxes never reach selectStory.
            if(match || (!old.ruby.empty() && validStoryHeight(a,view)))return;
            match=&old;
        }
        if(first && match!=first)continue;
        if(match && validStoryHeight(match->box,view) && japanese(match->ja)){
            auto a=match->box;
            bool oversized=a.h>=h*7/4 || a.w>=ink.w+2*h;
            auto canonical=[](Str s){
                std::replace(s.begin(),s.end(),L'！',L'!');
                std::replace(s.begin(),s.end(),L'？',L'?');
                return s;
            };
            auto original=canonical(match->ja),candidate=canonical(row.ja);
            // Compare the raw bounds, before uniting the retry with ink.
            bool covers=r.x<=ink.x && r.right()>=ink.right();
            if(candidate==original){
                bool tighter=oversized && r.w<=a.w && r.h<=a.h &&
                             (r.w<a.w || r.h<a.h) && row.confidence>=match->confidence;
                bool repairs=covers && (a.x>ink.x || a.right()<ink.right());
                if(!tighter && !repairs)continue;
                // Repair erase geometry without downgrading recognition.
                row.ja=match->ja;
                row.confidence=std::max(row.confidence,match->confidence);
            }else{
                if(!covers || row.confidence<.70f)continue;
                constexpr std::wstring_view terminal=L"!?…。」、";
                // Restore one terminal mark only when ink actually extends
                // past the original right edge. Padding is not missing ink.
                bool tail=ink.right()-a.right()>=std::max(2,h/32) &&
                          candidate.size()==original.size()+1 && candidate.starts_with(original) &&
                          terminal.contains(candidate.back());
                // A costume merge can invent kana after a complete sentence
                // in several empty character cells. This is not a valid text
                // span. Never shorten punctuation, even on an oversized box.
                bool costume=a.h>=h*7/4 && a.right()-ink.right()>=4*h &&
                             r.w<=ink.w+h && r.h<a.h && row.confidence>match->confidence &&
                             original.starts_with(candidate) && std::wstring_view(L"!?。").contains(candidate.back()) &&
                             scalarCount(original)>size_t(ink.w/h+1) &&
                             std::ranges::all_of(std::wstring_view(original).substr(candidate.size()),
                                [](wchar_t c){return c>=L'ぁ' && c<=L'ん';});
                if(!tail && !costume)continue;
                if(tail)row.ja=match->ja+row.ja.back();
            }
        }
        row.box=united(r,ink);
        row.lines={row.box};
        if(match)*match=std::move(row);
        else rows.push_back(std::move(row));
        std::ranges::sort(rows,{},[](const Block& b){return 2*b.box.y+b.box.h;});
        break;
    }
}

// A short first line can disappear in the wide detector pass even though
// its strokes are as tall as the longer line. Count separated ink bands
// before spending a single extra inference on the missing baseline.
struct FilmInk {
    std::vector<Rect> runs, faint;
    bool black=true;
};
static FilmInk filmInk(const Frame& f,Rect band){
    FilmInk ink;
    int black=0;
    const int gap=std::max(2,band.h/24);
    const int margin=std::max(1,band.h/24);
    auto append=[&](std::vector<Rect>& runs,Rect line){
        if(!runs.empty() && line.y-runs.back().bottom()<=gap)runs.back()=united(runs.back(),line);
        else runs.push_back(line);
    };
    for(int y=band.y;y<band.bottom();++y){
        auto row=f.pixels().data()+size_t(y)*f.w;
        // The bottom gutter can brighten gently towards the player controls.
        // Measure fades against the dark side margins on the same scanline.
        const int floor=std::min(luminance(row[band.x]),luminance(row[band.right()-1]));
        // Allow only three levels of compression noise. At a 6% fade
        // even the brightest parts of the letters can be below 15.
        const int faintThreshold=std::min(135,floor+4);
        int left=band.right(),right=0,bright=0,dark=0;
        int first=band.right(),last=0,background=0;
        for(int x=band.x;x<band.right();++x){
            int l=luminance(row[x]);
            if((row[x]&0x00e0e0e0u)==0)++background;
            else if(x<band.x+margin || x>=band.right()-margin || y<band.y+margin || y>=band.bottom()-margin)
                ink.black=false;
            dark+=l<95;
            // Keep faint strokes and punctuation even if the strong-line
            // probe below would discard the whole row.
            if(l<faintThreshold)continue;
            first=std::min(first,x);
            last=x+1;
            if(l<135)continue;
            left=std::min(left,x);
            right=x+1;
            ++bright;
        }
        black+=background;
        if(background*2<band.w)ink.black=false;
        if(last>first)append(ink.faint,{first,y,last-first,1});
        if(dark*2>=band.w && bright>=std::max(2,band.w/700))append(ink.runs,{left,y,right-left,1});
    }
    // A pointer tip at the upper crop edge can produce a tiny third run.
    std::erase_if(ink.runs,[&](Rect r){return r.h<band.h/8;});
    if(10LL*black<9LL*band.w*band.h)ink.black=false;
    return ink;
}
static Rect missingFilmLine(const Frame& f,Rect band,const Blocks& rows,const FilmInk& ink){
    const auto& runs=ink.runs;
    if(runs.size()!=2 || std::min(runs[0].h,runs[1].h)*3<2*std::max(runs[0].h,runs[1].h))return {};
    for(auto r:runs){
        if(r.h<band.h/7 || r.w<r.h || abs(2*(r.x-band.x)+r.w-band.w)>band.w/5)return {};
    }
    auto missing=[&](Rect r){
        return std::ranges::none_of(rows,[&](const Block& b){
            return validStoryHeight(b.box,f.view()) && abs(b.box.y+b.box.h/2-r.y-r.h/2)<r.h/2 &&
                   subtitleCandidate(f,f.view(),b);
        });
    };
    if(missing(runs[0])==missing(runs[1]))return {};
    auto r=missing(runs[0])?runs[0]:runs[1];
    int pad=std::min(r.h/3,(runs[1].y-runs[0].bottom())/2);
    int left=std::max(band.x,r.x-r.h),top=std::max(band.y,r.y-pad);
    return {left,top,std::min(band.right(),r.right()+r.h)-left,std::min(band.bottom(),r.bottom()+pad)-top};
}

static void recoverFilmLine(const Frame& f,Rect band,Blocks& rows,const FilmInk& ink,
                            const std::function<Blocks(const Frame&)>& retry){
    auto r=missingFilmLine(f,band,rows,ink);
    if(!r.w)return;
    OwnedFrame mask(r.w,r.h);
    for(int y=0;y<r.h;++y)for(int x=0;x<r.w;++x){
        auto p=f.pixels()[size_t(r.y+y)*f.w+r.x+x];
        auto v=std::clamp((luminance(p)-74)*2,0,255);
        mask.data[size_t(y)*r.w+x]=0xff000000u|uint32_t(v)*0x010101u;
    }
    auto view=f.view();
    for(auto& line:retry(mask)){
        auto& box=line.box;
        box.x+=r.x;box.y+=r.y;
        if(!validStoryHeight(box,view) || !inside(box,r) || !subtitleCandidate(f,view,line))continue;
        auto overlap=[&](Rect other){
            int common=std::min(other.right(),box.right())-std::max(other.x,box.x);
            return validStoryHeight(other,view) && common*2>=std::min(other.w,box.w) &&
                   abs(other.y+other.h/2-box.y-box.h/2)<std::min(other.h,box.h)/2;
        };
        // Include earlier hits from this retry. A height-rejected detection
        // cannot own the baseline or prevent a valid replacement.
        if(std::ranges::any_of(rows,[&](const Block& old){
            return validStoryHeight(old.box,view) && subtitleCandidate(f,view,old) &&
                   (overlap(old.box) || std::ranges::any_of(old.lines,overlap));
        }))continue;
        line.lines={box};
        for(auto& ruby:line.ruby){ruby.x+=r.x;ruby.y+=r.y;}
        rows.push_back(std::move(line));
    }
    std::ranges::sort(rows,{},[](const Block& b){return b.box.y;});
}

void recoverFilmLine(const Frame& f,Rect band,Blocks& rows,const std::function<Blocks(const Frame&)>& retry){
    recoverFilmLine(f,band,rows,filmInk(f,band),retry);
}

namespace ocr_detail {
bool selectSubtitles(const Frame& f,Rect view,const LayoutConfig& cfg,std::wstring_view tier,std::optional<Block>& body,
                     const std::function<Blocks(const Frame&,Rect,bool)>& read){
    const auto band=cfg.regions[1].pixels(view);
    const bool movie=f.movie(view);
    const bool film=!movie && f.film(view,false);
    const bool defaultBand=!movie && band==LayoutConfig{}.layout(false,true).regions[1].pixels(view);
    const auto ink=(film || defaultBand)?filmInk(f,band):FilmInk{};
    auto pass=[&](bool wide){
        auto rows=read(f,band,wide);
        if(film)recoverFilmLine(f,band,rows,ink,[&](const Frame& mask){return read(mask,mask.rect(),false);});
        std::optional<Block> name;
        body.reset();
        return selectStory(f,view,cfg,{},rows,name,body);
    };
    if(!defaultBand || !ink.black ||
       (tier!=L"5S" && tier!=L"v6S" && tier!=L"v6M"))return pass(true);
    // A flat level-16 gutter can fail the stricter film probe. Suppress
    // blank reads there too, but reserve narrow detection for confirmed film.
    if(ink.faint.empty()){body.reset();return true;}
    // Require one or two distinct baselines at both thresholds. A fade,
    // tiny reaction or merged pair needs the original wide detector.
    if(!film || ink.runs.empty() || ink.runs.size()>2 || ink.faint.size()!=ink.runs.size() ||
       std::ranges::any_of(ink.faint,[&](Rect r){return r.h>band.h*2/5;}))return pass(true);
    if(!pass(false) || !body || body->lines.size()!=ink.runs.size())return pass(true);
    // Check accepted lines after recovery, including dim terminal marks.
    // A wider second line cannot cover a clipped first line.
    for(size_t i=0;i<ink.runs.size();++i){
        auto run=ink.runs[i],faint=ink.faint[i],box=body->lines[i];
        if(abs(box.y+box.h/2-run.y-run.h/2)>=run.h/2 ||
           faint.y<box.y-1 || faint.bottom()>box.bottom()+1 ||
           faint.x<box.x || faint.right()>box.right())return pass(true);
    }
    return true;
}
}
}
