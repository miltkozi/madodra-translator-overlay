#pragma once
#include "presentation.h"
#include "config.h"
namespace md {
int hitRegion(const Config&,Rect,int,int,int active=-1,bool cycle=false);
void storeRegions(Config&,const Config&,bool);
class OverlayWindow{
    HWND window{},owner{};
    Config draft;
    bool editCinema=false;
    int active=-1,selected=-1,edges=0;
    POINT anchor{};Rect initial{},client{};
    Roi before{};
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
    void drag(UINT,int,int);
    void drawEditor();
    void cancelDrag();
public:
    std::function<void()> onClear;
    std::optional<OwnedFrame> snapshot()const;
    bool editing=false;
    void create(HINSTANCE,HWND);
    void show(Rect,const Frame&,unsigned generation=0,const Damage& damage={});
    void begin(const Config&,Rect);
    void cycle();
    void commit(Config&);
    void hide();
    HWND handle()const{return window;}
    ~OverlayWindow(){if(IsWindow(window))DestroyWindow(window);}
};
}
