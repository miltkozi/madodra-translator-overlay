#pragma once
#include "geometry.h"

namespace md::ui {
constexpr auto bg=RGB(17,19,27),card=RGB(26,29,41),sub=RGB(36,40,55),line=RGB(50,55,73);
constexpr auto ink=RGB(239,241,251),muted=RGB(170,178,203),accent=RGB(193,177,255),mint=RGB(128,223,191);
struct Painter{
    HDC dc;unsigned dpi;
    int px(int x)const{return MulDiv(x,dpi,96);}
    RECT area(Rect r)const{return {px(r.x),px(r.y),px(r.right()),px(r.bottom())};}
    void panel(Rect r,COLORREF color,int radius=10)const{
        auto a=area(r);
        auto old=SelectObject(dc,GetStockObject(DC_BRUSH));auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
        SetDCBrushColor(dc,color);
        RoundRect(dc,a.left,a.top,a.right+1,a.bottom+1,px(radius*2),px(radius*2));
        SelectObject(dc,old);SelectObject(dc,pen);
    }
    void text(Rect r,const Str& s,int size=14,COLORREF col=ink,bool center=false,bool bold=false,
              const wchar_t* font=L"Malgun Gothic")const{
        auto rect=area(r);
        auto face=CreateFontW(-px(size),0,0,0,bold?FW_BOLD:FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,font);
        auto prev=SelectObject(dc,face);
        SetBkMode(dc,TRANSPARENT);SetTextColor(dc,col);
        DrawTextW(dc,s.c_str(),-1,&rect,DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS|(center?DT_CENTER:DT_LEFT));
        SelectObject(dc,prev);DeleteObject(face);
    }
};
}
