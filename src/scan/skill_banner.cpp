#include "ui_anchor_observer.h"
#include "scan_samples.h"
#include "glossary.h"

namespace md {
static bool bannerCandidate(const Block& b, Rect view, bool ultimate) {
    if(b.ja==L"SPが足りません" || (ultimate && (b.ja==L"通常攻撃" || b.ja==L"戦闘スキル")))return false;
    if (b.kind != BlockKind::Ui || b.ja.size() < 2 || b.ja.contains(L'\n')) return false;
    auto band = skillAreas[ultimate ? 1 : 0].pixels(view);
    int y = b.box.y + b.box.h / 2;
    return y >= band.y && y < band.bottom() && b.box.x < band.right() &&
           (ultimate ? b.box.x >= band.x : b.box.right() > band.x);
}

static const Block* title(const Blocks& rows,Rect view,bool ultimate,bool translated){
    const Block* best=nullptr;
    auto distance=[&](Rect r){return abs(2*(r.x-view.x)+r.w-view.w);};
    for(auto& b:rows)
        if((!translated || !b.ko.empty()) && bannerCandidate(b,view,ultimate) &&
           (!best || distance(b.box)<distance(best->box)))best=&b;
    return best;
}

void SkillBanner::remember(const Blocks& shown,Rect view,bool ultimate,Clock::time_point now){
    if(auto best=title(shown,view,ultimate,true))displayed=*best;
    else displayed.reset();
    provisional.reset();
    confirmedAt=now;
    restored=false;
    expires={};
}

// Letters lost on a flash can be non-contiguous. Geometry alone is never
// evidence of identity. In particular two different damage types may have
// the same prefix and strength suffix.
static bool fragmentOf(std::wstring_view part,std::wstring_view full,bool detached){
    if(part.size()>=full.size())return false;
    if(full.starts_with(part) || (4*part.size()<3*full.size() && full.contains(part)))return true;
    if(detached)return false;
    if(full.ends_with(part))return true;
    if(full==L"通常攻撃")return part.starts_with(L"通") && part.find_first_of(L"0123456789")!=part.npos;
    if(part.size()<4)return false;
    for(auto c:full)if(!part.empty() && part.front()==c)part.remove_prefix(1);
    return part.empty();
}

bool SkillBanner::restore(Blocks& rows,Rect view,Clock::time_point now,bool ultimate){
    const bool detached=expires!=Clock::time_point{};
    if(!displayed || restored || now>(detached?expires:confirmedAt+500ms))return false;
    auto p=displayed->box;
    auto aligned=[&](const Block& b){
        auto r=b.box;
        return bannerCandidate(b,view,ultimate) && r.right()>p.x && p.right()>r.x &&
               abs(2*(r.y-p.y)+r.h-p.h)<=std::max(r.h,p.h);
    };
    if(std::ranges::none_of(rows,aligned))return false;
    for(auto& b:rows)if(aligned(b) && !fragmentOf(b.ja,displayed->ja,detached))return false;
    std::erase_if(rows,aligned);
    rows.push_back(*displayed);
    restored=true;
    return true;
}

// Allow a clipped name to grow around the same baseline. Identical text
// elsewhere is a new observation, even if it belongs to the same band.
static bool samePlate(Rect a,Rect b,bool extending){
    const int height=std::max(a.h,b.h);
    if(abs(2*(a.y-b.y)+a.h-b.h)>height || 2*std::min(a.h,b.h)<height)return false;
    if(extending)return 2*(std::min(a.right(),b.right())-std::max(a.x,b.x))>=std::min(a.w,b.w);
    return abs(a.x-b.x)<=height/2 && abs(a.right()-b.right())<=height/2;
}

bool SkillBanner::needsConfirmation(Blocks& rows,Rect v,Clock::time_point now,bool ultimate){
    auto current=title(rows,v,ultimate,false);
    if(!current){provisional.reset();return false;}
    const auto& text=current->ja;
    if((displayed && displayed->ja==text && samePlate(displayed->box,current->box,false)) ||
       text==L"通常攻撃" || text==L"戦闘スキル" || knownUiTerm(text)){
        provisional.reset();
        return false;
    }
    // Bound the gap between matching observations. The sibling can still
    // be waiting when this band has already been corroborated.
    if(provisional && now>=provisional->at && now-provisional->at<=600ms){
        bool extending=fragmentOf(provisional->text,text,false);
        if((provisional->text==text || extending) && samePlate(provisional->box,current->box,extending)){
            if(now==provisional->at)return true;
            provisional->at=now;
            if(extending){provisional->text=text;provisional->box=current->box;}
            return false;
        }
    }
    provisional.emplace(text,current->box,now);
    restore(rows,v,now,ultimate);
    return true;
}

Rect SkillWatch::activePlate(const Frame& f,Rect view,Clock::time_point now)const{
    auto layout=guideLayout(f,view);
    if(!actionStrip(layout))return {};
    const auto& band=layout==GuideLayout::Cinema?ultimate:banner;
    if(!band.displayed || band.expires!=Clock::time_point{})return {};
    if(now<band.confirmedAt || now-band.confirmedAt>500ms)return {};
    auto r=band.displayed->box;
    if(r.x<0 || r.y<0 || r.right()>f.w || r.bottom()>f.h)return {};
    return r;
}

// A cinematic flash washes out both the lettering and the surrounding scene.
bool washedOut(const Frame& f,Rect view,Rect plate){
    auto bright=[&](Rect r,int threshold){
        int count=0;
        for(int j=0;j<8;++j)for(int i=0;i<16;++i){
            auto p=f.pixels()[size_t(r.y+(2*j+1)*r.h/16)*f.w+r.x+(2*i+1)*r.w/32];
            count+=luminance(p)>=threshold;
        }
        return count;
    };
    return bright(view,160)>=82 && bright(plate,135)>=110;
}

Rect SkillWatch::flashRegion(const Frame& f,Rect view,Clock::time_point now)const{
    auto plate=activePlate(f,view,now);
    return plate.w && washedOut(f,view,plate)?plate:Rect{};
}

bool SkillWatch::changed(const Frame& f,Rect view,Clock::time_point now,const UiSnapshot* visible) {
    auto current=guideLayout(f,view);
    bool buttons=current==GuideLayout::Battle && compactCommands(f,view);
    bool dirty=seeded && (strip!=current || compact!=buttons);
    strip=current;
    compact=buttons;
    // Only a strong loss of title strokes bypasses the two-miss debounce.
    // A fast wipe can leave the guide intact for several more seconds.
    titleGone.reset();
    if(ultimate.displayed && current==GuideLayout::Cinema){
        auto r=ultimate.displayed->box;
        auto ink=f.hash(r,true);
        // Below the 12-row sampling grid, area filtering can put every
        // intact glyph below the outline sampler's brightness threshold.
        bool missing=std::ranges::count_if(ink,[](int value){return value>=105;})<12;
        if(missing && !flashRegion(f,view,now).w && !(r.h<12 && visible && visible->retainsPlate(f,r))){
            // Retire only the old publication, leaving a replacement's
            // independent confirmation in progress.
            titleGone=r;
            ultimate.displayed.reset();
        }
    }
    if(!dirty && !titleGone && now<next)return false;
    if(dirty || titleGone)next=now;
    for (size_t i = 0; i < skillAreas.size(); ++i) {
        auto ink = f.hash(skillAreas[i].pixels(view), true);
        dirty |= seeded && Frame::changed(baseline[i], ink, true);
        baseline[i] = ink;
    }
    seeded = true;
    return dirty || titleGone;
}

bool SkillWatch::retryMissingTitle(const Blocks& rows,Rect v) {
    // The independent movie strip can survive a dropped OCR batch. Use
    // the same two-miss rule as an entirely empty skill scan.
    if(!std::ranges::all_of(rows,[&](const Block& b){return guideRow(b.box,v);}))return false;
    absent();
    return !titleGone && (banner.displayed || ultimate.displayed) && !std::exchange(emptyOnce,true);
}

void SkillWatch::remember(const Blocks& shown,Rect v,Clock::time_point now){
    banner.remember(shown,v,false,now);
    ultimate.remember(shown,v,true,now);
}

bool SkillWatch::needsConfirmation(Blocks& rows,Rect v,Clock::time_point now){
    bool wait=banner.needsConfirmation(rows,v,now);
    return ultimate.needsConfirmation(rows,v,now,true) || wait;
}

// Replay-only seam used by tests_scene to exercise both banner recoveries.
// Live scans restore each band separately inside SkillBanner::needsConfirmation.
void SkillWatch::restore(Blocks& found, Rect v, Clock::time_point now) {
    banner.restore(found, v, now);
    ultimate.restore(found, v, now, true);
}
}
