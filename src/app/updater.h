#pragma once
#include "setup_downloader.h"

namespace md {
inline constexpr std::wstring_view appVersion = L"8.1.0";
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
using Receive=std::function<void(HINTERNET,const setup::AsyncRead&)>;
Str receiveResponse(HINTERNET,const Cancel&,bool metadata,const Receive&,Clock::time_point deadline);
void createStaging(const Path&,const std::function<void(const Path&)>& writeMarker={});
}
Str mergeGlossaryText(const Str& official,const Str& previous,Str* conflicts=nullptr);
void stageUpdateArchive(const Path& archive,const Path& payload,const std::atomic_bool&);
void downloadUpdate(const Path& base,const UpdateInfo&,const std::atomic_bool&,const SetupCallback&);
winrt::handle launchUpdater(const Path& base);
void applyStagedUpdate(const Path& base,const std::function<void()>& restart={});
using BeforeCommit=void(*)(const Path&,HANDLE);
int runUpdater(HINSTANCE,const Path& target,const Path& executable,const wchar_t* mutexName,BeforeCommit beforeCommit=nullptr);
bool acknowledgeUpdate(const Str& token);
void cleanupUpdate(const Path& base,bool retry=false) noexcept;
}
