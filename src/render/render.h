#pragma once
#include "frame.h"
#include "block.h"

namespace md {
struct DesktopConfig;
using Config=DesktopConfig;
class TextRaster;
enum class TextStyle { Ui, SingleLine, Leading, Speaker, Dialogue, Centered };
class Canvas {
    struct Impl;
    std::unique_ptr<Impl> p;
public:
    enum class Base { Preserve, Transparent, SpeakerPlate };
    explicit Canvas(OwnedFrame&, Base base=Base::Preserve);
    Canvas(TextRaster&,int width,int height);
    ~Canvas();
    void finish();
    void clip(Rect);
    void unclip();
    void panel(Rect,UINT32,UINT32,float);
    float textWidth(const Str&,const Str&,float)const;
    bool text(Rect,const Str&,const Str&,float,UINT32,TextStyle style=TextStyle::Ui);
};
// Progressive UI passes can reserve space for detections that aren't drawn yet.
bool draw(OwnedFrame&,const Frame&,const Blocks&,const Config&,Rect={},std::span<const Block> obstacles={});
void trimIdleCanvases(Clock::time_point) noexcept;
void calibration(OwnedFrame&,Rect,const Config&,int active=-1);
template<class Show>bool retryPresent(Show show){
    for(int i=0;i<3;++i){if(show())return true;if(i<2)Sleep(5);}
    return false;
}
}
