#pragma once
#include "frame.h"
#include "config.h"
#include "block.h"

namespace md {
void splitGuides(const Frame&,Rect,Blocks&);
bool floorLabel(const Str&,Rect,Rect);
Str clean(Str);
bool japanese(std::wstring_view);
bool uiLabel(std::wstring_view);
void removeRuby(Blocks&);
struct OcrChoice {Str value,label;int index=-1;Str previewTier{};};
const std::vector<OcrChoice>& ocrChoices();
const OcrChoice& ocrChoice(const Str&,int step=0);
bool validBackend(const Str&);
struct OcrModel {std::wstring_view value,label,folder,tier;};
const OcrModel& ocrModelChoice(std::wstring_view,int step=0);
Path ocrModels(const Path&,int adapterIndex,uint64_t vramMiB,std::wstring_view model=L"auto");
Str previewOcrTier(const Config&,const Path& directory=root/L"ocr_gpu");
// A title's original stroke-to-gap contrast is stable even when the
// background itself has a large number of gold edges.
class TitleInk {
    struct Pair { size_t ink, gap; int contrast; };
    std::vector<Pair> strokes;
    Str caption;
    bool strong=false;
    int width=0,height=0;
public:
    void remember(const Frame&,const Block&);
    bool lost(const Frame&,int percent=35) const;
    bool fresh() const{return strong;}
    bool matches(const Str& text) const{return caption==text;}
    bool present(const Frame& f) const{return strokes.size()>=8 && !lost(f);}
};

class OcrGpu;
struct OcrFailures{
    unsigned count=0;
    Clock::time_point retry{};
    bool failed(Clock::time_point now,bool deviceLost){
        retry=now+std::chrono::milliseconds(120*(1<<std::min(count,2u)));
        return deviceLost || ++count>=3;
    }
};
enum class NarrationScan { Auto, Skip, Confirmed };
class Ocr{
    std::array<OcrFailures,2> failures{};
    bool lastUi=false;
    Result<Blocks> scanRaw(const Frame&,Rect,const Config&,bool,bool skills=false,NarrationScan narrationMode=NarrationScan::Auto);
    std::unique_ptr<OcrGpu> gpu;
    Blocks scanGpu(const Frame&,Rect,const Config&,bool,bool skills=false,NarrationScan narrationMode=NarrationScan::Auto);
    void fallback();
    winrt::Windows::Media::Ocr::OcrEngine engine{nullptr};
    std::optional<Frame::Hash> titleHash;
    Rect titleBounds{};
    Blocks title;
    TitleInk cachedInk;
    void appendHeading(const Frame&,Rect,bool,Blocks&,const std::function<Blocks()>&);
    Blocks read(const Frame&,Rect,bool,bool,double forcedScale=0);
    void refineLabels(const Frame&,Rect,Blocks&);
public:
    Ocr();
    ~Ocr();
    void clearTitle();
    Str requested,requestedModel,adapter,notice,tier;
    double inferenceMs=0;
    int reused=0;
    bool accelerated()const{return bool(gpu);}
    Clock::time_point retryAt()const{return gpu?failures[lastUi].retry:Clock::time_point{};}
    void prepare(const Str&,const Path& directory=root/L"ocr_gpu",const Str& model=L"auto",Cancel cancelled=[]{return false;});
    Result<Blocks> scan(const Frame&,Rect,const Config&,bool,bool skills=false,NarrationScan narrationMode=NarrationScan::Auto);
};
}
