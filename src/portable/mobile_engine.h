#pragma once
#include "portable/translation_protocol.h"
#include "battle_hud.h"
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
    bool deferCommit=false; // Validate the latest projection before committing.
    LayoutProfile profile=LayoutProfile::touchOnly();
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
struct MobileCaption {
    BlockKind kind{};
    TextPair text;
    // Protected UI labels and ordinary story captions leave erase empty.
    // Other UI labels bound line/ruby masks. Movie subtitles replace placement.
    Rect placement{},erase{};
    std::vector<Rect> lines,ruby;
    int inkHeight=0;
    bool leading=false,singleLine=false;
    int eraseBottom=0;
};
struct MobileBatch;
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
    int64_t nextDueMs=-1; // Relative, rounded up. -1 means no pending UI pass.
    // C++ HUD snapshots are independent of OCR and of the v2 JNI wire.
    bool hudChanged=false;
    Blocks hudBlocks{};
    std::optional<BattleHud::Crop> battleCrop{};
    uint64_t cancelledTicket{}; // Retire a single job independently of the HUD.
    const char* clearReason="none"; // Static diagnostic token outside the v4 decision vector.
    bool reuseUi=false; // Timed HTTP retry owns the observed OCR rows.
    std::vector<MobileCaption> uiCaptions{};
    MobileBatch snapshot()const;
    bool needsOcr()const{return ticket!=0 && !reuseUi;}
};
using MobileRequest=TranslationTask;
struct StaleCapture:std::runtime_error { using std::runtime_error::runtime_error; };
enum class UiStatus { Complete, Partial };
struct IndexedReply { size_t index; std::string text; };
struct MobileBatch {
    uint64_t ticket{};
    std::vector<MobileRequest> requests;
    std::vector<MobileCaption> captions;
    bool replace=false; // replace the complete layer, including when empty
    int64_t nextDueMs=-1;
    std::vector<std::string> identity{}; // UI sources before cache filtering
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
    void resetCapture(); // Discard frames and staged results, preserving history and cache.
    void loadGlossary(std::string_view);
    // Use monotonic capture times. A changed scene invalidates outstanding tickets.
    // A busy worker can still observe clears without consuming a pending OCR pass.
    FrameDecision ingestFrame(FrameView,Clock::time_point now=Clock::now(),bool ocrAvailable=true);
    MobileBatch ingestOcr(uint64_t ticket,std::span<const MobileBox>,Clock::time_point now=Clock::now());
    // One translation per request in the original order. Invalid batches can be retried.
    MobileBatch complete(uint64_t ticket,std::span<const std::string> translations,
                         Clock::time_point now=Clock::now());
    MobileBatch completeUi(uint64_t ticket,std::span<const IndexedReply>,UiStatus,
                           Clock::time_point now=Clock::now());
    // Only the most recent deferred UI batch can contribute after retirement.
    void cacheCancelledUi(uint64_t ticket,std::span<const IndexedReply>);
    // Zero parks permanent failures, positive values are provider backoff.
    void setUiRetry(uint64_t ticket,int64_t delayMs,bool attempted=true);
    void deferOcr(uint64_t ticket,int64_t delayMs,Clock::time_point now=Clock::now());
    void commit(uint64_t ticket);
    void cancel(uint64_t ticket);
    static Endpoint validateEndpoint(TranslateProvider,std::string_view url,std::string_view region={});
};
}
