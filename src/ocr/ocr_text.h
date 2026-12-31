#pragma once
#include "frame.h"
#include "block.h"
#include "config.h"

namespace md {
void splitGuides(const Frame&,Rect,Blocks&);
bool floorLabel(const Str&,Rect,Rect);
Str clean(Str);
bool japanese(std::wstring_view);
bool uiLabel(std::wstring_view);
enum class RubyMode { EraseOnly, Story, WinrtStory, Speaker };
void removeRuby(Blocks&,RubyMode mode=RubyMode::Story,Rect speaker={},const Frame* frame=nullptr);
// A title's original stroke-to-gap contrast is stable even when the
// background itself has a large number of gold edges.
class TitleInk {
    struct Pair { size_t ink, gap; int contrast; };
    std::vector<Pair> strokes;
    Str caption;
    bool strong=false;
    int width=0,height=0;
public:
    void remember(const Frame&,const Block&);
    bool lost(const Frame&,int percent=35) const;
    bool fresh() const{return strong;}
    bool matches(const Str& text) const{return caption==text;}
    bool present(const Frame& f) const{return strokes.size()>=8 && !lost(f);}
};

enum class NarrationScan { Auto, Skip, Confirmed };
}
