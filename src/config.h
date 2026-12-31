#pragma once
#ifdef _WIN32
#include <filesystem>
#endif
#include "geometry.h"

namespace md {
inline constexpr auto refreshInterval(int mode){return mode>=2?33ms:66ms;}
inline constexpr auto refreshBudget=6ms;
enum class TranslateProvider { Local, OpenAiCompat, DeepL, AzureTranslator, GoogleTranslate, RemotePlamo, Unconfigured, PfnPlamo };
std::wstring_view providerKey(TranslateProvider);

struct LayoutConfig {
    std::array<Roi,4> regions{{{.387,.734,.226,.057},{.156,.791,.688,.149},{.26,.756,.48,.105},{.01,.020,.43,.069}}};
    bool cinematic=true,choices=false,episode=true,subtitles=false;
    LayoutConfig layout(bool letterbox,bool film=false)const;
};
struct RecognitionConfig : LayoutConfig {
    bool autoUi=false,contrast=true;
};
struct ScanPolicy : RecognitionConfig {
    int debounce=210;
};
struct EraseStyle {
    bool subtitles=false;
    double opacity=1;
};

#ifdef _WIN32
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
struct DesktopConfig;
using Config=DesktopConfig;
struct DesktopConfig : ScanPolicy {
    static constexpr unsigned schemaVersion=3;
    static constexpr bool defaultAutoUi=true;
    DesktopConfig(){autoUi=defaultAutoUi;}
    TranslateProvider provider=TranslateProvider::Local;
    Str externalEndpoint,externalModel,azureRegion,apiKeyDpapi,apiKeyOrigin;
    Str translationIssue; // Keep the original file untouched until an explicit provider repair.
    bool deepLPro=false,localOverride=false;
    bool sameTranslation(const Config& other)const{
        return provider==other.provider && translationIssue==other.translationIssue &&
               host==other.host && externalEndpoint==other.externalEndpoint &&
               externalModel==other.externalModel && azureRegion==other.azureRegion && apiKeyDpapi==other.apiKeyDpapi &&
               apiKeyOrigin==other.apiKeyOrigin && deepLPro==other.deepLPro;
    }
    void copyTranslation(const Config& other){
        localOverride=false;
        translationIssue=other.translationIssue;
        provider=other.provider;externalEndpoint=other.externalEndpoint;externalModel=other.externalModel;
        azureRegion=other.azureRegion;
        apiKeyDpapi=other.apiKeyDpapi;apiKeyOrigin=other.apiKeyOrigin;deepLPro=other.deepLPro;
    }
    std::optional<InstalledServer> installed; // Unset preserves the original managed launcher.
    SetupBackend configuredBackend()const{return installed?installed->backend:SetupBackend::Plamo3Fast;}
    Str titles=L"MadokaExedra|Magia Exedra|マギアエクセドラ",windowClass=L"UnityWndClass";
    Str font=L"Pretendard",host=L"http://127.0.0.1:18082",cache=L"cache.json";
    Str keys=L"STRHOGA",ocrBackend=L"auto",ocrModel=L"auto";
    bool sameOcr(const Config& other)const{
        return ocrBackend==other.ocrBackend && ocrModel==other.ocrModel;
    }
    unsigned managedPort=18082;
    static constexpr unsigned defaultObsPort=18089;
    bool obsOverlay=false;
    unsigned obsPort=defaultObsPort;
    unsigned serverSlots=4,serverCtx=4096;
    std::optional<Str> savedEndpoint;
    std::optional<unsigned> savedPort;
    
    double scale=1, opacity=1;
    static constexpr int defaultPollMs=25;
    int poll=defaultPollMs, turns=4;
    int pollMs(bool foreground)const{
        return foreground?poll:std::max(100,poll);
    }
    bool story=true,original=false,always=false,autostart=false;
    operator EraseStyle()const{return {subtitles,opacity};}
    int bgRefresh=1; // 0: off, 1: normal (~15Hz), 2: smooth (~30Hz)
    DesktopConfig layout(bool letterbox,bool film=false)const{
        auto copy=*this;
        static_cast<LayoutConfig&>(copy)=LayoutConfig::layout(letterbox,film);
        return copy;
    }
    void load(const std::filesystem::path&);
    void save(const std::filesystem::path&) const;
};
int cli(const std::vector<Str>&,const Config&);
#endif
void validateEndpoint(const Str&);
}
