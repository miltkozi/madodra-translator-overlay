#include "ui_anchor_observer.h"
#include "scan_samples.h"

namespace md {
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

bool UiAnchorObserver::observePanel(const Frame& frame, Rect next) {
    auto view=viewport(frame.w,frame.h);
    if(next.w && foreground(frame,view).close)next={};
    bool changed=!samePanel(panel,next,view);
    // Anchor the hash grid until the geometry really changes.
    if(changed)panel=next;
    dualPanel=panel.w && frame.dualBubble(viewport(frame.w,frame.h)).w;
    if (panel.w) {
        auto anchor=frame.speechInkBounds(panel);
        auto ink=frame.hash(anchor,true,false);
        if(dualPanel && panel!=next){
            // Keep the anchor's grid, but only compare cells whose samples
            // still fall inside the current protected writing surface.
            auto safe=frame.speechInkBounds(next);
            // Frame::hash takes two samples per axis per cell.
            for(int y=0;y<24;++y)for(int x=0;x<96;++x){
                if(anchor.x+(4*x+1)*anchor.w/384>=safe.x && anchor.x+(4*x+3)*anchor.w/384<safe.right() &&
                   anchor.y+(4*y+1)*anchor.h/96>=safe.y && anchor.y+(4*y+3)*anchor.h/96<safe.bottom())continue;
                ink[y*96+x]=panelInk[y*96+x];
            }
        }
        // Keep the last timer reset as the reference. A tiny glyph can
        // take several frames to light five samples on a reduced client.
        changed |= Frame::changed(panelInk, ink, true);
        if(changed)panelInk=ink;
    }
    return changed;
}
}
