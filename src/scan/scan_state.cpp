#include "scan_state.h"
#include "ui_ocr.h"

namespace md {
UiSnapshot::Samples UiSnapshot::sample(const Frame& f, Rect r) {
    Samples result{};
    auto pixels = f.pixels();
    for (int j = 0; j < 12; ++j) {
        auto row = pixels.data() + (r.y + (2 * j + 1) * r.h / 24) * f.w + r.x;
        for (int i = 0; i < 48; ++i) {
            auto p = row[(2 * i + 1) * r.w / 96];
            result[j * 48 + i] = uint8_t(luminance(p));
        }
    }
    return result;
}

void UiSnapshot::begin(const Frame& f, const Frame::Hash& hash, const Blocks& found) {
    screen = hash;
    boxes.clear();
    visible.clear();
    changedLabels.clear();
    growth = replaced = false;
    auto view = viewport(f.w, f.h);
    panel = gachaMenu(f,view) || guideLayout(f,view)==GuideLayout::Corridor ? Rect{} : f.speechPanel(view);
    front = foreground(f, view);
    map=mapHud(f,view);
    strip=guideLayout(f,view);
    banner.reset();
    if (strip!=GuideLayout::Corridor && gachaMenu(f, view)) banner = BannerPage::read(f, view);
    exchangeGrid=std::ranges::any_of(found,[](const Block& row){return row.ja==L"交換所";}) &&
                 std::ranges::any_of(found,[](const Block& row){return row.ja==L"まとめて交換";});
    rankTitle.reset();
    if(std::ranges::any_of(found,[&](const Block& b){return rankDescription(b,view);})){
        auto heading=std::ranges::find_if(found,[&](const Block& b){return rankHeading(b,view);});
        if(heading!=found.end()){
            rankTitle=heading->box;
            rankInk=sample(f,*rankTitle);
        }
    }
    party.reset();
    collection.reset();
    // The selected party may be English-only and omitted from translated boxes.
    for (const auto& b : found) {
        if(strip==GuideLayout::Home && b.ja==L"受取"){
            collection=b.box;
            collectionInk=sample(f,b.box);
        }
        if (!b.ja.contains(L"編成") && !b.ja.contains(L"パーテ") && !b.ja.contains(L"Party")) continue;
        auto r = b.box;
        if (r.y >= view.y + view.h * .40 && r.y < view.y + view.h * .46)
            party = Roi{.508,.421,.032,.030}.pixels(view);
        if (r.y >= view.y + view.h * .50 && r.y < view.y + view.h * .56)
            party = Roi{.753,.518,.032,.032}.pixels(view);
    }
    if (party) partyInk = sample(f, *party);
    selected = commandSelection(f, view);
    // A guide-only overlay survives a Tab switch. Only a layer with
    // an actual moving action label needs to be dismissed immediately.
    bool hasAction=std::ranges::any_of(found,[&](const Block& row){return actionBanner(row.box,view);});
    underline=hasAction && (strip==GuideLayout::Tab || strip==GuideLayout::SingleTab)?
        underlinedCommand(f,view):CommandSelection::None;
    selectionChanged = partyChanged = false;
    // Every visible label needs its own disappearance baseline. Bound
    // the cost of optional neighbor probes separately for busy inventories.
    boxes.reserve(found.size());
    for (size_t index=0;index<found.size();++index) {
        const auto& block = found[index];
        // Movie guides are fixed. Verify their keycaps independently of
        // the rapidly changing camera behind the translucent strip.
        if(strip==GuideLayout::Cinema && guideRow(block.box,view))continue;
        auto baseline = [&](Rect r) {
            boxes.push_back({index, r, sample(f, r), {}});
            if(index>=64)return;
            auto& tiles = boxes.back().neighbors;
            int h = std::max({8, f.h / 55, r.h});
            // Keep the original box for disappearance. Tile empty space separately
            // so a single growing line isn't diluted by the rest of the panel.
            auto watch = [&](Rect strip) {
                int end = std::min(f.w, strip.right()), bottom = std::min(f.h, strip.bottom());
                for (int y = strip.y; y < bottom && tiles.size() < 80; y += h)
                    for (int x = strip.x; x < end && tiles.size() < 80; x += h) {
                        Rect tile{x, y, std::min(h, end - x), std::min(h, bottom - y)};
                        if (tile.w < h / 2 || tile.h < h / 2) continue;
                        int edges = f.strokeCount(tile);
                        if (edges < 15) tiles.push_back({tile, edges});
                    }
            };
            watch({r.right(), r.y, f.w / 5, r.h});
            watch({r.x, r.bottom(), r.w + f.w / 5, 2 * h});
            int left = std::max(0, r.x - 3 * h);
            watch({left, r.y, r.x - left, r.h + 2 * h});
        };
        if (block.lines.empty())
            baseline(block.box);
        else
            for (auto r : block.lines) baseline(r);
    }
}

std::optional<Blocks> UiSnapshot::retireChanged(){
    if(changedLabels.empty() || visible.empty())return {};
    auto changed=[&](size_t index){return std::ranges::binary_search(changedLabels,index);};
    std::erase_if(boxes,[&](const Box& box){return changed(box.index);});
    for(auto index:changedLabels)visible.at(index).ko.clear();
    changedLabels.clear();
    Blocks kept;
    for(const auto& row:visible)if(!row.ko.empty())kept.push_back(row);
    return kept;
}

void UiSnapshot::retainTranslated(const Blocks& found) {
    std::erase_if(boxes, [&](const Box& b) { return found[b.index].ko.empty(); });
}

bool UiSnapshot::grew(const Frame& f) {
    if (panel != f.speechPanel(viewport(f.w, f.h))) return true;
    for (auto& b : boxes) {
        int hits = 0;
        for (auto& tile : b.neighbors) {
            int added = f.strokeCount(tile.region) - tile.edges;
            bool sustained = std::exchange(tile.pending, added >= 23);
            if (!sustained && !(panel.w && tile.region.x >= panel.x && tile.region.x < panel.right() &&
                                tile.region.y >= panel.y && tile.region.y < panel.bottom()))
                continue;
            if (added >= 45 || (added >= 23 && ++hits >= 2)) return true;
        }
    }
    return false;
}

bool UiSnapshot::newModal(const Frame& f) const {
    auto next = foreground(f, viewport(f.w, f.h));
    return next.changed(front) ||
           next.close!=front.close || next.bounds!=front.bounds;
}

bool UiSnapshot::changedHud(const Frame& f,UiPhase phase) const {
    auto view=viewport(f.w,f.h);
    auto current=guideLayout(f,view);
    if(current==GuideLayout::Corridor || strip==GuideLayout::Corridor || map.active())
        return current!=strip || map.changed(mapHud(f,view));
    if(current==GuideLayout::None && mapHud(f,view).path==PathChoice::Single)return true;
    // Manual battle scans tolerate a moving camera and command-layout
    // changes. Disappearing map text above must still cancel publication.
    if(phase==UiPhase::manualRequest && battleStrip(strip) && battleStrip(current))return false;
    return current!=strip && (actionStrip(current) || actionStrip(strip) ||
        current==GuideLayout::SingleTarget || strip==GuideLayout::SingleTarget ||
        current==GuideLayout::Target || strip==GuideLayout::Target);
}

bool UiSnapshot::speakerChanged(const Frame& f) const {
    if (!panel.w) return false;
    auto next = f.speechPanel(viewport(f.w, f.h));
    return !next.w || (panel.x < f.w / 2) != (next.x < f.w / 2);
}

BannerPage BannerPage::read(const Frame& frame, Rect view) {
    return {frame.hash(bannerHeading.pixels(view), true, false), frame.hash(bannerCards.pixels(view), false)};
}

static int changedCells(const Frame::Hash& a, const Frame::Hash& b) {
    int count = 0;
    for (size_t i = 0; i < a.size(); ++i) count += std::abs(a[i] - b[i]) > 48;
    return count;
}

bool BannerPage::headingChanged(const BannerPage& next) const {
    return changedCells(heading, next.heading) > 65;
}

bool BannerPage::changed(const BannerPage& next) const {
    return headingChanged(next) || changedCells(cards, next.cards) > 375;
}

static bool strokesChanged(const auto& before, const auto& after) {
    int delta = 0;
    for (size_t i = 0; i < before.size(); ++i) delta += int(after[i]) - before[i];
    delta /= int(before.size());
    std::array<int, 4> quarters{};
    int large = 0;
    for (size_t i = 0; i < before.size(); ++i) {
        if (std::abs(int(after[i]) - before[i] - delta) <= 50) continue;
        ++quarters[i % 48 / 12];
        ++large;
    }
    return large * 100 >= 576 * 12 || std::abs(delta) > 95 ||
           std::ranges::any_of(quarters, [](int count) { return count * 100 >= 144 * 16; });
}

// White price and product lettering is opaque even when background art or
// dust particles move behind it. Require intact bright strokes, preserved
// contrast against dark background pixels, and no localized quarter shift.
static bool stableProductInk(const auto& before,const auto& after){
    int ink=0,changed=0,dark=0;
    int64_t inkBefore=0,inkAfter=0,darkBefore=0,darkAfter=0,darkDelta=0;
    for(size_t i=0;i<before.size();++i){
        if(before[i]>=220){
            ++ink;
            inkBefore+=before[i];
            inkAfter+=after[i];
        }else if(before[i]<=165){
            ++dark;
            darkBefore+=before[i];
            darkAfter+=after[i];
            darkDelta+=std::abs(int(after[i])-before[i]);
        }
        if((before[i]>=220 && after[i]<200) || (after[i]>=220 && before[i]<200))++changed;
    }
    if(ink<12 || ink>=int(before.size())/3 || dark<48 || changed>1)return false;
    int baseContrast=int(inkBefore/ink-darkBefore/dark);
    int curContrast=int(inkAfter/ink-darkAfter/dark);
    if(curContrast<55 || curContrast*100<baseContrast*60)return false;
    if(darkDelta>=int64_t(dark)*45)return false;
    int darkShift=int((darkAfter-darkBefore)/dark);
    int midLost=0;
    std::array<int,4> quarters{};
    for(size_t i=0;i<before.size();++i){
        if(before[i]>=220)continue;
        bool midDrop=before[i]>=166 && before[i]-int(after[i])>=45;
        midLost+=midDrop;
        if(midDrop || std::abs(int(after[i])-before[i]-darkShift)>50)
            ++quarters[i%48/12];
    }
    if(midLost>=8)return false;
    return std::ranges::none_of(quarters,[](int count){return count*100>=144*16;});
}

void UiSnapshot::stabilizeExchangeHeading(const Frame& f,Rect view,Blocks& rows)const{
    if(!exchangeGrid || visible.empty())return;
    auto heading=hudBox(view,1500,240,3800,420);
    for(const auto& box:boxes){
        if(box.index>=visible.size() || !inside(box.region,heading))continue;
        const auto& old=visible[box.index];
        if(!old.ja.ends_with(L"交換所") || old.ja.size()<6)continue;
        auto fresh=sample(f,box.region);
        int ink=0,changes=0;
        for(size_t i=0;i<fresh.size();++i){
            ink+=box.samples[i]>=185;
            changes+=abs(int(fresh[i])-box.samples[i])>30;
        }
        if(ink<12 || changes>1)continue;
        for(auto& row:rows){
            if(!inside(row.box,heading) || !row.ja.ends_with(L"交換所") || !inside(row.box,old.box))continue;
            if(abs(int(row.ja.size())-int(old.ja.size()))<=1)row=old;
        }
    }
}

bool UiSnapshot::stale(const Frame& f, const Frame::Hash& hash, UiPhase phase, bool battle) {
    growth = selectionChanged = partyChanged = collectionMoved = replaced = false;
    changedLabels.clear();
    auto view = viewport(f.w, f.h);
    if (banner) {
        // Card art is translucent. Only a different heading or leaving the
        // page warrants a blank layer. Control and card updates swap in place.
        auto next = BannerPage::read(f, view);
        replaced = !gachaMenu(f, view) || banner->headingChanged(next);
        if (replaced) return true;
        if (phase == UiPhase::displayed && banner->changed(next)) return true;
        auto controls = Roi{.48,.54,.51,.24}.pixels(view);
        for (const auto& box : boxes) {
            if (!inside(box.region,controls)) continue;
            // A flare can push the translucent fill above 218. Count only
            // crossings of the near-white cores of the control lettering.
            auto fresh = sample(f,box.region);
            int crossings=0;
            for (size_t i=0;i<fresh.size();++i) {
                if ((box.samples[i]>=238 && fresh[i]<185) || (fresh[i]>=238 && box.samples[i]<185))
                    if (++crossings>=9) return true;
            }
        }
        return false;
    }
    if(rankTitle && strokesChanged(rankInk,sample(f,*rankTitle))){
        replaced=true;
        return true;
    }
    if(changedHud(f,phase))return true;
    // A translucent notice can fade into a bright background without
    // crossing the usual luminance delta in any tracked character.
    if(front.toast && !foreground(f,view).toast)return true;
    // Portal effects and scrolling scenery cannot invalidate the independently
    // sampled pickup strips and speech bubble.
    if(strip==GuideLayout::Corridor)return false;
    // A manual request uses Full even in battle. Only an actual battle
    // strip may tolerate command and camera changes during translation.
    if(phase==UiPhase::manualRequest && (battle || (battleStrip(strip) && battleStrip(guideLayout(f,view)))))
        return false;
    // The Home F key moves independently of the bottom shortcuts. Retire
    // its old position before the moving cap passes underneath the mask.
    collectionMoved=collection && strokesChanged(collectionInk,sample(f,*collection));
    if(collectionMoved)return true;
    if (battle || selected != CommandSelection::None) {
        auto next = commandSelection(f, view);
        selectionChanged = next != CommandSelection::None && selected != next;
        if(underline!=CommandSelection::None && underline!=underlinedCommand(f,view)){
            replaced=selectionChanged=true;
            return true;
        }
    }
    const bool cut = !battle && strip!=GuideLayout::Corridor && Frame::sceneCut(screen, hash, sceneCutPercent(phase));

    // Count logical labels once even if a paragraph has several baselines.
    size_t previous = SIZE_MAX;
    int tracked = 0, changed = 0;
    bool dirty = false;
    for (auto& box : boxes) {
        if (box.index != previous) {
            ++tracked;
            previous = box.index;
            dirty = false;
        }
        if(dirty)continue;
        auto current=sample(f,box.region);
        if(!strokesChanged(box.samples,current))continue;
        if(!cut && ((phase==UiPhase::displayed && !front.toast && !battle) ||
           (exchangeGrid && inside(box.region,hudBox(view,1600,396,3840,1890))))){
            if(stableProductInk(box.samples,current))continue;
        }
        dirty=true;
        changedLabels.push_back(box.index);
        ++changed;
    }
    replaced = changed > 0 && changed * 2 >= tracked;
    partyChanged = party && strokesChanged(partyInk, sample(f, *party));
    if ((cut && (boxes.empty() || phase==UiPhase::manualRequest)) || selectionChanged || changed || partyChanged)
        return true;
    growth = !battle && strip!=GuideLayout::Corridor && grew(f);
    return growth;
}

static bool bannerCandidate(const Block& b, Rect view, bool ultimate) {
    if(b.ja==L"通常攻撃" || b.ja==L"戦闘スキル")return false;
    if (b.kind != 3 || b.ja.size() < 2 || b.ja.contains(L'\n')) return false;
    auto band = skillAreas[ultimate ? 1 : 0].pixels(view);
    int y = b.box.y + b.box.h / 2;
    return y >= band.y && y < band.bottom() && b.box.x < band.right() &&
           (ultimate ? b.box.x >= band.x : b.box.right() > band.x);
}

void SkillBanner::remember(const Blocks& shown, Rect view, bool ultimate) {
    const Block* best = nullptr;
    auto distance = [&](Rect r) { return abs(2 * (r.x - view.x) + r.w - view.w); };
    for (auto& b : shown)
        if (!b.ko.empty() && bannerCandidate(b, view, ultimate) && (!best || distance(b.box) < distance(best->box)))
            best = &b;
    if (best) {
        displayed = *best;
        expires = {};
    }
}

bool SkillBanner::restore(Blocks& found, Rect view, Clock::time_point now, bool ultimate) {
    // Only the next scan of the same banner can inherit a visible translation.
    auto old = std::exchange(displayed, std::nullopt);
    if (!old || (expires != Clock::time_point{} && now > expires)) return false;
    for (auto& b : found) {
        if (!bannerCandidate(b, view, ultimate) || b.ja.size() >= old->ja.size()) continue;
        auto r = b.box, p = old->box;
        if (r.right() <= p.x || p.right() <= r.x || abs((2 * r.y + r.h) - (2 * p.y + p.h)) > std::max(r.h, p.h))
            continue;
        if (old->ja.starts_with(b.ja) || (4 * b.ja.size() < 3 * old->ja.size() && old->ja.contains(b.ja))) {
            b = std::move(*old);
            return true;
        }
    }
    return false;
}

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
    int required=std::clamp(MulDiv(f.w,1,320),1,3);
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

void StoryDisplay::rememberInk(const Frame& frame, Rect view) {
    heads = {};
    remainingLines.clear();
    centered = false;
    auto heading=std::ranges::find(layer,4,&Block::kind);
    if(heading==layer.end())title={};
    else title.remember(frame,*heading);
    for (auto& b : layer) {
        if (b.kind != 0 && b.kind != 1) continue;
        auto r = b.lines.empty() ? b.box : b.lines.front();
        if (b.kind == 1) {
            centered = inside(b.box, narrationBand.pixels(view));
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
        heads[b.kind] = {r, b.kind==1 && centered?frame.narrationHash(r):frame.hash(r,true)};
        if (b.kind==1 && centered) heads[1].baselineContrast=narrationLevels(heads[1],frame).first;
    }
}

bool StoryDisplay::retireTitle(const Frame& f,Clock::time_point now){
    // Retire the vanished heading without waiting for the typewriter
    // debounce or clearing the unchanged speaker and dialogue beneath it.
    // A bounded scan may seed the title during fade-in. Retire at the
    // visible fade edge even when that first sample was slightly dim.
    if(!title.lost(f,45))return false;
    std::erase_if(layer,[](const Block& b){return b.kind==4;});
    retiredTitle=std::exchange(title,TitleInk{});
    titleRetry=now+800ms;
    displayed=identity(layer);
    return true;
}

void StoryDisplay::preserveTitle(const Frame& f,Blocks& rows,Clock::time_point now)const{
    // OCR can still read the outgoing text on a diamond-triggered scan.
    // A different high-contrast heading may appear during the cooldown.
    if(now<titleRetry)std::erase_if(rows,[&](const Block& row){
        if(row.kind!=4)return false;
        if(retiredTitle.matches(row.ja))return retiredTitle.lost(f,65);
        TitleInk candidate;
        candidate.remember(f,row);
        return !candidate.fresh();
    });
    if(std::ranges::find(rows,4,&Block::kind)!=rows.end() || !title.present(f))return;
    for(const auto& b:layer)if(b.kind==4)rows.push_back(b);
}

bool StoryDisplay::replaced(const Frame& frame) const {
    return heads[0].lost(frame) || heads[1].lost(frame,centered) ||
           std::ranges::any_of(remainingLines,[&](const StoryInk& line){return line.lost(frame,centered);});
}

// Four dialogue quadrants keep a single newly typed kana visible in a wide ROI.
Signature storyHashes(const Frame& f, Rect view, const Config& cfg) {
    Signature sig{};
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
            sig[j ? 3 + j : 1] = f.hash({r.x + x, r.y + y, width, height}, true,true,false,cfg.subtitles);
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

void ScanState::acceptVerified(const Signature& next,NarrationScan mode){
    // A lower-only OCR retry never examined the center. Leave its accepted
    // baseline intact so the next observation can detect an arriving title.
    std::copy_n(next.begin(),next.size()-(mode==NarrationScan::Skip),story.begin());
}

void ScanState::observeStory(const Signature& next, Clock::time_point now, bool force) {
    bool lower=force || different(next,story,true,false);
    bool center=force || Frame::changed(next[7],story[7],true);
    if (lower) {
        bracketUntil={};
        display.emptyOnce=false;
        dirtyStory(now);
        // Keep the growth deadline through balanced churn as glyphs move
        // into place. Only a clear loss of ink cancels it early.
        int added=0,lost=0;
        for(int i:{1,4,5,6})for(size_t k=0;k<story[i].size();++k){
            added+=!story[i][k] && next[i][k];
            lost+=story[i][k] && !next[i][k];
        }
        if(lost>=5 && lost>added*2)lastGrowth={};
        else if(added>=5 && added>lost*2 && !force)lastGrowth=now;
        lowerEmpty=false;
    }
    if (center) {
        if (display.centered) display.emptyOnce=false;
        centerStable=now;
        centerPending=true;
    }
    // Accumulate sub-threshold changes against the last accepted title
    // signature instead of continually moving the baseline with each tick.
    auto baseline=story[3],middle=story[7];
    story=next;
    if(!center)story[7]=middle;
    if(!force && baseline.front()==next[3].front() && changedCells(baseline,next[3])<=42)
        story[3]=baseline;
}

Clock::time_point ScanState::nextStoryWake(Clock::time_point captured, const Config& layout) const {
    const int delay = display.delay(layout.debounce);
    if (storyPending) {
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

std::optional<NarrationScan> ScanState::storyPass(Clock::time_point now, int debounce, bool diamond, bool subtitles) const {
    const int delay=display.delay(debounce);
    if(storyPending && !diamond && now<bracketUntil)return {};
    const auto cap=subtitles?subtitleCap:diamond?diamondCap:dialogueCap;
    bool typing=!diamond && !subtitles && now-lastGrowth<std::chrono::milliseconds(delay);
    if (storyPending && (display.emptyOnce || typing || now-firstDirty<cap) &&
        !storyReady(now-stable,delay,diamond && !display.emptyOnce,subtitles && !display.emptyOnce)) return {};
    // The joint pass still reads the lower band first. Only a confirmed
    // empty lower band permits the independent center timer to drive a scan.
    if (centerPending && (storyPending || lowerEmpty) && storyReady(now-centerStable,delay,false))
        return NarrationScan::Confirmed;
    if (storyPending) return NarrationScan::Skip;
    return {};
}

std::optional<NarrationScan> ScanState::storyPass(const Frame& frame,Rect view,const Config& layout,
                                                   bool cinema,Clock::time_point now)const{
    bool diamond=storyPending && !display.emptyOnce && !layout.subtitles &&
                 (now-stable>=diamondSettle || now-firstDirty>=diamondCap) && frame.hasAdvanceDiamond(view,cinema);
    return storyPass(now,layout.debounce,diamond,layout.subtitles);
}

bool ScanState::acceptStoryRead(const Blocks& rows,bool centered,NarrationScan pass,Clock::time_point now){
    storyPending=false;
    // A title can precede an intertitle by several ticks.
    lowerEmpty=centered || std::ranges::all_of(rows,[](const Block& b){return b.kind==4;});
    if(pass==NarrationScan::Confirmed)centerPending=false;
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

bool ScanState::refreshGuides(const Frame& frame, Rect view, bool enabled, Cache& cache, Clock::time_point now) {
    auto strip=enabled?guideLayout(frame,view):GuideLayout::None;
    if(strip!=GuideLayout::Movie && frame.film(view))strip=GuideLayout::None;
    bool changed=false;
    if(strip!=guideStrip || strip==GuideLayout::None){
        guideCheck={};
        changed=!guides.empty();
        guides.clear();
        guideStrip=strip;
    }
    if(strip!=GuideLayout::Story && strip!=GuideLayout::ShortStory && strip!=GuideLayout::Movie)return changed;
    size_t count=strip==GuideLayout::Movie?2:strip==GuideLayout::Story?5:3;
    if(guides.size()==count || (guideCheck!=Clock::time_point{} && now-guideCheck<120ms))return changed;
    guideCheck=now;
    // Confirm each slot once. A transient flare can hide arbitrary subsets.
    for(auto& next:storyGuides(frame,view,&cache)){
        if(std::ranges::find(guides,next.box.x,[](const Block& b){return b.box.x;})!=guides.end())continue;
        guides.push_back(std::move(next));
        changed=true;
    }
    std::ranges::sort(guides,{},[](const Block& b){return b.box.x;});
    return changed;
}

bool SkillWatch::changed(const Frame& f, Rect view, Clock::time_point now) {
    auto current=guideLayout(f,view);
    bool buttons=current==GuideLayout::Battle && compactCommands(f,view);
    bool dirty=seeded && (strip!=current || compact!=buttons);
    strip=current;
    compact=buttons;
    // Only a strong loss of title strokes bypasses the two-miss debounce.
    // A fast wipe can leave the guide intact for several more seconds.
    titleGone=false;
    if(ultimate.displayed && current==GuideLayout::Cinema){
        auto r=ultimate.displayed->box;
        auto ink=f.hash(r,true);
        titleGone=std::ranges::count_if(ink,[](int value){return value>=105;})<12;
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
    return !titleGone && (banner.displayed || ultimate.displayed) &&
           std::ranges::all_of(rows,[&](const Block& b){return guideRow(b.box,v);}) &&
           !std::exchange(emptyOnce,true);
}

void SkillWatch::remember(const Blocks& shown, Rect v) {
    banner.remember(shown, v);
    ultimate.remember(shown, v, true);
}

void SkillWatch::restore(Blocks& found, Rect v, Clock::time_point now) {
    banner.restore(found, v, now);
    ultimate.restore(found, v, now, true);
}

bool ScanState::selectRoute(SceneKind scene, bool provisional, bool manual) {
    auto next = routeFor(scene, manual);
    // Uncertain CNN frames are not evidence of a story exit. Revalidate
    // through the same two-empty-read path as ordinary story changes.
    if (provisional && !manual && display.inStory() && scene == SceneKind::MenuPopup) next = ScanRoute::Dialogue;
    if (next == route) return false;
    if(route==ScanRoute::Dialogue){guideCheck={};guideStrip=GuideLayout::None;}
    holdingMenu=false;
    if (route == ScanRoute::Skills) skills = {};
    command = CommandSelection::None;
    commandSettle={};
    route = next;
    return true;
}

bool ScanState::observePanel(const Frame& frame, Rect next) {
    bool changed = next != panel;
    panel = next;
    if (panel.w) {
        auto ink = frame.hash(frame.speechInkBounds(panel), true, false);
        // Keep the last timer reset as the reference. A tiny glyph can
        // take several frames to light five samples on a reduced client.
        changed |= Frame::changed(panelInk, ink, true);
        if(changed)panelInk=ink;
    }
    return changed;
}

void ScanState::filterFadingNotice(Blocks& rows,Rect view,Clock::time_point now)const{
    if(now>=noticeFadeUntil || (route!=ScanRoute::Full && route!=ScanRoute::Map) || front.toast || front.bounds.w || front.close)return;
    // At half opacity the rails have vanished, but OCR can still read
    // a fragment of the outgoing notice as a regular menu label.
    auto center=hudBox(view,634,869,3206,1231);
    std::erase_if(rows,[&](const Block& b){
        return inside(b.box,center) && (b.ja.contains(L"解放") || b.ja.contains(L"されました"));
    });
}

bool ScanState::observeUi(const Frame& frame, Rect view, const Frame::Hash& hash, Clock::time_point now,
                          bool panelChange, bool& skipUi) {
    const bool battle = route == ScanRoute::Skills || route == ScanRoute::Commands;
    auto nextMap=(route==ScanRoute::Map || route==ScanRoute::Full)?mapHud(frame,view):MapHud{};
    auto nextFront=route==ScanRoute::Full?foreground(frame,view):Foreground{};
    // Esc resets the worker. The first capture is the dismissal baseline.
    auto strip=guideLayout(frame,view);
    const bool corridor=strip==GuideLayout::Corridor;
    hudChanged=(!skipUi || initialized) && (map.changed(nextMap) || front.changed(nextFront) ||
        ((corridor || lastStrip==GuideLayout::Corridor) && strip!=lastStrip));
    lastStrip=strip;
    if(front.toast && !nextFront.toast && front.reward==RewardPanel::None && front.bounds!=stoneBand.pixels(view))
        noticeFadeUntil=now+500ms;
    if(nextFront.toast || (route!=ScanRoute::Full && route!=ScanRoute::Map))noticeFadeUntil={};
    front=nextFront;
    map=nextMap;
    // A moving portal is not a new command. During dismissal the map
    // signature owns rearming, including a change to the corridor strip.
    if(skipUi && route==ScanRoute::Map && corridor && !hudChanged){
        interiorBefore.reset();
        interiorRefresh=false;
        return false;
    }
    // Keep the last unambiguous ring through animation gaps and empty OCR reads.
    bool tab = false;
    if (route == ScanRoute::Commands) {
        auto next = commandSelection(frame, view);
        if (next != CommandSelection::None) {
            bool entered = command == CommandSelection::None;
            tab = !entered && next != command;
            command = next;
            // The underline swaps before the two buttons finish resizing, and
            // entering Commands also expands the selected ring. Keep the
            // immediate scan, then sample the settled captions once.
            if((tab || entered) && !skipUi)commandSettle=now+100ms;
        }
    }
    bool settled=commandSettle!=Clock::time_point{} && now>=commandSettle;
    if(settled){
        commandSettle={};
        automatic.changed(now,true);
    }
    // A dismissed overlay may start on a provisional Full frame. Seed both
    // bands there too, so classifier settling alone cannot undo dismissal.
    const bool ink = (route == ScanRoute::Skills || (skipUi && !skills.seeded)) && skills.changed(frame, view, now);
    bool pageChanged = false;
    bool menu = route == ScanRoute::Full && gachaMenu(frame, view);
    if (menu) {
        auto next = BannerPage::read(frame, view);
        pageChanged = !banner || banner->changed(next);
        banner = std::move(next);
    } else if (banner) {
        pageChanged = true;
        banner.reset();
    }
    // Confirm an interior-only cut against the pre-change image, not the
    // previous tick. A static replacement then survives the second check.
    bool interior = false;
    const bool visibleMenu = showingUi && route==ScanRoute::Full && !ui.isBanner();
    if (initialized && !menu && (visibleMenu || (!showingUi && !battle && !panel.w))) {
        if (interiorBefore) {
            interior = Frame::interiorChanged(*interiorBefore, hash);
            interiorBefore.reset();
        } else if (Frame::interiorChanged(screen, hash)) {
            interiorBefore = screen;
        }
    } else interiorBefore.reset();
    interiorRefresh = interior && visibleMenu;
    // Always sample the labels, even on ticks with a panel or ring event.
    bool labelsChanged = initialized && showingUi && ui.stale(frame, hash, UiPhase::displayed, battle);
    holdingMenu=visibleMenu && ui.tracksLabels() && !labelsChanged && !hudChanged && !panelChange &&
                !ui.newModal(frame);
    bool motion = !showingUi && !menu && (!battle || skipUi) && !panel.w && Frame::changed(screen, hash, false);
    const bool visual = settled || hudChanged || (initialized && (labelsChanged || interior || motion || panelChange || tab || pageChanged));
    if (route == ScanRoute::Map && panel.w && panelChange) automatic.changed(now);
    if (hudChanged) automatic.changed(now,true);
    if (menu && pageChanged) automatic.changed(now);
    if (ink || visual) skipUi = false;
    if (ink && route == ScanRoute::Skills) automatic.changed(now,true);
    return visual;
}

bool ScanState::retireLine(const Frame& frame,Clock::time_point now){
    if(!display.replaced(frame))return false;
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

bool ScanState::expireStoryLayout(bool film, bool cinema, Clock::time_point now) {
    if (display.layer.empty() ||
        (display.showingFilm == film && display.showingCinema == (cinema && !film))) return false;
    if(display.showingFilm && !film)display.filmExitUntil=now+3s;
    display.commit({}, now);
    bracketUntil={};
    dirtyStory(now);
    return true;
}

bool ScanState::discontinuity(const Frame& frame, const Frame::Hash& hash, bool switched, UiPhase phase,
                              const UiSnapshot* candidate) const {
    if (switched) return true;
    const auto& snapshot = candidate ? *candidate : ui;
    if (snapshot.changedHud(frame,phase)) return true;
    if((route==ScanRoute::Full || route==ScanRoute::Map) && hudChanged && !candidate)return true;
    if (route==ScanRoute::Map && guideLayout(frame,viewport(frame.w,frame.h))==GuideLayout::Corridor)return false;
    if ((route == ScanRoute::Map || route == ScanRoute::Full) && snapshot.speakerChanged(frame)) return true;
    if (snapshot.newModal(frame)) return true;
    if (route == ScanRoute::Full || route == ScanRoute::Commands) {
        if (snapshot.replaced || snapshot.collectionMoved) return true;
        if(route==ScanRoute::Full && snapshot.tracksLabels() && !snapshot.isBanner() &&
           (candidate || holdingMenu || snapshot.canPrune()))return false;
        if (snapshot.isBanner()) return !gachaMenu(frame, viewport(frame.w, frame.h));
    }
    // Flash effects behind a battle banner are not evidence that its text
    // disappeared. Actual white/black frames are handled by FlashGate.
    return route != ScanRoute::Skills && Frame::sceneCut(screen, hash, sceneCutPercent(phase));
}

bool ScanState::uiDue(Clock::time_point now) const {
    if (route == ScanRoute::Skills) return automatic.pending && (skills.titleGone || now >= skills.next);
    if (banner && automatic.pending && now-automatic.firstChange >= 600ms) return true;
    if (banner && banner->loading()) return false;
    // Short map replies can disappear within 400 ms of the last glyph.
    if (banner || (route == ScanRoute::Map && panel.w))
        return automatic.pending && (automatic.urgent || now - automatic.changedAt >= (banner ? 170ms : 165ms));
    return automatic.due(now);
}

bool ScanState::scheduleRefresh(Clock::time_point now, bool interrupted, bool retryNow) {
    // The old snapshot stays stale until replacement. Do not restart the
    // settle timer on every poll or a visible menu can starve its own refresh.
    const bool corridor=route==ScanRoute::Map && lastStrip==GuideLayout::Corridor;
    const bool commandChange=route==ScanRoute::Commands && (!showingUi || interrupted || ui.selectionChanged);
    bool immediate=retryNow || hudChanged || corridor || commandChange || (showingUi && ui.collectionMoved);
    if (interrupted || (showingUi && ui.partyChanged)) automatic.lastStarted = {};
    if (interrupted || immediate || !automatic.pending || (!showingUi && !automatic.urgent && !banner))
        automatic.changed(now, immediate);
    return showingUi && interrupted;
}

bool ScanState::clearAfterScan(bool empty, Clock::time_point now) {
    if (!empty) {
        skills.emptyOnce = false;
        return false;
    }
    if (route == ScanRoute::Skills && showingUi && std::exchange(skills.emptyOnce, true)) {
        automatic.pending = false;
        showingUi = false;
        ui = {};
        skills.banner = {};
        skills.ultimate = {};
        return true;
    }
    automatic.empty(now);
    if (showingUi && route != ScanRoute::Skills && !holdingMenu) {
        showingUi = false;
        ui = {};
        return true;
    }
    return false;
}

bool ScanState::acceptStory(const Result<void>& result) const {
    // A cancelled WinHTTP wait can finish as either an error or a late success.
    if (flash.paused || route != ScanRoute::Dialogue) return false;
    if (!result) throw std::runtime_error(utf(result.error().message));
    return true;
}
}
