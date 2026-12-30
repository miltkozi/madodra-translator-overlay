#pragma once
#include "endpoint_policy.h"
#include "scene_router.h"

namespace md {
// The JNI adapter supplies standard UTF-8 bytes, never modified UTF-8.
// Calls are serialized per instance. Inputs are borrowed only for the call.
// Errors throw std::exception and must be translated at the JNI boundary.
enum class DisplayMode { StorySubtitle, InPlace, AutoRoute };
struct MobileOptions {
    DisplayMode mode=DisplayMode::StorySubtitle;
    Insets insets{};
    double aspect=0; // full safe area, or explicit content aspect such as 16./9
    int contextTurns=4;
    // Exact rectangle already masked by the hybrid StorySubtitle caller.
    // Empty for unmasked capture, including live story and automatic mode.
    Rect hybridSubtitleMask{};
};
// Standard UTF-8 bytes, checked before conversion or batch processing.
struct MobileLimits {
    static constexpr size_t ocrBox=4096,ocrBatch=256*1024;
    static constexpr size_t reply=16*1024,replyBatch=512*1024;
    static constexpr size_t glossaryLine=16*1024,glossary=2*1024*1024;
};
struct MobileBox {
    std::string text;
    Roi bounds; // x,y,width,height relative to the complete input image
    float confidence=1;
    bool normalized=false; // false means pixels
};
struct FrameDecision {
    uint64_t ticket{}; // nonzero only when OCR is due on this capture
    Rect viewport{};
    SceneKind scene{};
    bool clear=false;
    bool ui=false; // The ticket owns its route, even if later frames change scenes.
    Rect ocrRegion{}; // Optional crop in input pixels. Submit boxes in full image coordinates.
    bool subtitlePill=false; // Crop is the measured dark interior, including text margins.
    Rect firstLine{},secondLine{}; // Paired ink only. Keep full-frame OCR for the speaker and narration.
    Rect dialogue{}; // Exact selection bounds for the optional second-line retry.
    bool needsOcr()const{return ticket!=0;}
};
struct TextPair { std::string source,target; };
struct MobileRequest {
    std::string input;
    bool dialogue{};
    std::vector<TextPair> context,terms;
};
struct MobileCaption {
    int kind{};
    TextPair text;
    // Protected UI labels and ordinary story captions leave erase empty.
    // Other UI labels bound line/ruby masks. Movie subtitles replace placement.
    Rect placement{},erase{};
    std::vector<Rect> lines,ruby;
};
struct MobileBatch {
    uint64_t ticket{};
    std::vector<MobileRequest> requests;
    std::vector<MobileCaption> captions;
    bool replace=false; // replace the complete layer, including when empty
    std::string json()const;
};
class MobileEngine {
    struct State;
    std::unique_ptr<State> state;
public:
    explicit MobileEngine(MobileOptions options={},std::unique_ptr<SceneModel> model=nullptr);
    ~MobileEngine();
    void configure(MobileOptions);
    void resetHistory();
    void loadGlossary(std::string_view);
    // Use monotonic capture times. A changed scene invalidates outstanding tickets.
    // A busy worker can still observe clears without consuming a pending OCR pass.
    FrameDecision ingestFrame(FrameView,Clock::time_point now=Clock::now(),bool ocrAvailable=true);
    MobileBatch ingestOcr(uint64_t ticket,std::span<const MobileBox>);
    // One translation per request in the original order. Invalid batches can be retried.
    MobileBatch complete(uint64_t ticket,std::span<const std::string> translations);
    void cancel(uint64_t ticket);
    static Endpoint validateEndpoint(TranslateProvider,std::string_view url,std::string_view region={});
};
}
