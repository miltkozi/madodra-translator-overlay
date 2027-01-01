#include "mobile_internal.h"
#include "portable/protocol_json.h"

namespace md {
namespace mobile_detail {
static void consumeBytes(size_t count,size_t limit,size_t& remaining){
    require(count<=limit && count<=remaining,"Mobile UTF-8 budget exceeded");
    remaining-=count;
}
Rect intersect(Rect a,Rect b){
    int x=std::max(a.x,b.x),y=std::max(a.y,b.y);
    int w=std::min(a.right(),b.right())-x,h=std::min(a.bottom(),b.bottom())-y;
    return w>0 && h>0?Rect{x,y,w,h}:Rect{};
}
static Rect boxPixels(const MobileBox& box,Rect image){
    auto r=box.bounds;
    if(!box.normalized)r={r.x/image.w,r.y/image.h,r.w/image.w,r.h/image.h};
    require(r.x>=0 && r.y>=0 && r.w>0 && r.h>0 && r.x+r.w<=1.000001 && r.y+r.h<=1.000001 &&
            box.confidence>=0 && box.confidence<=1,"Invalid OCR box");
    return r.pixels(image);
}

static Detections validateOcr(std::span<const MobileBox> boxes,Rect image){
    require(boxes.size()<=4096,"Excessive OCR detections");
    size_t remaining=MobileLimits::ocrBatch;
    for(const auto& box:boxes)consumeBytes(box.text.size(),MobileLimits::ocrBox,remaining);
    Detections result;
    result.reserve(boxes.size());
    for(const auto& box:boxes)
        result.push_back({boxPixels(box,image),trim(utf8ToStr(box.text)),box.confidence});
    return result;
}

void LabelPlan::prepare(Blocks& rows,Translation tx,MobileBatch& out,std::span<const uint8_t> parked){
    Blocks visible;
    tasks=planLabels(rows,tx.cache,{},visible);
    if(!parked.empty()){
        for(auto& task:tasks)
            std::erase_if(task.destinations,[&](size_t index){return parked[index]!=0;});
        std::erase_if(tasks,[](const LabelTask& task){return task.destinations.empty();});
    }
    for(auto& task:tasks)out.requests.push_back(tx.request(task.text));
}

void LabelPlan::resolve(Blocks& rows,std::vector<Str>& answers,PendingWrites& writes){
    for(size_t i=0;i<tasks.size();++i){
        if(answers[i].empty())continue;
        auto& task=tasks[i];
        for(auto dest:task.destinations)rows[dest].ko=answers[i];
        writes.emplace_back(TranslationKeys{}.ui+task.text,std::move(answers[i]));
    }
}
}
using namespace mobile_detail;

MobileBatch FrameDecision::snapshot()const{
    MobileBatch out{};
    out.replace=hudChanged;
    out.captions=uiCaptions;
    if(out.captions.empty())for(const auto& row:hudBlocks){
        out.captions.push_back({row.kind,{strToUtf8(row.ja),strToUtf8(row.ko)},row.box,
            row.noErase?Rect{}:row.box,row.lines,row.ruby,row.inkHeight,row.leading,row.singleLine,row.eraseBottom});
    }
    return out;
}

struct MobileEngine::State {
    std::mutex mutex;
    MobileOptions options;
    GlossarySnapshot glossary=std::make_shared<const GlossaryMatcher>();
    Cache cache;
    // The mobile cache is private and read only by an OCR transaction.
    // Publish a whole batch by swap. Materialize it before the next read,
    // keeping the batch intact if any individual Cache::set throws.
    PendingWrites committedWrites;
    // A frame change destroys the job before translation workers drain. Keep
    // only the indexed UI sources until commit, glossary change or next OCR.
    uint64_t uiTicket{};
    std::vector<std::string> uiInputs;
    void prepareCache(){
        for(const auto& [key,value]:committedWrites)cache.set(key,value);
        committedWrites.clear();
    }
    History history;
    SceneRouter router;
    FrameAnalysis analysis,sourceFacts,latestFacts;
    LayoutProfile profile=LayoutProfile::touchOnly();
    // Retain exactly three allocations across cancellation, invalidation and
    // completion. Only a live job may read jobFrame or its latest capture.
    OwnedFrame scratch,jobFrame,latest;
    StoryState story;
    UiState ui;
    BattleState battle;
    // Match capture dimensions, independent of position or band. A bad
    // detector shape must not stall observation or other battle crops.
    struct Cooling {int w,h; Clock::time_point until;};
    std::vector<Cooling> cooling;
    Clock::time_point blockedUntil(Rect r)const{
        for(auto& c:cooling)if(r.w==c.w && r.h==c.h)return c.until;
        return Clock::time_point::min();
    }
    bool pendingClear=false;
    Rect area{},image{},storyView{},uiView{};
    bool initialized=false;
    SceneKind scene=SceneKind::Unknown;
    RoutePolicy routing;
    uint64_t sequence{};
    std::unique_ptr<Job> job;
    explicit State(std::unique_ptr<SceneModel> model):router(std::move(model)){}
    void leaveRoute(){
        // Route changes invalidate both staged replies and their evidence.
        // History, cache and the monotonic ticket sequence survive.
        job.reset();
        story={};
        ui={};
        battle={};
    }
    void resetCapture(RoutePolicy nextRoute={}){
        pendingClear|=initialized;
        leaveRoute();
        router.reset();
        routing=nextRoute;
        initialized=false;
    }
    Job& pending(uint64_t ticket){
        if(!job || job->id!=ticket)throw StaleCapture("Stale mobile capture");
        return *job;
    }
    Translation translation(){return {cache,history,glossary.get(),options};}
    Job& begin(Time now){
        job=std::make_unique<Job>();
        job->captured=now;
        job->id=++sequence;
        return *job;
    }

    void commit(Job& j){
        require(j.phase==JobPhase::Staged,"Unprepared mobile commit");
        auto source=sourceFacts.borrow(jobFrame,profile,uiView);
        GlossaryScope scope(glossary);
        try{
            std::visit([&](auto& work){
                using T=std::decay_t<decltype(work)>;
                if constexpr(std::is_same_v<T,StoryJob>){
                    std::optional<BorrowedFrame> live;
                    if(work.latestAt)live.emplace(latestFacts.borrow(latest,profile,uiView));
                    story.commit(work,j,source,live?&*live:nullptr,history);
                }else if constexpr(std::is_same_v<T,UiJob>)ui.commit(work,j,source);
                else battle.commit(work,j,source,cache);
            },j.payload);
        }catch(const StaleCapture&){
            job.reset();
            throw;
        }
        committedWrites.swap(j.writes);
        uiInputs.clear();
        job.reset();
    }

    template<class Reply>
    static std::vector<Str> decodeReplies(std::span<const Reply> replies,size_t count){
        // Borrow both ordered and indexed input. Check the whole byte budget
        // before allocating answers, decoding UTF-8 or copying any reply.
        auto replyAt=[&](size_t i)->std::pair<size_t,std::string_view>{
            if constexpr(std::is_same_v<Reply,std::string>)return {i,replies[i]};
            else return {replies[i].index,replies[i].text};
        };
        size_t remaining=MobileLimits::replyBatch;
        for(size_t i=0;i<replies.size();++i)
            consumeBytes(replyAt(i).second.size(),MobileLimits::reply,remaining);
        std::vector<Str> answers(count);
        for(size_t i=0;i<replies.size();++i){
            const auto [index,value]=replyAt(i);
            require(index<count && answers[index].empty(),"Invalid reply index");
            answers[index]=trim(utf8ToStr(value));
            require(!answers[index].empty(),"Empty translation");
        }
        return answers;
    }

    template<class Reply=IndexedReply>
    MobileBatch publish(std::span<const Reply> replies,UiStatus status,Clock::time_point now){
        auto& j=*job;
        require(j.phase==JobPhase::AwaitingReply,"Unexpected completion");
        const size_t count=std::visit([](const auto& work){return work.count();},j.payload);
        const bool partial=status==UiStatus::Partial;
        require(partial?(j.ui() && replies.size()<count):replies.size()==count,"Translation count mismatch");
        auto answers=decodeReplies(replies,count);
        MobileBatch out{j.id,{},{},true};
        std::visit([&](auto& work){
            using T=std::decay_t<decltype(work)>;
            if constexpr(std::is_same_v<T,StoryJob>)story.stage(work,j,answers,translation(),out,area);
            else{
                work.labels.resolve(j.rows,answers,j.writes);
                if constexpr(std::is_same_v<T,UiJob>){
                    auto source=sourceFacts.borrow(jobFrame,profile,uiView);
                    ui.stage(work,j,partial,!replies.empty(),now,source,options.mode==DisplayMode::AutoRoute,out);
                }else battle.stage(work,partial,now,out);
            }
        },j.payload);
        j.phase=JobPhase::Staged;
        if(!options.deferCommit)commit(j);
        return out;
    }
};

MobileEngine::MobileEngine(MobileOptions options,std::unique_ptr<SceneModel> model)
    :state(std::make_unique<State>(std::move(model))){configure(options);}
MobileEngine::~MobileEngine()=default;
void MobileEngine::configure(MobileOptions options){
    auto i=options.insets;
    const auto mask=options.hybridSubtitleMask;
    require(mask==Rect{} || (options.mode==DisplayMode::StorySubtitle &&
            mask.x>=0 && mask.y>=0 && mask.w>0 && mask.h>0),"Invalid hybrid subtitle mask");
    require(i.left>=0 && i.top>=0 && i.right>=0 && i.bottom>=0 &&
            std::isfinite(options.aspect) && options.aspect>=0 &&
            options.contextTurns>=0 && options.contextTurns<=16,"Invalid mobile configuration");
    std::lock_guard lock(state->mutex);
    state->options=options;
    state->profile=mask.w?LayoutProfile::hybrid():options.profile;
    state->router.setProfile(state->profile);
    while(state->history.size()>size_t(options.contextTurns))state->history.pop_front();
    state->resetCapture();
}
void MobileEngine::resetCapture(){
    std::lock_guard lock(state->mutex);
    state->resetCapture();
}
void MobileEngine::resetHistory(){
    std::lock_guard lock(state->mutex);
    state->history.clear();
    state->resetCapture();
}
void MobileEngine::loadGlossary(std::string_view text){
    require(text.size()<=MobileLimits::glossary,"Glossary byte budget exceeded");
    for(auto lines=text;!lines.empty();){
        const auto end=lines.find('\n');
        require(lines.substr(0,end).size()<=MobileLimits::glossaryLine,"Glossary line too long");
        if(end==lines.npos)break;
        lines.remove_prefix(end+1);
    }
    if(text.starts_with("\xef\xbb\xbf"))text.remove_prefix(3);
    auto snapshot=std::make_shared<const GlossaryMatcher>(utf8ToStr(text));
    std::lock_guard lock(state->mutex);
    state->glossary=std::move(snapshot);
    state->cache.clear();
    state->uiInputs.clear();
    state->committedWrites.clear();
    state->history.clear();
    state->resetCapture();
}
FrameDecision MobileEngine::ingestFrame(FrameView source,Clock::time_point now,bool ocrAvailable){
    auto& s=*state;
    std::lock_guard lock(s.mutex);
    validateSize(source.width,source.height);
    std::erase_if(s.cooling,[&](const auto& c){return now>=c.until;});
    const auto uiView=viewport(source.width,source.height,s.options.insets,0);
    const bool automatic=s.options.mode==DisplayMode::AutoRoute;
    auto storyView=viewport(source.width,source.height,s.options.insets,s.options.aspect);
    if(automatic && s.options.aspect>0){
        // Center physically whenever the full story image fits both safe edges.
        const int x=(source.width-storyView.w)/2;
        if(x>=uiView.x && x+storyView.w<=uiView.right())storyView.x=x;
    }
    auto v=storyView;
    require(supportedView(v.w,v.h),"Game viewport below 320x180");
    const auto mask=s.options.hybridSubtitleMask;
    require(mask.x<=source.width-mask.w && mask.y<=source.height-mask.h,"Hybrid mask outside capture");
    s.analysis.invalidate();
    auto& pixels=s.scratch;
    source.copyInto(pixels);
    pixels.content=v;
    pixels.hybridSubtitleMask=mask;
    auto frame=s.analysis.borrow(pixels,s.profile,uiView);
    if(s.storyView!=storyView || s.uiView!=uiView || s.image!=frame.rect()){
        s.resetCapture();
        s.storyView=storyView;s.uiView=uiView;
        s.image=frame.rect();
    }
    Rect battleView=storyView;
    auto detected=s.router.classify(frame,v);
    bool provisional=s.router.provisional();
    if(uiView!=v && s.options.mode!=DisplayMode::InPlace)
        BattleState::detect(frame,uiView,automatic,detected,provisional,battleView);
    const bool activeDialogue=s.job && !s.job->ui();
    const auto route=s.routing.select(detected,provisional,s.options.mode==DisplayMode::InPlace,
                                      routeFor(s.scene),s.story.tracker.display,&frame,now,activeDialogue);
    if(s.routing.movieGap){
        if(s.initialized)s.resetCapture(s.routing);
        FrameDecision gap{0,v,SceneKind::Story,std::exchange(s.pendingClear,false),false};
        gap.clearReason="movieGap";
        return gap;
    }
    // Story-only can start in either Story or Unknown. Keep that identity
    // across both translation and publication while the HUD is uncertain.
    if(provisional && !automatic)
        detected=(activeDialogue || s.story.tracker.display.inStory())?s.scene:SceneKind::Unknown;
    else if(route==ScanRoute::Dialogue)detected=SceneKind::Story;
    const bool ui=s.options.mode==DisplayMode::InPlace ||
                  (automatic && route!=ScanRoute::Dialogue && route!=ScanRoute::Pause);
    const bool battle=automatic && (route==ScanRoute::Commands || route==ScanRoute::Skills);
    if(ui)v=battle?battleView:uiView;
    frame.content=pixels.content=s.area=v;
    FrameDecision decision{0,v,detected,false,ui};
    if(detected==SceneKind::Transition || (!ui && !storyAllowed(detected))){
        s.resetCapture();
        decision.clear=std::exchange(s.pendingClear,false);
        decision.clearReason=detected==SceneKind::Transition?"transition":"nonStory";
        return decision;
    }
    decision.clear=std::exchange(s.pendingClear,false);
    const bool force=!s.initialized || s.scene!=detected;
    decision.clearReason=s.initialized?"route":"capture";
    const bool wasDialogue=routeFor(s.scene)==ScanRoute::Dialogue;
    if(automatic && s.initialized && (wasDialogue!=(route==ScanRoute::Dialogue) || s.battle.hud.active!=battle ||
       (battle && s.battle.view!=v))){
        decision.clear=true;
        s.leaveRoute();
    }
    s.initialized=true;
    s.scene=detected;
    Observation observation{frame,decision,now,force,automatic,ocrAvailable,s.job.get(),s.blockedUntil(s.image)};
    if(battle){
        auto crop=s.battle.observe(observation,[&](Rect r){return now>=s.blockedUntil(r);});
        if(decision.cancelledTicket)s.job.reset();
        if(!crop)return decision;
        s.begin(now).payload=std::move(*crop);
    }else if(ui){
        const bool due=s.ui.observe(observation,s.storyView);
        if(decision.clear || decision.cancelledTicket)s.job.reset();
        if(!due){
            if(s.job && s.job->phase==JobPhase::AwaitingOcr){
                std::swap(s.latest,pixels);
                s.job->get<UiJob>()->latestAt=now;
            }
            return decision;
        }
        auto& job=s.begin(now);
        job.payload=s.ui.begin(job,decision.reuseUi);
    }else{
        auto work=s.story.observe(observation,provisional,s.routing.subtitleBar);
        if(decision.clear)s.job.reset();
        if(!work){
            if(s.job){
                std::swap(s.latest,pixels);
                s.job->get<StoryJob>()->latestAt=now;
            }
            return decision;
        }
        s.begin(now).payload=std::move(*work);
    }
    decision.ticket=s.job->id;
    std::swap(s.jobFrame,pixels);
    return decision;
}

MobileBatch MobileEngine::ingestOcr(uint64_t ticket,std::span<const MobileBox> boxes,Clock::time_point now){
    auto& s=*state;
    std::lock_guard lock(s.mutex);
    GlossaryScope scope(s.glossary);
    auto& j=s.pending(ticket);
    require(j.phase==JobPhase::AwaitingOcr,"OCR already submitted");
    if(auto* ui=j.get<UiJob>();ui && ui->source==UiJob::Source::Retained)
        require(boxes.empty(),"Unexpected OCR on retained UI retry");
    auto detections=validateOcr(boxes,s.image);
    s.prepareCache();
    s.uiInputs.clear();
    auto source=s.sourceFacts.borrow(s.jobFrame,s.profile,s.uiView);
    MobileBatch out{ticket,{},{},false};
    try{
        if(auto* story=j.get<StoryJob>()){
            if(!s.story.submitOcr(*story,j,source,std::move(detections),s.translation(),out)){
                s.job.reset();
                return out;
            }
        }else if(auto* ui=j.get<UiJob>()){
            std::optional<BorrowedFrame> live;
            if(ui->latestAt)live.emplace(s.latestFacts.borrow(s.latest,s.profile,s.uiView));
            s.ui.submitOcr(*ui,j,s.scene,source,live?&*live:nullptr,std::move(detections),s.translation(),out);
        }else s.battle.submitOcr(*j.get<BattleJob>(),j,source,std::move(detections),s.translation(),out);
    }catch(const StaleCapture&){
        s.job.reset();
        throw;
    }
    j.phase=JobPhase::AwaitingReply;
    if(out.requests.empty())return s.publish({},UiStatus::Complete,now);
    if(j.ui() && s.options.deferCommit){
        s.uiTicket=ticket;
        for(const auto& request:out.requests)s.uiInputs.push_back(request.input);
    }
    out.nextDueMs=s.ui.delayMs(s.options.mode==DisplayMode::AutoRoute,now);
    return out;
}
MobileBatch MobileEngine::complete(uint64_t ticket,std::span<const std::string> translations,Clock::time_point now){
    std::lock_guard lock(state->mutex);
    state->pending(ticket);
    GlossaryScope scope(state->glossary);
    return state->publish(translations,UiStatus::Complete,now);
}
MobileBatch MobileEngine::completeUi(uint64_t ticket,std::span<const IndexedReply> replies,UiStatus status,
                                     Clock::time_point now){
    std::lock_guard lock(state->mutex);
    require(state->pending(ticket).ui(),"Expected UI ticket");
    GlossaryScope scope(state->glossary);
    return state->publish(replies,status,now);
}
void MobileEngine::cacheCancelledUi(uint64_t ticket,std::span<const IndexedReply> replies){
    auto& s=*state;
    std::lock_guard lock(s.mutex);
    if(ticket!=s.uiTicket || s.uiInputs.empty())return;
    auto answers=State::decodeReplies(replies,s.uiInputs.size());
    PendingWrites writes;
    for(auto& reply:replies)
        writes.emplace_back(TranslationKeys{}.ui+utf8ToStr(s.uiInputs[reply.index]),std::move(answers[reply.index]));
    s.committedWrites.swap(writes);
    s.uiInputs.clear();
}
void MobileEngine::deferOcr(uint64_t ticket,int64_t delayMs,Clock::time_point now){
    auto& s=*state;
    std::lock_guard lock(s.mutex);
    auto& j=s.pending(ticket);
    auto* ui=j.get<UiJob>();
    require(j.phase==JobPhase::AwaitingOcr && (!ui || ui->source==UiJob::Source::Fresh) &&
            delayMs>0 && delayMs<=30000,"Invalid OCR cooldown");
    const auto until=now+std::chrono::milliseconds(delayMs);
    if(auto* story=j.get<StoryJob>();story && story->layout.subtitles)s.story.subtitleCooldown=until;
    else{
        auto* battle=j.get<BattleJob>();
        const auto r=battle?battle->originalCrop:s.image;
        if(s.cooling.size()>=32)s.cooling.erase(s.cooling.begin());
        s.cooling.push_back({r.w,r.h,until});
    }
    if(ui)s.ui.automatic.request(now);
    s.job.reset();
}
void MobileEngine::setUiRetry(uint64_t ticket,int64_t delayMs,bool attempted){
    std::lock_guard lock(state->mutex);
    auto& j=state->pending(ticket);
    require(j.ui() && j.phase==JobPhase::AwaitingReply && delayMs>=0 && delayMs<=30000,"Invalid UI retry");
    if(auto* ui=j.get<UiJob>())ui->retryDelay=delayMs;
    else{
        auto& battle=*j.get<BattleJob>();
        battle.retryDelay=delayMs;
        battle.attempted=attempted;
    }
}
void MobileEngine::commit(uint64_t ticket){
    std::lock_guard lock(state->mutex);
    state->commit(state->pending(ticket));
}
void MobileEngine::cancel(uint64_t ticket){
    std::lock_guard lock(state->mutex);
    if(auto* battle=state->pending(ticket).get<BattleJob>()){
        state->battle.cancel(*battle);
        state->job.reset();
    }else state->resetCapture();
}
Endpoint MobileEngine::validateEndpoint(TranslateProvider provider,std::string_view url,std::string_view region){
    (void)providerKey(provider);
    validateAzureRegion(utf8ToStr(region));
    return parseEndpoint(provider,utf8ToStr(url));
}

namespace {
using protocol::quote;
std::string rectJson(Rect r){
    return "["+std::to_string(r.x)+","+std::to_string(r.y)+","+std::to_string(r.w)+","+std::to_string(r.h)+"]";
}
std::string pairJson(const TextPair& pair){
    return "{\"source\":"+quote(pair.source)+",\"target\":"+quote(pair.target)+"}";
}
std::string arrayJson(const auto& entries,auto encode){
    std::string out="[";
    for(auto& item:entries){
        if(out.size()>1)out+=',';
        out+=encode(item);
    }
    return out+']';
}
}
std::string MobileBatch::json()const{
    auto request=[index=size_t{}](const MobileRequest& r)mutable{
        return "{\"index\":"+std::to_string(index++)+",\"input\":"+quote(r.input)+",\"dialogue\":"+(r.dialogue?"true":"false")+
               ",\"context\":"+arrayJson(r.context,pairJson)+",\"terms\":"+arrayJson(r.terms,pairJson)+"}";
    };
    auto caption=[](const MobileCaption& c){
        return "{\"kind\":"+std::to_string(int(c.kind))+",\"text\":"+pairJson(c.text)+
               ",\"placement\":"+rectJson(c.placement)+",\"erase\":"+rectJson(c.erase)+
               ",\"inkHeight\":"+std::to_string(c.inkHeight)+",\"leading\":"+(c.leading?"true":"false")+
               ",\"singleLine\":"+(c.singleLine?"true":"false")+",\"eraseBottom\":"+std::to_string(c.eraseBottom)+
               ",\"lines\":"+arrayJson(c.lines,rectJson)+",\"ruby\":"+arrayJson(c.ruby,rectJson)+"}";
    };
    return "{\"ticket\":"+std::to_string(ticket)+",\"replace\":"+(replace?"true":"false")+
           ",\"nextDueMs\":"+std::to_string(nextDueMs)+",\"identity\":"+arrayJson(identity,quote)+
           ",\"requests\":"+arrayJson(requests,request)+",\"captions\":"+arrayJson(captions,caption)+"}";
}
}
