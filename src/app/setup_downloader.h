#pragma once
#include "config.h"

namespace md {
struct HardwareProbe {
    Str gpu=L"GPU 정보 없음";
    uint64_t vramBytes{};
    bool nvidia{};
    int major{},minor{},cuDriverVersion{};
    bool hasAllThreeCuda13Dlls{},hasLocalLlamaServer{},hasFastServer{},legacyFast{};
    int cudaOrdinal=-1; // Visible CUDA ordinal, independent of DXGI enumeration order.
};
struct SetupRecommendation {
    SetupBackend backend;
    SetupModel model;
    bool blackwell{},needsCudaRuntime{},needsVulkanServer{},canDraft{};
};
HardwareProbe probeHardware(const Path& base);
uint64_t largestAdapterVram();
constexpr bool useCpuForSmallLlama(const HardwareProbe& hw,SetupModel model){
    return model==SetupModel::Small && hw.vramBytes<(3ull<<30);
}
Str llamaServerArgs(SetupModel model,const HardwareProbe& hw,unsigned logicalThreads);
SetupRecommendation recommendSetup(const HardwareProbe&);
Str modelRepository(SetupModel);
Str modelFilename(SetupModel);
constexpr bool fastSupportsModel(bool legacy,SetupModel model){
    return !legacy || model==SetupModel::Eight;
}
Path fastDirectory(const Path& base,bool blackwell,const Path& legacy=runtime);
Path checkedFastDirectory(const Path& base,const InstalledServer&,const Path& legacy=runtime);
inline constexpr auto vulkanDirectory=L"runtime/llama-vulkan";
inline constexpr auto cudaDirectory=L"runtime/cuda13";

struct SetupProgress {
    Str status;
    uint64_t bytesDone{},bytesTotal{};
    double speedBps{};
};
using SetupCallback=std::function<void(const SetupProgress&)>;
struct SetupRequest {
    InstalledServer server;
    bool installRuntime{},consent{};
};
namespace setup {class RuntimePublication;}
// Publish models and the optional runtime together after the setup
// dialog's final cancel check. All copying happens on the worker.
class ModelUpdates {
    Path directory;
    struct ModelFile {
        Path target,source;
        Str digest;
        uint64_t size;
        bool reused;
        winrt::handle pin,original;
        Path previous;
    };
    std::vector<ModelFile> targets;
    std::unique_ptr<setup::RuntimePublication> runtimeUpdate;
    void applyModels(const std::function<void()>& saveSettings);
    bool retained=false,prepared=false;
public:
    explicit ModelUpdates(const Path& models);
    ModelUpdates(const ModelUpdates&)=delete;
    ~ModelUpdates();
    Path track(const Path& target,const Str& digest,uint64_t size,bool reused);
    void prepare(const std::atomic_bool& stop,const SetupCallback& notify={},
                 decltype(&CreateHardLinkW) link=CreateHardLinkW);
    void stageRuntime(const Path& files,const Path& destination,SetupBackend,
                      const std::atomic_bool& cancel,const SetupCallback& notify={});
    void apply(const std::function<void()>& saveSettings);
};
std::unique_ptr<ModelUpdates> installSetup(const Path&,const SetupRequest&,const std::atomic_bool&,const SetupCallback&);
void applySetup(const Path& base,Config&,const InstalledServer&,const Path& legacy=runtime);

namespace setup {
// A lease spans the complete publish/rollback or managed child lifetime.
// Fail fast in either direction, including during a pending server launch.
class RuntimeLease {
    inline static std::atomic_flag busy{};
    bool quarantined=false;
public:
    RuntimeLease(){require(!busy.test_and_set(),"서버를 중지하고 런타임 설치가 끝난 뒤 다시 시도하세요.");}
    RuntimeLease(const RuntimeLease&)=delete;
    // Last resort when the owner itself is destroyed without proof of exit.
    // No other launch or installation in this process may reuse those DLLs.
    void quarantine()noexcept{quarantined=true;}
    ~RuntimeLease(){if(!quarantined)busy.clear();}
};
struct Asset {
    Str url,sha256;
    uint64_t size;
};
enum class Package { CudaRuntime, Cublas, Vulkan, Overlay };
bool x64Image(const Path& file);
// Exact Windows x64 payload from llama-b13504-bin-win-vulkan-x64.zip.
// Keep the executable last so its new dependencies are published first.
inline constexpr std::string_view vulkanFiles[]{
    "ggml.dll","ggml-base.dll","ggml-vulkan.dll","ggml-rpc.dll",
    "ggml-cpu-alderlake.dll","ggml-cpu-cannonlake.dll","ggml-cpu-cascadelake.dll",
    "ggml-cpu-cooperlake.dll","ggml-cpu-haswell.dll","ggml-cpu-icelake.dll",
    "ggml-cpu-ivybridge.dll","ggml-cpu-piledriver.dll","ggml-cpu-sandybridge.dll",
    "ggml-cpu-sapphirerapids.dll","ggml-cpu-skylakex.dll","ggml-cpu-sse42.dll",
    "ggml-cpu-x64.dll","ggml-cpu-zen4.dll","llama.dll","llama-common.dll",
    "llama-server-impl.dll","mtmd.dll","libomp.dll","llama-server.exe"
};
inline constexpr std::string_view cudaFiles[]{"cudart64_13.dll","cublas64_13.dll","cublasLt64_13.dll"};
bool hasCompleteVulkanRuntime(const Path& directory);
bool hasCompleteCuda13Runtime(const Path& directory);
bool cudaAvailable(const Path& localRoot,const Path& fast,const Path& cudaPath,const Path& toolkitRoot);
Str sha256(std::string_view);
Str fileSha256(const Path&);
void verifyOcrAssets(const Path&,const std::atomic_bool&);
void publishRuntime(const Path& staged,const Path& destination,SetupBackend,
                    const std::atomic_bool& cancel,const SetupCallback& notify={});
bool allowedUrl(std::wstring_view url,unsigned redirects=0,bool modelFile=false);
Asset modelAsset(const JsonObject&,SetupModel);
Asset runtimeAsset(const JsonObject&,Package);
// The async reader is valid until its request handle closes.
using AsyncRead=std::function<std::span<uint8_t>()>;
AsyncRead startDownload(HINTERNET request,const std::atomic_bool& stop);
void receiveFile(HINTERNET response,const Path&,const Asset&,const std::atomic_bool&,const SetupCallback&,
                 const AsyncRead& read,bool fixedPartial=true);
void extractArchive(const Path& archive,const Path& emptyDirectory,Package,const std::atomic_bool&);
}
}
