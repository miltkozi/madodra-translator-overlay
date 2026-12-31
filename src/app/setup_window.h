#pragma once
#include "setup_downloader.h"

namespace md {
namespace setup {
Result<void> finishSetup(Result<void> transfer,bool cancelled,const std::function<void()>& commit,
                         const std::function<void()>& afterCommit={},Str* warning=nullptr);
}
class SetupWindow {
public:
    static constexpr int consentId=110,installId=111;
    using Apply=std::function<void(InstalledServer)>;
    ~SetupWindow();
    HWND handle()const{return window;}
    void show(HINSTANCE,HWND owner,Apply,std::function<void()> refreshAfterCommit);
    void createHidden(HINSTANCE,HWND owner,const HardwareProbe&);
    void preview(const Path&,unsigned dpi,const RECT* workArea=nullptr);
    bool dispatch(MSG&);
private:
    HWND window{},errorField{};
    HFONT errorFont{};
    HICON icon{};
    HardwareProbe hw;
    SetupRecommendation rec{};
    SetupModel model{};
    bool vulkan{},runtimeChecked{},draft{},consent{},active{},completed{};
    unsigned dpi=96;
    Apply saveSettings;
    std::function<void()> afterCommit;
    SetupProgress progress;
    std::atomic_bool stop=false,done=false;
    std::mutex guard;
    SetupProgress pending;
    Result<void> workerResult;
    std::unique_ptr<ModelUpdates> modelUpdates;
    std::jthread worker;
    static LRESULT CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
    void layout(unsigned requested,const RECT* suggested=nullptr,const RECT* previewArea=nullptr);
    void refresh();
    void click(int);
    void paint(HDC);
    void drawControl(HDC,int,bool focus=false,bool pressed=false);
    void begin();
    void poll();
    bool needsRuntime()const{return vulkan?!hw.hasLocalLlamaServer:!hw.hasAllThreeCuda13Dlls;}
    bool canFast()const{
        return rec.backend==SetupBackend::Plamo3Fast && hw.hasFastServer && fastSupportsModel(hw.legacyFast,model);
    }
    bool canDraft()const{return !vulkan && rec.canDraft && model==SetupModel::Eight;}
    bool canInstall()const{return consent && !active && !completed && (!needsRuntime() || runtimeChecked);}
};
}
