#include "ui_anchor_observer.h"
#include "scan_samples.h"

namespace md {
// Keep a fixed sampling grid across a soft, moving rim. The nominal
// single-bubble ROI includes the last kana of long replies, but can also
// contain moving scenery when the first reply occupies a narrower panel.
static Rect writingSurface(const Frame& f,Rect panel,Rect nominal){
    if(nominal.right()<=panel.right())return nominal;
    int step=std::max(1,nominal.h/12);
    for(int x=nominal.right()-1;x>=panel.right();x-=step){
        int cream=0;
        for(int j=0;j<12;++j){
            auto p=f.pixels()[size_t(nominal.y+j*nominal.h/12)*f.w+x];
            int red=p>>16&255,blue=p&255;
            cream+=red>195 && blue>170 && red-blue>3 && red-blue<40;
        }
        if(cream<7)continue;
        if(x+1==nominal.right())return nominal;
        nominal.w=std::max(panel.w,x-nominal.x-2*step);
        return nominal;
    }
    return panel;
}

Frame::Hash speechSignature(const Frame& frame,Rect panel,Rect next,bool dual,const Frame::Hash& baseline){
    auto anchor=frame.speechInkBounds(panel);
    auto ink=frame.hash(anchor,true,false);
    auto safe=dual?frame.speechInkBounds(next):writingSurface(frame,panel,anchor);
    if(safe!=anchor){
        // Keep the fixed grid, excluding cells outside the protected rim.
        // Frame::hash takes two samples per axis per cell.
        for(int y=0;y<24;++y)for(int x=0;x<96;++x){
            if(anchor.x+(4*x+1)*anchor.w/384>=safe.x && anchor.x+(4*x+3)*anchor.w/384<safe.right() &&
               anchor.y+(4*y+1)*anchor.h/96>=safe.y && anchor.y+(4*y+3)*anchor.h/96<safe.bottom())continue;
            ink[y*96+x]=baseline[y*96+x];
        }
    }
    return ink;
}

bool UiAnchorObserver::observePanel(const Frame& frame, Rect next) {
    auto view=viewport(frame.w,frame.h);
    if(next.w && foreground(frame,view).close)next={};
    bool changed=!samePanel(panel,next,view);
    // Anchor the hash grid until the geometry really changes.
    if(changed)panel=next;
    dualPanel=panel.w && frame.dualBubble(viewport(frame.w,frame.h)).w;
    if (panel.w) {
        auto ink=speechSignature(frame,panel,next,dualPanel,panelInk);
        // Keep the last timer reset as the reference. A tiny glyph can
        // take several frames to light five samples on a reduced client.
        changed |= Frame::changed(panelInk, ink, true);
        if(changed)panelInk=ink;
    }
    return changed;
}
}
