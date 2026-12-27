#pragma once
#include "settings_window.h"
namespace md {
inline constexpr wchar_t pillClass[]=L"Madodra.Native";
inline UINT showSettingsMessage(){
    static const UINT id=RegisterWindowMessageW(L"MadodraOverlay.ShowSettings");
    return id;
}
class TrayPill{
    HWND window{},popup{};
    std::vector<std::pair<int,Str>> rows;
    int hot=-1,rowHeight=0;
    static LRESULT CALLBACK menuProc(HWND,UINT,WPARAM,LPARAM);
    NOTIFYICONDATAW tray{};
    bool hover=false,probe=false;
    const Config& cfg;
    const Status& info;
    int unit(int)const;
    void expand(bool);
    void menu();
    void paint();
    LRESULT handle(UINT,WPARAM,LPARAM);
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
public:
    TrayPill(const Config& c,const Status& s):cfg(c),info(s){}
    std::function<void(int)> command;
    std::function<void(UINT)> event;
    std::function<void(Str)> notice;
    void create(HINSTANCE,bool);
    void refresh(){InvalidateRect(window,nullptr,FALSE);}
    HWND handle()const{return window;}
};
}
