#pragma once
#include "config.h"

namespace md {
class ExternalWindow {
public:
    using Apply=std::function<void(const Config&)>;
    ~ExternalWindow();
    HWND handle()const{return window;}
    void createHidden(HINSTANCE,HWND,const Config&,Apply={});
    void show(HINSTANCE,HWND,const Config&,Apply);
    bool dispatch(MSG&);
    void layout(unsigned dpi,const RECT* anchor=nullptr,const RECT* previewWork=nullptr);
    void displayEvent(UINT message,WPARAM reason,bool minimized,unsigned dpi);
private:
    HWND window{};
    HBRUSH field{};
    HFONT font{};
    unsigned scale=96;
    Config saved,draft;
    Apply apply;
    Str status,result;
    bool testing=false,deleted=false,storedKeyValid=false,settingFields=false,pendingRelayout=false;
    std::atomic_bool done=false;
    std::jthread worker;
    void select(TranslateProvider);
    bool matchesStoredKey()const;
    Config collect(bool save);
    void click(int);
    void paint(HDC);
    void draw(const DRAWITEMSTRUCT&);
    void refresh();
    void cleanupControls();
    void stopTest();
    void close();
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
};
}
