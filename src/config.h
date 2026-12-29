#pragma once
#include "geometry.h"

namespace md {
inline constexpr auto refreshInterval(int mode){return mode>=2?33ms:66ms;}
inline constexpr auto refreshBudget=6ms;
inline constexpr const wchar_t* names[]={L"speaker",L"dialogue",L"choices",L"episode_title"};
inline constexpr const wchar_t* labels[]={L"화자 이름",L"스토리 대사",L"선택지"};
enum class SetupBackend { Plamo3Fast, LlamaCppVulkan };
enum class SetupModel { Eight, Two, Small };
struct InstalledServer {
    SetupBackend backend;
    SetupModel model;
    bool blackwell=false,draft=false;
    bool operator==(const InstalledServer&)const=default;
};
struct Config {
    std::optional<InstalledServer> installed; // Unset preserves the original managed launcher.
    SetupBackend configuredBackend()const{return installed?installed->backend:SetupBackend::Plamo3Fast;}
    std::array<Roi,4> regions{{{.387,.734,.226,.057},{.156,.791,.688,.149},{.26,.756,.48,.105},{.01,.020,.43,.069}}};
    Str titles=L"MadokaExedra|Magia Exedra|マギアエクセドラ",windowClass=L"UnityWndClass";
    Str font=L"Pretendard",host=L"http://127.0.0.1:18082",cache=L"cache.json";
    Str keys=L"STRHOGA",ocrBackend=L"auto",ocrModel=L"auto";
    bool sameOcr(const Config& other)const{
        return ocrBackend==other.ocrBackend && ocrModel==other.ocrModel;
    }
    bool episode=true,autoUi=false;
    unsigned managedPort=18082;
    unsigned serverSlots=4,serverCtx=4096;
    std::optional<Str> savedEndpoint;
    std::optional<unsigned> savedPort;
    
    double scale=1, opacity=1;
    static constexpr int defaultPollMs=25;
    int poll=defaultPollMs, debounce=210, turns=4;
    int pollMs(bool foreground)const{
        if(!foreground)return std::max(100,poll);
        // Existing installations saved 100 ms as their original default.
        return poll==100?defaultPollMs:poll;
    }
    bool story=true,choices=false,original=false,always=false,autostart=false,contrast=true,cinematic=true;
    bool subtitles=false;
    int bgRefresh=1; // 0: off, 1: normal (~15Hz), 2: smooth (~30Hz)
    Config layout(bool letterbox,bool film=false)const;
    void load(const Path&);
    void save(const Path&) const;
};
void validateEndpoint(const Str&);
int cli(const std::vector<Str>&,const Config&);
int desktop(HINSTANCE,Config,bool probe=false);
}
