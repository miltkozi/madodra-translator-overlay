#pragma once
#include "setup_downloader.h"

namespace md {
inline constexpr std::wstring_view appVersion = L"9.0.0";
inline constexpr auto desktopMutex=L"Local\\MadodraOverlay.Native";
inline constexpr auto latestRelease=L"https://api.github.com/repos/miltkozi/madodra-translator-overlay/releases/latest";
inline constexpr auto releasePage=L"https://github.com/miltkozi/madodra-translator-overlay/releases/";
struct UpdateInfo {
    bool available{};
    Str latestVersion,notes,page,filename;
    setup::Asset zip{},sums{};
};
using VersionNumbers=std::array<unsigned,3>;
std::optional<VersionNumbers> parseVersion(std::wstring_view);
bool isNewerVersion(std::wstring_view remote,std::wstring_view current=appVersion);
bool allowedUpdateUrl(std::wstring_view,unsigned redirects=0);
UpdateInfo parseReleaseJson(const JsonObject&);
Str parseSha256Sums(std::wstring_view text,std::wstring_view filename);
UpdateInfo checkForUpdate(Cancel stop);
namespace update {
// Keep the command gate closed through the final receipt, including reentrant
// messages during startup. A failed handoff never enables mutations.
class Approval {
    bool waiting=false;
public:
    void begin(){waiting=true;}
    bool pending()const{return waiting;}
    template<class Command> void dispatch(Command run)const{
        if(!waiting)run();
    }
    template<class Handshake> void complete(Handshake confirm){
        confirm();
        waiting=false;
    }
};
inline constexpr const wchar_t* ocrAssets[]{
    L"ocr_gpu/onnxruntime_providers_shared.dll",L"ocr_gpu/scene_cls.onnx",L"ocr_gpu/scene_labels.txt",
    L"ocr_gpu/models/det.onnx",L"ocr_gpu/models/rec.onnx",L"ocr_gpu/models/dict.txt",
    L"ocr_gpu/models_5s/det.onnx",L"ocr_gpu/models_5s/rec.onnx",L"ocr_gpu/models_5s/dict.txt",
    L"ocr_gpu/models_v6_small/det.onnx",L"ocr_gpu/models_v6_small/rec.onnx",L"ocr_gpu/models_v6_small/dict.txt",
    L"ocr_gpu/models_v6_medium/det.onnx",L"ocr_gpu/models_v6_medium/rec.onnx",L"ocr_gpu/models_v6_medium/dict.txt"
};
using Receive=std::function<void(HINTERNET,const setup::AsyncRead&)>;
Str receiveResponse(HINTERNET,const Cancel&,bool metadata,const Receive&,Clock::time_point deadline);
Str journalText(std::wstring_view phase,std::wstring_view entries);
void publishCompletion(const Path& directory,decltype(&FlushFileBuffers) flush=FlushFileBuffers);
bool recoverInterrupted(const Path& base);
bool beginRecovery(const Path& base);
void createStaging(const Path&,const std::function<void(const Path&)>& beforePublish={});
}
Str mergeGlossaryText(const Str& official,const Str& previous,Str* conflicts=nullptr);
void stageUpdateArchive(const Path& archive,const Path& payload,const std::atomic_bool&);
void downloadUpdate(const Path& base,const UpdateInfo&,const std::atomic_bool&,const SetupCallback&);
winrt::handle launchUpdater(const Path& base);
void applyStagedUpdate(const Path& base,const std::function<void()>& restart={});
using BeforeCommit=winrt::handle(*)(const Path&,HANDLE,bool confirmed);
int runUpdater(HINSTANCE,const Path& target,const Path& executable,const wchar_t* mutexName,BeforeCommit beforeCommit=nullptr);
bool acknowledgeUpdate(const Str& token);
void cleanupUpdate(const Path& base,bool retry=false) noexcept;
}
