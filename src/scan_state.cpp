#include "scan_state.h"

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
    growth = replaced = false;
    auto view = viewport(f.w, f.h);
    panel = gachaMenu(f,view) || guideLayout(f,view)==GuideLayout::Corridor ? Rect{} : f.speechPanel(view);
    front = foreground(f, view);
    map=mapHud(f,view);
    strip=guideLayout(f,view);
    banner.reset();
    if (strip!=GuideLayout::Corridor && gachaMenu(f, view)) banner = BannerPage::read(f, view);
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
    auto n = std::min<size_t>(found.size(), 64);
    boxes.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        auto index = i * found.size() / n;
        const auto& block = found[index];
        // Movie guides are fixed. Verify their keycaps independently of
        // the rapidly changing camera behind the translucent strip.
        if(strip==GuideLayout::Cinema && guideRow(block.box,view))continue;
        auto baseline = [&](Rect r) {
            boxes.push_back({index, r, sample(f, r), {}});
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
           (next.close && !front.close) || (next.bounds.w && next.bounds != front.bounds);
}

bool UiSnapshot::changedHud(const Frame& f,UiPhase phase) const {
    auto view=viewport(f.w,f.h);
    auto current=guideLayout(f,view);
    if(current==GuideLayout::Corridor || strip==GuideLayout::Corridor || map.active())
        return current!=strip || map.changed(mapHud(f,view));
    if(current==GuideLayout::None && mapHud(f,view).path==PathChoice::Single)return true;
    // Manual battle scans tolerate a moving camera and command-layout
    // changes. Disappearing map text above must still cancel publication.
    if(phase==UiPhase::manualRequest)return false;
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

bool UiSnapshot::stale(const Frame& f, const Frame::Hash& hash, UiPhase phase, bool battle) {
    growth = selectionChanged = partyChanged = collectionMoved = replaced = false;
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
            // The translucent fill can change by >100 luminance levels
            // without disturbing the bright text. Count stroke crossings.
            auto fresh = sample(f,box.region);
            int crossings=0;
            for (size_t i=0;i<fresh.size();++i) {
                if ((box.samples[i]>=218 && fresh[i]<185) || (fresh[i]>=218 && box.samples[i]<185))
                    if (++crossings>=9) return true;
            }
        }
        return false;
    }
    if(changedHud(f,phase))return true;
    // Portal effects and scrolling scenery cannot invalidate the independently
    // sampled pickup strips and speech bubble.
    if(strip==GuideLayout::Corridor)return false;
    if (phase == UiPhase::manualRequest) return !battle && Frame::sceneCut(screen, hash, sceneCutPercent(phase));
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
        if (!dirty && strokesChanged(box.samples, sample(f, box.region))) {
            dirty = true;
            ++changed;
        }
    }
    replaced = changed > 0 && changed * 2 >= tracked;
    partyChanged = party && strokesChanged(partyInk, sample(f, *party));
    if (cut || selectionChanged || changed || partyChanged) return true;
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
    auto fresh = frame.hash(region, true);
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

void StoryDisplay::rememberInk(const Frame& frame, Rect view) {
    heads = {};
    remainingLines.clear();
    centered = false;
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
            }
            r.w = std::min(r.w, 3 * r.h);
        }
        heads[b.kind] = {r, frame.hash(r, true)};
        if (b.kind==1 && centered) heads[1].baselineContrast=narrationLevels(heads[1],frame).first;
    }
}

bool StoryDisplay::replaced(const Frame& frame) const {
    return heads[0].lost(frame) || heads[1].lost(frame,centered) ||
           std::ranges::any_of(remainingLines,[&](const StoryInk& line){return line.lost(frame);});
}

// Four dialogue quadrants keep a single newly typed kana visible in a wide ROI.
Signature storyHashes(const Frame& f, Rect view, const Config& cfg) {
    Signature sig{};
    for (size_t i = 0; i < 4; ++i) {
        if ((i == 2 && !cfg.choices) || (i == 3 && !cfg.episode)) continue;
        auto r = cfg.regions[i].pixels(view);
        if (i != 1) {
            sig[i] = f.hash(r, true);
            continue;
        }
        for (int j = 0; j < 4; ++j) {
            int x = j % 2 ? r.w / 2 : 0, y = j / 2 ? r.h / 2 : 0;
            int width = j % 2 ? r.w - x : r.w / 2, height = j / 2 ? r.h - y : r.h / 2;
            sig[j ? 3 + j : 1] = f.hash({r.x + x, r.y + y, width, height}, true);
        }
    }
    sig[7] = f.hash(narrationBand.pixels(view), true);
    return sig;
}

bool different(const Signature& a, const Signature& b, bool title, bool center) {
    for (size_t i = 0; i < a.size() - (center ? 0 : 1); ++i) {
        // Ignore a few shimmering pixels around the speaker and title.
        if (i==0 || i==3) {
            if ((i==0 || title) && changedCells(a[i],b[i])>42) return true;
        } else if (Frame::changed(a[i], b[i], true)) return true;
    }
    return false;
}

void ScanState::observeStory(const Signature& next, Clock::time_point now, bool force) {
    bool lower=force || different(next,story,true,false);
    bool center=force || Frame::changed(next[7],story[7],true);
    if (lower) {
        display.emptyOnce=false;
        stable=now;
        storyPending=true;
        lowerEmpty=false;
    }
    if (center) {
        if (display.centered) display.emptyOnce=false;
        centerStable=now;
        centerPending=true;
    }
    story=next;
}

std::optional<NarrationScan> ScanState::storyPass(Clock::time_point now, int debounce, bool diamond) const {
    const int delay=display.delay(debounce);
    if (storyPending && !storyReady(now-stable,delay,diamond && !display.emptyOnce)) return {};
    // The joint pass still reads the lower band first. Only a confirmed
    // empty lower band permits the independent center timer to drive a scan.
    if (centerPending && (storyPending || lowerEmpty) && storyReady(now-centerStable,delay,false))
        return NarrationScan::Confirmed;
    if (storyPending) return NarrationScan::Skip;
    return {};
}

bool ScanState::refreshGuides(const Frame& frame, Rect view, bool enabled, Cache& cache, Clock::time_point now) {
    auto strip=enabled && !frame.film(view)?guideLayout(frame,view):GuideLayout::None;
    bool changed=false;
    if(strip!=guideStrip || strip==GuideLayout::None){
        guideCheck={};
        changed=!guides.empty();
        guides.clear();
        guideStrip=strip;
    }
    if(strip!=GuideLayout::Story && strip!=GuideLayout::ShortStory)return changed;
    size_t count=strip==GuideLayout::Story?5:3;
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
        auto ink = frame.hash(panel, true, false);
        changed |= Frame::changed(panelInk, ink, true);
        panelInk = ink;
    }
    return changed;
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
            tab = command != CommandSelection::None && next != command;
            command = next;
            // The underline swaps before the two buttons finish resizing.
            // Keep the immediate scan, then sample the settled captions once.
            if(tab && !skipUi)commandSettle=now+100ms;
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
    bool motion = !showingUi && !menu && (!battle || skipUi) && !panel.w && Frame::changed(screen, hash, false);
    const bool visual = settled || hudChanged || (initialized && (labelsChanged || interior || motion || panelChange || tab || pageChanged));
    if (route == ScanRoute::Map && panel.w && panelChange) automatic.changed(now);
    if (hudChanged) automatic.changed(now,true);
    if (menu && pageChanged) automatic.changed(now);
    if (ink || visual) skipUi = false;
    if (ink && route == ScanRoute::Skills) automatic.changed(now,true);
    return visual;
}

bool ScanState::expireStoryLayout(bool film, bool cinema, Clock::time_point now) {
    if (display.layer.empty() ||
        (display.showingFilm == film && display.showingCinema == (cinema && !film))) return false;
    display.commit({}, now);
    storyPending = true;
    stable = now;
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
    if (route != ScanRoute::Full && snapshot.newModal(frame)) return true;
    if (route == ScanRoute::Full || route == ScanRoute::Commands) {
        if (snapshot.replaced || snapshot.collectionMoved) return true;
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
        return automatic.pending && (automatic.urgent || now - automatic.changedAt >= (banner ? 170ms : 160ms));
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
    if (showingUi && route != ScanRoute::Skills) {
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
