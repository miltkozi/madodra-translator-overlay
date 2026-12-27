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
    panel = gachaMenu(f,view) ? Rect{} : f.speechPanel(view);
    front = foreground(f, view);
    banner.reset();
    if (gachaMenu(f, view)) banner = BannerPage::read(f, view);
    party.reset();
    // The selected party may be English-only and omitted from translated boxes.
    for (const auto& b : found) {
        if (!b.ja.contains(L"編成") && !b.ja.contains(L"パーテ") && !b.ja.contains(L"Party")) continue;
        auto r = b.box;
        if (r.y >= view.y + view.h * .40 && r.y < view.y + view.h * .46)
            party = Roi{.508,.421,.032,.030}.pixels(view);
        if (r.y >= view.y + view.h * .50 && r.y < view.y + view.h * .56)
            party = Roi{.753,.518,.032,.032}.pixels(view);
    }
    if (party) partyInk = sample(f, *party);
    selected = commandSelection(f, view);
    selectionChanged = partyChanged = false;
    auto n = std::min<size_t>(found.size(), 64);
    boxes.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        auto index = i * found.size() / n;
        const auto& block = found[index];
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
    return (next.close && !front.close) || (next.bounds.w && next.bounds != front.bounds);
}

bool UiSnapshot::speakerChanged(const Frame& f) const {
    if (!panel.w) return false;
    auto next = f.speechPanel(viewport(f.w, f.h));
    return !next.w || (panel.x < f.w / 2) != (next.x < f.w / 2);
}

BannerPage BannerPage::read(const Frame& frame, Rect view) {
    return {frame.hash(bannerHeading.pixels(view), true), frame.hash(bannerCards.pixels(view), false)};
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
    growth = selectionChanged = partyChanged = replaced = false;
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
    if (phase == UiPhase::manualRequest) return !battle && Frame::sceneCut(screen, hash, sceneCutPercent(phase));
    if (battle || selected != CommandSelection::None) {
        auto next = commandSelection(f, view);
        selectionChanged = next != CommandSelection::None && selected != next;

    }
    const bool cut = !battle && Frame::sceneCut(screen, hash, sceneCutPercent(phase));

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
    growth = !battle && grew(f);
    return growth;
}

static bool bannerCandidate(const Block& b, Rect view, bool ultimate) {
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
        gone += fresh[i] < 60;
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
    centered = false;
    for (auto& b : layer) {
        if (b.kind != 0 && b.kind != 1) continue;
        auto r = b.lines.empty() ? b.box : b.lines.front();
        if (b.kind == 1) {
            centered = inside(b.box, narrationBand.pixels(view));
            r.w = std::min(r.w, 3 * r.h);
        }
        heads[b.kind] = {r, frame.hash(r, true)};
        if (b.kind==1 && centered) heads[1].baselineContrast=narrationLevels(heads[1],frame).first;
    }
}

bool StoryDisplay::replaced(const Frame& frame) const {
    return heads[0].lost(frame) || heads[1].lost(frame,centered);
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
    if (!enabled || !storyKeys(frame,view)) {
        guideCheck={};
        bool visible=!guides.empty();
        guides.clear();
        return visible;
    }
    auto ink=frame.hash(Roi{.32,.947,.68,.053}.pixels(view),true);
    if (guideCheck!=Clock::time_point{} && !Frame::changed(ink,guideInk,true) &&
        (guides.size()==5 || now-guideCheck<120ms)) return false;
    guideInk=ink;
    guideCheck=now;
    auto next=storyGuides(frame,view,&cache);
    if (std::ranges::equal(guides,next,[](const Block& a,const Block& b){
        return a.ja==b.ja && a.ko==b.ko && a.box==b.box;
    })) return false;
    guides=std::move(next);
    return true;
}

bool SkillWatch::changed(const Frame& f, Rect view, Clock::time_point now) {
    if (now < next) return false;
    bool dirty = false;
    for (size_t i = 0; i < skillAreas.size(); ++i) {
        auto ink = f.hash(skillAreas[i].pixels(view), true);
        dirty |= seeded && Frame::changed(baseline[i], ink, true);
        baseline[i] = ink;
    }
    seeded = true;
    return dirty;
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
    if (route == ScanRoute::Skills) skills = {};
    command = CommandSelection::None;
    route = next;
    return true;
}

bool ScanState::observePanel(const Frame& frame, Rect next) {
    bool changed = next != panel;
    panel = next;
    if (panel.w) {
        auto ink = frame.hash(panel, true);
        changed |= Frame::changed(panelInk, ink, true);
        panelInk = ink;
    }
    return changed;
}

bool ScanState::observeUi(const Frame& frame, Rect view, const Frame::Hash& hash, Clock::time_point now,
                          bool panelChange, bool& skipUi) {
    const bool battle = route == ScanRoute::Skills || route == ScanRoute::Commands;
    // Keep the last unambiguous ring through animation gaps and empty OCR reads.
    bool tab = false;
    if (route == ScanRoute::Commands) {
        auto next = commandSelection(frame, view);
        if (next != CommandSelection::None) {
            tab = command != CommandSelection::None && next != command;
            command = next;
        }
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
    const bool visual = initialized && (labelsChanged || interior || motion || panelChange || tab || pageChanged);
    if (route == ScanRoute::Map && panel.w && panelChange) automatic.changed(now);
    if (menu && pageChanged) automatic.changed(now);
    if (ink || visual) skipUi = false;
    if (ink && route == ScanRoute::Skills) automatic.changed(now);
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
    if ((route == ScanRoute::Map || route == ScanRoute::Full) && snapshot.speakerChanged(frame)) return true;
    if (route != ScanRoute::Full && snapshot.newModal(frame)) return true;
    if (route == ScanRoute::Full || route == ScanRoute::Commands) {
        if (snapshot.replaced) return true;
        if (snapshot.isBanner()) return !gachaMenu(frame, viewport(frame.w, frame.h));
    }
    // Flash effects behind a battle banner are not evidence that its text
    // disappeared. Actual white/black frames are handled by FlashGate.
    return route != ScanRoute::Skills && Frame::sceneCut(screen, hash, sceneCutPercent(phase));
}

bool ScanState::uiDue(Clock::time_point now) const {
    if (route == ScanRoute::Skills) return automatic.pending && now >= skills.next;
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
    bool immediate = retryNow || (route == ScanRoute::Commands && (!showingUi || interrupted || ui.selectionChanged));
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
