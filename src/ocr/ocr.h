#pragma once
#include "ocr_text.h"

namespace md {
struct OcrChoice {Str value,label;int index=-1;Str previewTier{};};
const std::vector<OcrChoice>& ocrChoices();
const OcrChoice& ocrChoice(const Str&,int step=0);
bool validBackend(const Str&);
struct OcrModel {std::wstring_view value,label,folder,tier;};
const OcrModel& ocrModelChoice(std::wstring_view,int step=0);
Path ocrModels(const Path&,int adapterIndex,uint64_t vramMiB,std::wstring_view model=L"auto");
Str previewOcrTier(const Config&,const Path& directory=root/L"ocr_gpu");
void recoverFilmLine(const Frame&,Rect,Blocks&,const std::function<Blocks(const Frame&)>&);
void recoverStoryHead(const Frame&,Rect,Rect,Blocks&,const std::function<Blocks(const Frame&,Rect)>&);
class OcrGpu;
inline bool gpuDeviceLost(std::wstring_view error) noexcept {
    for(auto token:{L"DEVICE_REMOVED",L"DEVICE_HUNG",L"DEVICE_RESET",
                    L"887A0005",L"887A0006",L"887A0007",L"887a0005",L"887a0006",L"887a0007"})
        if(error.contains(token))return true;
    return false;
}
struct OcrFailures{
    unsigned count=0;
    Clock::time_point retry{};
    bool failed(Clock::time_point now,bool deviceLost){
        retry=now+std::chrono::milliseconds(120*(1<<std::min(count,2u)));
        return deviceLost || ++count>=3;
    }
};
class Ocr{
    void clearSequence();
    std::array<OcrFailures,2> failures{};
    bool lastUi=false;
    Result<Blocks> scanRaw(const Frame&,Rect,const RecognitionConfig&,bool,bool skills=false,NarrationScan narrationMode=NarrationScan::Auto);
    std::unique_ptr<OcrGpu> gpu;
    Blocks scanGpu(const Frame&,Rect,const RecognitionConfig&,bool,bool skills=false,NarrationScan narrationMode=NarrationScan::Auto);
    void fallback();
    winrt::Windows::Media::Ocr::OcrEngine engine{nullptr};
    std::optional<Frame::Hash> titleHash;
    Rect titleBounds{};
    Blocks title;
    TitleInk cachedInk;
    void appendHeading(const Frame&,Rect,bool,Blocks&,const std::function<Blocks()>&);
    Blocks read(const Frame&,Rect,bool,bool,double forcedScale=0,RubyMode mode=RubyMode::EraseOnly);
    void refineLabels(const Frame&,Rect,Blocks&);
public:
    Ocr();
    ~Ocr();
    // Start an independent sequence while keeping the prepared backend.
    void resetState();
    void clearTitle();
    Str requested,requestedModel,adapter,notice,tier;
    double inferenceMs=0;
    int reused=0;
    bool accelerated()const{return bool(gpu);}
    Blocks battleCrop(const Frame&,Rect);
    Clock::time_point retryAt()const{return gpu?failures[lastUi].retry:Clock::time_point{};}
    void prepare(const Str&,const Path& directory=root/L"ocr_gpu",const Str& model=L"auto",Cancel cancelled=[]{return false;});
    Result<Blocks> scan(const Frame&,Rect,const RecognitionConfig&,bool,bool skills=false,NarrationScan narrationMode=NarrationScan::Auto);
};
}
