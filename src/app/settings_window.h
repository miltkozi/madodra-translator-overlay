#pragma once
#include "app_controller.h"
namespace md {
enum Command:int{
    story=1,scan,edit,visible,original,terms,autoScan,
    serverToggle,options,quit,choices,keep,launchAuto,episode,cinema,
    fontPrev,fontNext,sizeDown,sizeUp,opacityDown,opacityUp,defaults,openTerms,clearCache,
    ocrPrev,ocrNext,modelPrev,modelNext,bgRefreshPrev,bgRefreshNext,openSetup,openLogs,captureShot,openExternal,openUpdate,
    obsOutput,escape=40,enter,addTerm,cycleRegion
};
struct Status{
    bool busy=false,linked=false,online=false,hidden=false,scanning=false;
    std::optional<SetupBackend> activeServer;
    ManagedIssue issue=ManagedIssue::none;
    bool hasManagedJob()const{return activeServer || issue!=ManagedIssue::none;}
    const wchar_t* serverButton()const{
        if(busy)return L"처리 중…";
        if(issue==ManagedIssue::stopFailed)return L"중지 재시도";
        return hasManagedJob()?L"서버 중지":L"서버 시작";
    }
    Str serverName(const Config&)const;
    const wchar_t* glossaryNotice(const Config&)const;
    Str pendingNotice(const Config&)const;
    size_t count=0;int speed=0;
    Str note,ocrTier,ocrStatus;
    bool updateAvailable=false;
    Str latestVersion;
};
inline bool ownsEscape(HWND foreground,HWND game,HWND pill,HWND overlay){
    return game && foreground && (foreground==game || foreground==pill || foreground==overlay);
}
template<class Bind,class Release>
bool armKeys(bool editor,bool& esc,Bind bind,Release release){
    if(!esc && !bind(escape,VK_ESCAPE))return false;
    esc=true;
    if(editor && !bind(enter,VK_RETURN)){release();esc=false;return false;}
    return true;
}
struct SettingsWindow{
    static constexpr Rect fontPreview{438,287,342,40};
    HWND window{},src{},dst{};
    HFONT editFont{};
    HICON smallIcon{};
    HBRUSH field{};
    unsigned dpi=96;
    int hoverId=0;
    std::optional<Clock::time_point> armed;
    void disarm();
    std::function<void(int)> command;
    std::function<void()> onFocus;
    const Config& cfg;const Status& info;
    SettingsWindow(const Config& c,const Status& s):cfg(c),info(s){}
    ~SettingsWindow();
    void createHidden(HINSTANCE);
    void show(HINSTANCE,bool glossaryFocus=false);
    void hide();
    void refresh();
    void preview(const Path&,unsigned,const RECT* work=nullptr);
    void displayEvent(UINT message,WPARAM reason,bool minimized,unsigned requested,const RECT* work=nullptr);
private:
    bool pendingRelayout=false;
    std::vector<std::pair<int,Rect>> buttons;
    void paint(HDC);
    void layout(unsigned requested,const RECT* work=nullptr);
    void click(int);
    int hit(int,int)const;
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
};
Str fieldText(HWND);
bool protectEdit(HWND);
bool composing(HWND);
INT_PTR CALLBACK glossaryDialog(HWND,UINT,WPARAM,LPARAM);
inline bool confirmDelay(Clock::duration elapsed){return elapsed>=250ms && elapsed<4s;}
}
