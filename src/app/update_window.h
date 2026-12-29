#pragma once
#include "updater.h"

namespace md {
class UpdateWindow {
public:
    ~UpdateWindow();
    HWND handle()const{return window;}
    void createHidden(HINSTANCE);
    void show(HINSTANCE);
    void startup();
    void poll();
    bool dispatch(MSG&);
    void layout(unsigned requested,const RECT* work=nullptr);
    std::function<void(const UpdateInfo&)> checked;
    std::function<void()> apply;
private:
    HWND window{},notes{};
    HFONT font{};
    unsigned dpi=96;
    bool started{},installing{};
    std::optional<UpdateInfo> release;
    SetupProgress progress,pending;
    std::mutex guard;
    std::atomic_bool stop=false,done=false;
    Result<UpdateInfo> result;
    std::jthread worker;
    void begin(bool download);
    void cancel();
    void refresh();
    void paint(HDC);
    void click(int);
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
};
}
