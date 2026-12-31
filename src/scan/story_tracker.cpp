#include "story_tracker.h"
#include "config.h"
#include "scan_samples.h"
#include "ui_ocr.h"

namespace md {
// Measure both frames at the same stroke and gap locations, even when
// the background brightens past the threshold used to select the strokes.
static std::pair<int,int> narrationLevels(const StoryInk& head, const Frame& frame) {
    auto light = frame.hash(head.region, false);
    int strokes=0, gaps=0, ink=0, spaces=0;
    for (size_t i=0;i<head.samples.size();++i) {
        if (head.samples[i]>=120) { strokes+=light[i]; ++ink; }
        if (!head.samples[i]) { gaps+=light[i]; ++spaces; }
    }
    if (ink<24 || spaces<24) return {};
    return {strokes/ink-gaps/spaces, gaps/spaces};
}

// Compare old bright strokes only: extending the line adds ink, but does not
// remove the initial glyphs. Use the OCR baseline, not an empty ROI margin.
bool StoryInk::lost(const Frame& frame, bool checkContrast) const {
    if (!region.w) return false;
    auto fresh = checkContrast?frame.narrationHash(region):frame.hash(region,true);
    int ink = 0, gone = 0;
    for (size_t i = 0; i < samples.size(); ++i) {
        if (samples[i] < 120) continue;
        ++ink;
        // Enter at 120, release below 85 with a substantial drop.
        // A stationary stroke near either boundary remains latched.
        gone += fresh[i]<85 && int(samples[i])-fresh[i]>=46;
    }
    if (ink >= 24 && gone * 100 >= ink * 46) return true;
    // A fade to a brighter scene keeps the old glyph positions bright.
    // Compare them to the original gaps, which are now equally bright.
    if (!checkContrast || baselineContrast<=0) return false;
    const auto [contrast, background]=narrationLevels(*this,frame);
    return background>145 && contrast<20 && contrast*2<=baselineContrast;
}

void TitleInk::remember(const Frame& f,const Block& row){
    // New dialogue can appear while the same title is fading. Do not
    // rebase the original glyphs on a partially transparent frame.
    if(caption==row.ja && width==f.w && height==f.h && strokes.size()>=8)return;
    width=f.w;height=f.h;
    caption=row.ja;
    auto r=row.box;
    strokes.clear();
    strong=false;
    if(r.x<0 || r.y<0 || r.w<=0 || r.h<=0 || r.right()>f.w || r.bottom()>f.h)return;
    std::array<int,6> columns{};
    const int step=std::max(1,r.h/32),gap=std::max(1,r.h/14);
    auto pixels=f.pixels();
    for(int y=r.y;y<r.bottom();y+=step)for(int x=r.x+gap;x<r.right();x+=step){
        size_t i=size_t(y)*f.w+x;
        auto p=pixels[i];
        int red=p>>16&255,green=p>>8&255,blue=p&255;
        if(red<115 || red-blue<22 || red-green<4 || green-blue<8)continue;
        int contrast=luminance(p)-luminance(pixels[i-gap]);
        if(contrast>=40)strokes.push_back({i,i-gap,contrast});
        if(contrast>=60)++columns[(x-r.x)*6/r.w];
    }
    // A ceiling edge or the last bright letter of a fading heading
    // cannot seed a fresh baseline across the entire name.
    // At 320 px a whole glyph is only a few source samples wide.
    int required=std::clamp(scaledInt(f.w,1,320),1,3);
    strong=strokes.size()>=8 && std::ranges::count_if(columns,[](int n){return n>=2;})>=required;
}
bool TitleInk::lost(const Frame& f,int percent)const{
    if(strokes.size()<8)return false;
    if(width!=f.w || height!=f.h)return true;
    auto pixels=f.pixels();
    int64_t baseline=0,remaining=0;
    for(auto [ink,gap,contrast]:strokes){
        if(ink>=pixels.size())return true;
        baseline+=contrast;
        remaining+=std::clamp(luminance(pixels[ink])-luminance(pixels[gap]),0,contrast);
    }
    return remaining*100<baseline*percent;
}

void StoryDisplay::rememberInk(const Frame& frame, Rect) {
    heads = {};
    remainingLines.clear();
    centered = false;
    auto heading=std::ranges::find(layer,BlockKind::EpisodeTitle,&Block::kind);
    if(heading==layer.end())title={};
    else title.remember(frame,*heading);
    for (auto& b : layer) {
        if (b.kind != BlockKind::Speaker && b.kind != BlockKind::Dialogue) continue;
        auto r = b.lines.empty() ? b.box : b.lines.front();
        if (b.kind == BlockKind::Dialogue) {
            centered = b.narration;
            // A repeated opening word or unchanged first row must not keep
            // the old ending alive. Only track ink that has already appeared.
            if(!centered){
                if(r.w>3*r.h){
                    Rect tail{r.x+3*r.h,r.y,r.w-3*r.h,r.h};
                    remainingLines.push_back({tail,frame.hash(tail,true)});
                }
                for(size_t i=1;i<b.lines.size();++i)
                    remainingLines.push_back({b.lines[i],frame.hash(b.lines[i],true)});
            }else{
                for(size_t i=1;i<b.lines.size();++i){
                    remainingLines.push_back({b.lines[i],frame.narrationHash(b.lines[i])});
                }
            }
            r.w = std::min(r.w, 3 * r.h);
        }
        auto& head=heads[size_t(b.kind)];
        const bool narration=b.kind==BlockKind::Dialogue && centered;
        head={r,narration?frame.narrationHash(r):frame.hash(r,true)};
        if(narration)head.baselineContrast=narrationLevels(head,frame).first;
    }
}

bool StoryDisplay::retireTitle(const Frame& f,Clock::time_point now){
    // Retire the vanished heading without waiting for the typewriter
    // debounce or clearing the unchanged speaker and dialogue beneath it.
    // A bounded scan may seed the title during fade-in. Retire at the
    // visible fade edge even when that first sample was slightly dim.
    if(!title.lost(f,45))return false;
    std::erase_if(layer,[](const Block& b){return b.kind==BlockKind::EpisodeTitle;});
    retiredTitle=std::exchange(title,TitleInk{});
    titleRetry=now+800ms;
    displayed=identity(layer);
    return true;
}

void StoryDisplay::preserveTitle(const Frame& f,Blocks& rows,Clock::time_point now)const{
    // OCR can still read the outgoing text on a diamond-triggered scan.
    // A different high-contrast heading may appear during the cooldown.
    if(now<titleRetry)std::erase_if(rows,[&](const Block& row){
        if(row.kind!=BlockKind::EpisodeTitle)return false;
        if(retiredTitle.matches(row.ja))return retiredTitle.lost(f,65);
        TitleInk candidate;
        candidate.remember(f,row);
        return !candidate.fresh();
    });
    if(std::ranges::find(rows,BlockKind::EpisodeTitle,&Block::kind)!=rows.end() || !title.present(f))return;
    for(const auto& b:layer)if(b.kind==BlockKind::EpisodeTitle)rows.push_back(b);
}

bool StoryDisplay::replaced(const Frame& frame) const {
    return heads[size_t(BlockKind::Speaker)].lost(frame) || heads[size_t(BlockKind::Dialogue)].lost(frame,centered) ||
           std::ranges::any_of(remainingLines,[&](const StoryInk& line){return line.lost(frame,centered);});
}

// The speaker and both rows can slide together as the dialogue plate
// opens. Only transfer a translation if a single small displacement
// registers all its original strokes, including the last line.
bool StoryDisplay::followMotion(const Frame& f){
    auto view=f.view();
    if(centered || showingFilm || !heads[size_t(BlockKind::Speaker)].region.w || !heads[size_t(BlockKind::Dialogue)].region.w ||
       remainingLines.empty() || (!storyKeys(f,view) && !f.hasAdvanceDiamond(view,showingCinema)))return false;
    auto moved=[](Rect r,int x,int y){r.x+=x;r.y+=y;return r;};
    auto fits=[&](Rect r){return r.x>=0 && r.y>=0 && r.right()<=f.w && r.bottom()<=f.h;};
    auto& head=heads[size_t(BlockKind::Dialogue)];
    const auto pixels=f.pixels();
    const int radius=std::clamp(head.region.h/4,2,std::max(2,view.h/72));
    int best=0,dx=0,dy=0;
    // Search sparse cores first. Hash only the best common displacement.
    std::vector<Point> cores;
    for(int j=0;j<24;++j)for(int i=0;i<96;i+=2){
        if(head.samples[j*96+i]<150)continue;
        auto r=head.region;
        cores.push_back({r.x+(2*i+1)*r.w/192,r.y+(2*j+1)*r.h/48});
    }
    if(cores.size()<16)return false;
    for(int y=-radius;y<=radius;++y)for(int x=-radius;x<=radius;++x){
        if(!fits(moved(head.region,x,y)))continue;
        int hits=0;
        for(auto pt:cores)hits+=luminance(pixels[size_t(pt.y+y)*f.w+pt.x+x])>172;
        if(hits>best){best=hits;dx=x;dy=y;}
    }
    if((!dx && !dy) || size_t(best)*4<cores.size()*3)return false;
    auto registered=[&](StoryInk ink){
        ink.region=moved(ink.region,dx,dy);
        return fits(ink.region) && !ink.lost(f);
    };
    if(!std::ranges::all_of(heads,registered) || !std::ranges::all_of(remainingLines,registered))return false;
    for(const auto& b:layer)if(b.kind<=BlockKind::Dialogue){
        auto safe=[&](Rect r){return fits(moved(r,dx,dy));};
        if(!safe(b.box) || !std::ranges::all_of(b.lines,safe) || !std::ranges::all_of(b.ruby,safe))return false;
    }
    for(auto& b:layer)if(b.kind<=BlockKind::Dialogue){
        b.box=moved(b.box,dx,dy);
        for(auto& r:b.lines)r=moved(r,dx,dy);
        for(auto& r:b.ruby)r=moved(r,dx,dy);
    }
    for(auto& h:heads)h.region=moved(h.region,dx,dy);
    for(auto& h:remainingLines)h.region=moved(h.region,dx,dy);
    return true;
}

// Four dialogue quadrants keep a single newly typed kana visible in a wide ROI.
Signature storyHashes(const Frame& f, Rect view, const LayoutConfig& cfg) {
    Signature sig{};
    if(cfg.subtitles){
        const auto profile=inputProfile(f);
        auto r=profile.movie && profile.touch?mobileSubtitlePill(f,view,profile.keyboard):Rect{};
        if(r.w && r==cfg.regions[1].pixels(view)){
            // Keep a fixed sampling grid as the measured edges move by a
            // pixel. Average only the light stroke contribution, including
            // antialiased pink. Neither video flank contributes to the hash.
            const int cell=std::max({1,view.h/110,(view.w+287)/288});
            const int cols=(view.w+cell-1)/cell;
            auto& hash=sig[1];
            const auto pixels=f.pixels();
            // Normalize accepted strokes against the dark plate. A dim glyph
            // has the same weight as a white one, and empty cells stay zero.
            const int rows=std::min(r.h,int(hash.size())/cols);
            for(int j=0;j<rows;++j){
                int y0=r.y+j*r.h/rows,y1=r.y+(j+1)*r.h/rows;
                for(int i=(r.x-view.x)/cell;view.x+i*cell<r.right();++i){
                    int x0=view.x+i*cell,sum=0;
                    for(int y=y0;y<y1;++y)for(int x=std::max(x0,r.x);x<std::min(x0+cell,r.right());++x)
                        sum+=luminance(pixels[size_t(y)*f.w+x])>115;
                    hash[j*cols+i]=uint8_t(255*sum/(cell*(y1-y0)));
                }
            }
            return sig;
        }
    }
    for (size_t i = 0; i < 4; ++i) {
        if ((i == 2 && !cfg.choices) || (i == 3 && !cfg.episode)) continue;
        auto r = cfg.regions[i].pixels(view);
        if(cfg.subtitles && i!=1)continue;
        if (i != 1) {
            sig[i] = i==3?f.episodeHash(r):f.hash(r,true);
            continue;
        }
        for (int j = 0; j < 4; ++j) {
            int x = j % 2 ? r.w / 2 : 0, y = j / 2 ? r.h / 2 : 0;
            int width = j % 2 ? r.w - x : r.w / 2, height = j / 2 ? r.h - y : r.h / 2;
            // Pink antialiased text on a black bar lacks the bright pill outline.
            bool bar=cfg.subtitles && r==letterboxBand.pixels(view);
            sig[j ? 3 + j : 1] = f.hash({r.x + x, r.y + y, width, height}, true,true,bar,cfg.subtitles && !bar,bar);
        }
    }
    if(!cfg.subtitles)sig[7] = f.narrationHash(narrationBand.pixels(view));
    return sig;
}

static bool dialogueInkChanged(const Frame::Hash& a,const Frame::Hash& b){
    // A single sample suffices at the edge of a blank interval. After
    // a pause within a line, count newly lit cells before the faint
    // antialiased strokes reach the ordinary per-cell motion threshold.
    auto occupied=[](const Frame::Hash& band){return std::ranges::count_if(band,[](uint8_t c){return c!=0;});};
    auto before=occupied(a),after=occupied(b);
    return (!before)!=(!after) || std::abs(after-before)>=5;
}

bool different(const Signature& a, const Signature& b, bool title, bool center) {
    for (size_t i = 0; i < a.size() - (center ? 0 : 1); ++i) {
        // Ignore a few shimmering pixels around the speaker and title.
        if (i==0 || i==3) {
            if(i==3 && title && a[i].front()!=b[i].front())return true;
            // With no gold ink in either title sample, these cells are scenery.
            if ((i==0 || (title && a[i].front())) && changedCells(a[i],b[i])>42) return true;
        } else if (Frame::changed(a[i], b[i], true)) return true;
        else if ((i==1 || (i>=4 && i<=6)) && dialogueInkChanged(a[i],b[i])) return true;
    }
    return false;
}

void StoryTracker::acceptVerified(const Signature& next,NarrationScan mode){
    // A lower-only OCR retry never examined the center. Leave its accepted
    // baseline intact so the next observation can detect an arriving title.
    std::copy_n(next.begin(),next.size()-(mode==NarrationScan::Skip),story.begin());
}

StoryTracker::Observation StoryTracker::observeFrame(const Frame& frame,Rect view,const LayoutConfig& layout,
        Clock::time_point now,bool force,bool watchCenter,bool provisional,bool subtitleBar){
    return observeSignature(storyHashes(frame,view,layout),layout,now,force,watchCenter,provisional,subtitleBar);
}

StoryTracker::Observation StoryTracker::observeSignature(const Signature& next,const LayoutConfig& layout,
        Clock::time_point now,bool force,bool watchCenter,bool provisional,bool subtitleBar){
    const bool invalidated=observeStory(next,now,force,watchCenter);
    if(provisional && !storyPending)dirtyStory(now);
    if(layout.subtitles && subtitleBar){
        centerPending=false;
        // Only measured movie gutters have a zero background.
        if(storyPending && std::ranges::all_of(next,[](const Frame::Hash& band){
            return std::ranges::all_of(band,[](uint8_t cell){return cell==0;});
        })){
            cancelPending();
            display.commit({},now);
            return {true,true};
        }
    }
    return {invalidated,false};
}

bool StoryTracker::confirmRead(const Blocks& rows,bool centered,NarrationScan pass,const Frame& frame,
                               Rect view,const LayoutConfig& layout,bool cinema,Clock::time_point now){
    const bool dialogue=!centered && !cinema && !layout.subtitles;
    const bool unmarked=dialogue && !frame.hasAdvanceDiamond(view,cinema);
    // Only a nameplate (possibly accompanied by the episode title) can
    // spend this retry. Empty beats use confirmEmpty's own deadline.
    if(dialogue && !unmarked && bodyRetryAt==Clock::time_point{} &&
       std::ranges::any_of(rows,[](const Block& b){return b.kind==BlockKind::Speaker;}) &&
       std::ranges::all_of(rows,[](const Block& b){return b.kind==BlockKind::Speaker || b.kind==BlockKind::EpisodeTitle;}) &&
       storyKeys(frame,view)){
        auto band=layout.regions[1].pixels(view);
        band.h/=2;
        if(storyBaselineInk(frame,band).w){
            bodyRetryAt=now+80ms;
            dirtyStory(now);
            return false;
        }
    }
    return !holdIncomplete(rows,unmarked,now) && acceptStoryRead(rows,centered,pass,now);
}

bool StoryTracker::observeStory(const Signature& next, Clock::time_point now, bool force, bool watchCenter) {
    bool lower=force || different(next,story,true,false);
    bool center=force || Frame::changed(next[7],story[7],true);
    if (lower) {
        bracketUntil={};
        // The deadline also marks a consumed retry. Titles, speaker
        // animations, choices and forced observations cannot rearm it.
        if(bodyRetryAt!=Clock::time_point{}){
            for(int i:{1,4,5,6}){
                if(Frame::changed(next[i],story[i],true) || dialogueInkChanged(next[i],story[i])){
                    bodyRetryAt={};
                    break;
                }
            }
        }
        display.emptyOnce=false;
        dirtyStory(now);
        // Keep the growth deadline through balanced churn as glyphs move
        // into place. Only a clear loss of ink cancels it early.
        int added=0,lost=0;
        for(int i:{1,4,5,6})for(size_t k=0;k<story[i].size();++k){
            added+=!story[i][k] && next[i][k];
            lost+=story[i][k] && !next[i][k];
        }
        if(force || (lost>=5 && lost>added*2))lastGrowth=retryAfter={};
        else if(added>=5 && added>lost*2 && !force)lastGrowth=now;
        lowerEmpty=false;
    }
    if (center) {
        ++centerGeneration;
        if (display.centered) display.emptyOnce=false;
        centerStable=now;
        centerPending=true;
    }
    // Center animation must not advance the lower OCR baseline. A few
    // replaced cells per poll can add up to an entirely different line.
    if(lower){
        for(int i:{0,1,2,4,5,6})story[i]=next[i];
        if(force || story[3].front()!=next[3].front() || changedCells(story[3],next[3])>42)
            story[3]=next[3];
    }
    if(center)story[7]=next[7];
    return lower || (watchCenter && center);
}

Clock::time_point StoryTracker::nextStoryWake(Clock::time_point captured, const ScanPolicy& layout) const {
    const int delay = display.delay(layout.debounce);
    if (storyPending) {
        if(captured<bodyRetryAt)return bodyRetryAt;
        if(captured<retryAfter)return retryAfter;
        if(captured<bracketUntil)return bracketUntil;
        // Probe the diamond once at its earliest deadline, then keep polling
        // for it until the ordinary typewriter deadline. A miss always uses
        // the independent empty-frame confirmation interval.
        bool probe = !display.emptyOnce && !layout.subtitles && captured < stable + diamondSettle;
        auto due = stable + storyDelay(delay, probe, layout.subtitles && !display.emptyOnce);
        if(!display.emptyOnce){
            if(layout.subtitles)due=std::min(due,firstDirty+subtitleCap);
            else if(stable>firstDirty && captured<firstDirty+diamondCap)due=std::min(due,firstDirty+diamondCap);
            else due=std::min(due,std::max(firstDirty+dialogueCap,lastGrowth+std::chrono::milliseconds(delay)));
        }
        if (captured < due) return due;
    } else if (centerPending && lowerEmpty) {
        auto due = centerStable + std::chrono::milliseconds(delay);
        if (captured < due) return due;
    }
    return Clock::time_point::max();
}

std::optional<NarrationScan> StoryTracker::storyPass(Clock::time_point now, int debounce, bool diamond, bool subtitles) const {
    const int delay=display.delay(debounce);
    if(storyPending && now<bodyRetryAt)return {};
    if(storyPending && !diamond && (now<bracketUntil || now<retryAfter))return {};
    const auto cap=subtitles?subtitleCap:diamond?diamondCap:dialogueCap;
    // Auto-advance can replace the speaker without ever showing a diamond.
    // Bound a continuously growing turn, leaving its provisional OCR to
    // the same completion check as an unclosed quotation.
    bool typing=!diamond && !subtitles && now-firstDirty<1s && now-lastGrowth<std::chrono::milliseconds(delay);
    if (storyPending && (display.emptyOnce || typing || now-firstDirty<cap) &&
        !storyReady(now-stable,delay,diamond && !display.emptyOnce,subtitles && !display.emptyOnce)) return {};
    // The joint pass still reads the lower band first. Only a confirmed
    // empty lower band permits the independent center timer to drive a scan.
    if (centerPending && (storyPending || lowerEmpty) && storyReady(now-centerStable,delay,false))
        return NarrationScan::Confirmed;
    if (storyPending) return NarrationScan::Skip;
    return {};
}

std::optional<NarrationScan> StoryTracker::storyPass(const Frame& frame,Rect view,const ScanPolicy& layout,
                                                   bool cinema,Clock::time_point now)const{
    bool diamond=storyPending && !display.emptyOnce && !layout.subtitles &&
                 (now-stable>=diamondSettle || now-firstDirty>=diamondCap) && frame.hasAdvanceDiamond(view,cinema);
    return storyPass(now,layout.debounce,diamond,layout.subtitles);
}

void StoryTracker::retryTranslation(bool centered,Clock::time_point now){
    dirtyStory(now);
    // acceptStoryRead consumed both observations. Re-arm the center even
    // when the intertitle did not change while the server was unavailable.
    if(centered){
        centerPending=true;
        centerStable=now;
    }
}

bool StoryTracker::acceptStoryRead(const Blocks& rows,bool centered,NarrationScan pass,Clock::time_point now){
    retryAfter={};
    consumePass(pass);
    // A title can precede an intertitle by several ticks.
    lowerEmpty=centered || std::ranges::all_of(rows,[](const Block& b){return b.kind==BlockKind::EpisodeTitle;});
    if(lowerEmpty && display.centered && pass==NarrationScan::Skip){
        centerPending=true;
        return false;
    }
    if(!display.confirmEmpty(rows.empty()))return true;
    if(display.centered){
        centerPending=true;
        centerStable=now;
    }else{
        dirtyStory(now);
    }
    return false;
}

bool StoryTracker::refreshGuides(const Frame& frame, Rect view, bool enabled, Cache& cache, Clock::time_point now,const TranslationKeys& keys) {
    auto strip=enabled?guideLayout(frame,view):GuideLayout::None;
    if(!playerStrip(strip) && frame.film(view))strip=GuideLayout::None;
    bool changed=false;
    if(strip!=guideStrip || strip==GuideLayout::None){
        guideCheck={};
        changed=!guides.empty();
        guides.clear();
        guideStrip=strip;
    }
    if(strip!=GuideLayout::Story && strip!=GuideLayout::ShortStory && !playerStrip(strip))return changed;
    size_t count=playerStrip(strip)?playerSlots(strip).size():strip==GuideLayout::Story?5:3;
    if(guides.size()==count || (guideCheck!=Clock::time_point{} && now-guideCheck<120ms))return changed;
    guideCheck=now;
    // Confirm each slot once. A transient flare can hide arbitrary subsets.
    for(auto& next:storyGuides(frame,view,&cache,keys)){
        if(std::ranges::find(guides,next.box.x,[](const Block& b){return b.box.x;})!=guides.end())continue;
        guides.push_back(std::move(next));
        changed=true;
    }
    std::ranges::sort(guides,{},[](const Block& b){return b.box.x;});
    return changed;
}

bool StoryTracker::retireLine(const Frame& frame,Clock::time_point now){
    if(!display.replaced(frame))return false;
    if(display.followMotion(frame))return true;
    // Speaker and dialogue are independent of the upper-left heading.
    Blocks remaining;
    display.retireTitle(frame,now);
    display.preserveTitle(frame,remaining,now);
    display.commit(StoryDisplay::identity(remaining),now);
    if(!remaining.empty()){
        display.layer=std::move(remaining);
        display.heads={};
        display.remainingLines.clear();
        display.centered=false;
    }
    dirtyStory(now);
    return true;
}

bool StoryTracker::expireStoryLayout(bool film, bool cinema, Clock::time_point now) {
    if (display.layer.empty() ||
        (display.showingFilm == film && display.showingCinema == (cinema && !film))) return false;
    if(display.showingFilm && !film)display.filmExitUntil=now+3s;
    display.commit({}, now);
    bracketUntil=bodyRetryAt={};
    dirtyStory(now);
    return true;
}
}
