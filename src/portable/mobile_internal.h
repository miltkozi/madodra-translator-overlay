#pragma once
#include "portable/mobile_engine.h"
#include "frame_observations.h"
#include "route_policy.h"
#include "scan_scheduler.h"
#include "translation_plan.h"
#include "ui_anchor_observer.h"
#include <map>

namespace md::mobile_detail {
using Time=Clock::time_point;
struct Detection { Rect box; Str text; float confidence; };
using Detections=std::vector<Detection>;
Rect intersect(Rect,Rect);

struct Translation {
    Cache& cache;
    History& history;
    const GlossaryMatcher* glossary;
    const MobileOptions& options;
    MobileRequest request(const Str& input,bool dialogue=false)const{
        return protocol::snapshot(input,history,!dialogue,glossary);
    }
};

struct LabelPlan {
    std::vector<LabelTask> tasks;
    void prepare(Blocks&,Translation,MobileBatch&,std::span<const uint8_t> parked={});
    void resolve(Blocks&,std::vector<Str>&,PendingWrites&);
};
struct DialogueInk { Rect upper{},lower{}; };
struct StoryJob {
    uint64_t centerGeneration{};
    std::optional<Time> latestAt;
    ScanPolicy layout;
    DialogueInk ink;
    NarrationScan pass=NarrationScan::Skip;
    bool centered=false;
    StoryPlan plan;
    History nextHistory;
    size_t count()const{return plan.pending.size();}
};
using ParkedRows=std::map<std::array<int,4>,UiSnapshot::LabelStamp>;
struct UiJob {
    enum class Source { Fresh, Retained };
    Source source=Source::Fresh;
    uint64_t capturedThrough{};
    std::optional<Time> latestAt;
    struct Unparked {Rect region; Time changedAt;};
    std::vector<Unparked> unparked;
    std::unique_ptr<UiObserver> candidate;
    ParkedRows parked;
    LabelPlan labels;
    std::optional<int64_t> retryDelay;
    struct Publication {
        enum class FollowUp { None, Rescan, VerifyEmpty };
        FollowUp followUp=FollowUp::None;
        Time requested{};
        bool replace=true;
        std::optional<Time> retryAt;
        void apply(AutoScan&)const noexcept;
    } publication;
    size_t count()const{return labels.tasks.size();}
};
struct BattleJob {
    BattleHud::Crop crop;
    Rect originalCrop; // Fixed even when the enemy moves during OCR.
    std::optional<BattleHud::Plate> plate;
    LabelPlan labels;
    bool attempted=false;
    std::optional<int64_t> retryDelay;
    std::optional<Time> retryAt;
    size_t count()const{return labels.tasks.size();}
};
enum class JobPhase { AwaitingOcr, AwaitingReply, Staged };
struct Job {
    uint64_t id;
    Time captured;
    std::variant<StoryJob,UiJob,BattleJob> payload;
    JobPhase phase=JobPhase::AwaitingOcr;
    Blocks rows{};
    PendingWrites writes{};
    template<class T> T* get(){return std::get_if<T>(&payload);}
    bool ui()const{return !std::holds_alternative<StoryJob>(payload);}
};

// Borrowed for a single observation. Only the coordinator retires a ticket.
struct Observation {
    const Frame& frame;
    FrameDecision& decision;
    Time now;
    bool force,automatic,available;
    Job* job;
    Time blockedUntil;
};
struct StoryState {
    StoryTracker tracker;
    std::optional<Time> subtitleCooldown;
    std::optional<StoryJob> observe(const Observation&,bool provisional,bool subtitleBar);
    bool submitOcr(StoryJob&,Job&,const Frame&,Detections,Translation,MobileBatch&);
    void stage(StoryJob&,Job&,std::vector<Str>&,Translation,MobileBatch&,Rect);
    void commit(StoryJob&,Job&,const Frame&,const Frame*,History&);
};

struct UiState {
    AutoScan automatic;
    UiAnchorObserver panels;
    Frame::Hash screen{};
    std::optional<Frame::Hash> interiorBefore;
    std::array<Frame::Hash,2> sideInk{};
    bool lateAdvance=false;
    std::unique_ptr<UiObserver> published,retry;
    ParkedRows parked;
    UiObserver* observed()const{return retry?retry.get():published.get();}
    std::optional<Time> retryAt;
    uint64_t blockedThrough{};
    bool observe(const Observation&,Rect storyView);
    int64_t delayMs(bool autoRoute,Time now)const;
    UiJob begin(Job&,bool reuse);
    void submitOcr(UiJob&,Job&,SceneKind,const Frame&,const Frame*,Detections,Translation,MobileBatch&);
    void stage(UiJob&,Job&,bool partial,bool hasReplies,Time,const Frame&,bool autoRoute,MobileBatch&);
    void commit(UiJob&,Job&,const Frame&);
};

struct BattleState {
    BattleHud hud;
    Rect view{};
    static void detect(const Frame&,Rect safe,bool automatic,SceneKind&,bool& provisional,Rect& battleView);
    std::optional<BattleJob> observe(const Observation&,const std::function<bool(Rect)>& eligible);
    void submitOcr(BattleJob&,Job&,const Frame&,Detections,Translation,MobileBatch&);
    void stage(BattleJob&,bool partial,Time,MobileBatch&);
    void commit(BattleJob&,Job&,const Frame&,Cache&);
    void cancel(const BattleJob& job){hud.retry(job.crop);}
};
}
