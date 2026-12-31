#pragma once
#include "geometry.h"

namespace md::ui {
struct Paint {
    HWND window;
    PAINTSTRUCT ps{};
    HDC dc;
    explicit Paint(HWND h):window(h),dc(BeginPaint(h,&ps)){winrt::check_pointer(dc);}
    Paint(const Paint&)=delete;
    Paint& operator=(const Paint&)=delete;
    ~Paint(){EndPaint(window,&ps);}
};
struct MemoryDC {
    HDC dc;
    explicit MemoryDC(HDC source=nullptr):dc(CreateCompatibleDC(source)){winrt::check_pointer(dc);}
    MemoryDC(const MemoryDC&)=delete;
    MemoryDC& operator=(const MemoryDC&)=delete;
    ~MemoryDC(){DeleteDC(dc);}
};
struct Selection {
    HDC dc;
    HGDIOBJ previous;
    Selection(HDC context,HGDIOBJ object):dc(context),previous(SelectObject(dc,object)){
        require(previous && previous!=HGDI_ERROR,"GDI selection failed");
    }
    Selection(const Selection&)=delete;
    Selection& operator=(const Selection&)=delete;
    ~Selection(){SelectObject(dc,previous);}
};
struct GdiObject {
    HGDIOBJ handle;
    explicit GdiObject(HGDIOBJ object):handle(object){winrt::check_pointer(handle);}
    GdiObject(const GdiObject&)=delete;
    GdiObject& operator=(const GdiObject&)=delete;
    ~GdiObject(){DeleteObject(handle);}
};
struct SavedDC {
    HDC dc;
    int state;
    explicit SavedDC(HDC context):dc(context),state(SaveDC(dc)){winrt::check_bool(state);}
    SavedDC(const SavedDC&)=delete;
    SavedDC& operator=(const SavedDC&)=delete;
    ~SavedDC(){RestoreDC(dc,state);}
};
inline bool handlePaintFailure(HWND window,UINT message) noexcept {
    if(message!=WM_PAINT && message!=WM_DRAWITEM)return false;
    // BeginPaint itself can fail before the guard is constructed. Consume
    // the update region without causing another redraw of the same controls.
    if(message==WM_PAINT)ValidateRect(window,nullptr);
    OutputDebugStringW(L"Madodra: window paint failed.\n");
    return true;
}
constexpr auto bg=RGB(17,19,27),card=RGB(26,29,41),sub=RGB(36,40,55),line=RGB(50,55,73);
constexpr auto ink=RGB(239,241,251),muted=RGB(170,178,203),accent=RGB(193,177,255),mint=RGB(128,223,191);
struct Painter{
    HDC dc;unsigned dpi;
    int px(int x)const{return MulDiv(x,dpi,96);}
    RECT area(Rect r)const{return {px(r.x),px(r.y),px(r.right()),px(r.bottom())};}
    void panel(Rect r,COLORREF color,int radius=10)const{
        auto a=area(r);
        Selection brush(dc,GetStockObject(DC_BRUSH)),pen(dc,GetStockObject(NULL_PEN));
        SetDCBrushColor(dc,color);
        RoundRect(dc,a.left,a.top,a.right+1,a.bottom+1,px(radius*2),px(radius*2));
    }
    void text(Rect r,std::wstring_view s,int size=14,COLORREF col=ink,bool center=false,bool bold=false,
              const wchar_t* font=L"Malgun Gothic")const{
        if(s.empty())return;
        auto rect=area(r);
        auto face=CreateFontW(-px(size),0,0,0,bold?FW_BOLD:FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,font);
        GdiObject owner(face);
        Selection selected(dc,face);
        SetBkMode(dc,TRANSPARENT);SetTextColor(dc,col);
        DrawTextW(dc,s.data(),int(s.size()),&rect,DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS|(center?DT_CENTER:DT_LEFT));
    }
};
}
