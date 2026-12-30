#include "portable/mobile_engine.h"
#include "erase.h"
#include "frame_observations.h"
#include "scan_scheduler.h"
#include "route_policy.h"
#include "translation_plan.h"
#include "ui_ocr.h"
#include "madodra_text_rules.h"

namespace md {
namespace {
void consumeBytes(size_t count,size_t limit,size_t& remaining){
    require(count<=limit && count<=remaining,"Mobile UTF-8 budget exceeded");
    remaining-=count;
}
Rect intersect(Rect a,Rect b){
    int x=std::max(a.x,b.x),y=std::max(a.y,b.y);
    int w=std::min(a.right(),b.right())-x,h=std::min(a.bottom(),b.bottom())-y;
    return w>0 && h>0?Rect{x,y,w,h}:Rect{};
}
Rect boxPixels(const MobileBox& box,Rect image){
    auto r=box.bounds;
    if(!box.normalized)r={r.x/image.w,r.y/image.h,r.w/image.w,r.h/image.h};
    require(r.x>=0 && r.y>=0 && r.w>0 && r.h>0 && r.x+r.w<=1.000001 && r.y+r.h<=1.000001 &&
            box.confidence>=0 && box.confidence<=1,"Invalid OCR box");
    return r.pixels(image);
}

// ML Kit scores are not PP-OCR probabilities. For a single Japanese line
// on a dark movie plate, corroborate weak or poorly fitted boxes
// against the original pixels before applying the usual story filters.
std::optional<Rect> movieInk(const Frame& f,Rect view,Rect band,Rect r){
    if(intersect(r,band)!=r || r.h<view.h/90 || r.w<view.h/60)return {};
    const bool pill=band!=letterboxBand.pixels(view);
    int top=band.bottom(),bottom=band.y,lit=0,dark=0;
    const int step=std::max(1,r.w/256);
    for(int y=band.y;y<band.bottom();++y){
        auto row=f.pixels().data()+size_t(y)*f.w;
        int strokes=0;
        for(int x=r.x;x<r.right();x+=step){
            const int l=luminance(row[x]);
            strokes+=l>100;
            dark+=l<(pill?85:48);
        }
        if(strokes>=2){
            top=std::min(top,y);
            bottom=y+1;
            lit+=strokes;
        }
    }
    const int height=bottom-top;
    if(height<view.h/60 || height>view.h/12 || lit<height ||
       dark*100<(pill?60:75)*((r.w+step-1)/step)*band.h ||
       2*(std::min(bottom,r.bottom())-std::max(top,r.y))<std::min(height,r.h))return {};
    return Rect{r.x,top,r.w,height};
}


struct DialogueInk { Rect upper{},lower{}; };
DialogueInk dialogueInk(const Frame& f,Rect band){
    const int half=band.h/2;
    auto lower=storyBaselineInk(f,{band.x,band.y+half,band.w,band.h-half});
    if(!lower.w || lower.y<=band.y+half)return {};
    auto upper=storyBaselineInk(f,{band.x,band.y,band.w,half});
    if(!upper.w || upper.bottom()>=band.y+half)return {};
    return {upper,lower};
}

bool coversInk(Rect r,Rect ink){
    auto overlap=intersect(r,ink);
    return overlap.w*2>=std::max(r.w,ink.w) && overlap.h*2>=std::max(r.h,ink.h);
}

Blocks postprocess(const Frame& f,const LayoutConfig& layout,SceneKind scene,bool ui,
                   NarrationScan pass,DialogueInk ink,std::span<const MobileBox> boxes){
    require(boxes.size()<=4096,"Excessive OCR detections");
    size_t remaining=MobileLimits::ocrBatch;
    for(const auto& box:boxes)consumeBytes(box.text.size(),MobileLimits::ocrBox,remaining);
    const auto view=f.view();
    const bool battle=scene==SceneKind::BattleAction || scene==SceneKind::BattleCommand;
    Blocks rows;
    std::optional<Block> weak;
    for(const auto& b:boxes){
        auto r=intersect(boxPixels(b,f.rect()),view);
        auto text=trim(utf8ToStr(b.text));
        if(!r.w || text.empty())continue;
        if(ink.lower.w && b.confidence<.52f){
            if(r.h>=view.h/60 && r.h<=view.h/12 && coversInk(r,ink.lower) && japanese(text) &&
               !textRules::floorText(text) && !textRules::matches(text,textRules::nonDialogue) &&
               f.strokeCount(r)>=16 && (!weak || b.confidence>weak->confidence)){
                weak=Block{BlockKind::Dialogue,r,std::move(text),{},{r}};
                weak->confidence=b.confidence;
            }
            continue;
        }
        if(!ui && layout.subtitles && boxes.size()==1 &&
           (b.confidence<.78f || r.h<view.h/60 || r.h>view.h/12) && japanese(text)){
            const auto band=layout.regions[1].pixels(view);
            if(band==letterboxBand.pixels(view) || band==mobileSubtitlePill(f,view)){
                if(auto movie=movieInk(f,view,band,r)){
                    // Leave the desktop confidence unset. selectStory still
                    // checks Japanese, centering, size and short-reaction ink.
                    rows.push_back(Block{BlockKind::Dialogue,*movie,std::move(text),{},{*movie}});
                    continue;
                }
            }
        }
        appendDetection(f,rows,r,std::move(text),b.confidence,ui,battle);
    }
    std::ranges::sort(rows,{},[](const Block& b){return b.box.y*2+b.box.h;});
    auto speaker=ui || layout.subtitles?Rect{}:speakerCrop(f,view,layout.regions[0].pixels(view));
    removeRuby(rows,ui?RubyMode::EraseOnly:RubyMode::Story,speaker);
    // Confirm an actual first dialogue line independently of detector order.
    // A weak second box alone must never preempt centered narration.
    if(weak){
        auto recognized=[&](Rect baseline){
            return std::ranges::any_of(rows,[&](const Block& b){
                auto r=b.box;
                return r.h>=view.h/60 && r.h<=view.h/12 && coversInk(r,baseline) &&
                       inside(r,layout.regions[1].pixels(view)) && japanese(b.ja) &&
                       !textRules::floorText(b.ja) && !textRules::matches(b.ja,textRules::nonDialogue);
            });
        };
        if(recognized(ink.upper) && !recognized(ink.lower))rows.push_back(std::move(*weak));
    }
    if(ui){
        for(auto& b:rows)if(!guideRow(b.box,view))normalizeLabel(b,view);
        arrangeUi(f,view,rows);
    }else{
        std::optional<Block> name,body;
        if(!selectStory(f,view,layout,speaker,rows,name,body))return {};
        if(body){
            rows.clear();
            if(name)rows.push_back(std::move(*name));
            rows.push_back(std::move(*body));
        }else if(!layout.subtitles && allowNarration(pass,f,view)){
            const auto band=narrationBand.pixels(view);
            std::erase_if(rows,[&](const Block& b){return !inside(b.box,band);});
            rows=narration(joinNarration(std::move(rows)),view);
        }else rows.clear();
    }
    finishOcr(f,view,layout,ui,false,false,rows);
    if(ui)splitResultLabels(f,view,rows);
    return rows;
}
}

struct MobileEngine::State {
    std::mutex mutex;
    MobileOptions options;
    GlossarySnapshot glossary=std::make_shared<const GlossaryMatcher>();
    Cache cache;
    History history;
    SceneRouter router;
    FrameAnalysis analysis;
    // Retain exactly three allocations across cancellation, invalidation and
    // completion. Only a live job may read jobFrame or its latest capture.
    OwnedFrame scratch,jobFrame,latest;
    StoryTracker tracker;
    AutoScan automatic;
    Frame::Hash screen{};
    std::optional<UiSnapshot> snapshot;
    bool pendingClear=false;
    Rect area{},image{};
    bool initialized=false;
    SceneKind scene=SceneKind::Unknown;
    RoutePolicy routing;
    uint64_t sequence{};
    struct Job {
        uint64_t id{},centerGeneration{};
        // Before OCR supplies label geometry keep only the latest capture
        // so we can validate the original boxes against it on submission.
        bool hasLatest=false;
        Clock::time_point latestAt{};
        Clock::time_point captured;
        ScanPolicy layout;
        DialogueInk ink;
        NarrationScan pass=NarrationScan::Skip;
        bool ui=false,centered=false,awaitingReply=false;
        Blocks rows;
        StoryPlan story;
        PendingWrites writes;
        History nextHistory;
        bool staged=false;
        std::vector<LabelTask> labels;
    };
    std::unique_ptr<Job> job;
    explicit State(std::unique_ptr<SceneModel> model):router(std::move(model)){}
    void resetCapture(RoutePolicy nextRoute={}){
        pendingClear|=initialized;
        job.reset();
        snapshot.reset();
        tracker={};
        automatic={};
        router.reset();
        routing=nextRoute;
        initialized=false;
    }
    void invalidateUi(const Frame::Hash& hash,Clock::time_point now){
        screen=hash;
        automatic.changed(now);
        job.reset();
        snapshot.reset();
    }
    Job& pending(uint64_t ticket){
        if(!job || job->id!=ticket)throw StaleCapture("Stale mobile capture");
        return *job;
    }
    MobileRequest request(const Str& input,bool dialogue)const{
        MobileRequest result{strToUtf8(input),dialogue,{},{}};
        Str context;
        if(dialogue)for(auto& [source,target]:history){
            result.context.push_back({strToUtf8(source),strToUtf8(target)});
            context+=source+L"\n";
        }
        for(auto& [source,target]:glossary->translationTerms(context+input))
            result.terms.push_back({strToUtf8(source),strToUtf8(target)});
        return result;
    }
    int64_t delay(Clock::time_point now)const{
        auto deadline=automatic.nextDue(options.mode==DisplayMode::AutoRoute?400ms:0ms);
        if(!deadline)return -1;
        return std::max<int64_t>(0,std::chrono::ceil<std::chrono::milliseconds>(*deadline-now).count());
    }
    void commit(Job& j){
        require(j.staged,"Unprepared mobile commit");
        if(!j.ui){
            tracker.display.publish(j.rows,j.layout.subtitles,jobFrame.cinema(area),j.captured);
            history=std::move(j.nextHistory);
        }
        for(auto& [key,value]:j.writes)cache.set(key,value);
        job.reset();
    }
    template<class Reply=IndexedReply>
    MobileBatch publish(std::span<const Reply> replies,UiStatus status,Clock::time_point now){
        auto& j=*job;
        require(j.awaitingReply && !j.staged,"Unexpected completion");
        const size_t count=j.ui?j.labels.size():j.story.pending.size();
        const bool partial=status==UiStatus::Partial;
        require(partial?(j.ui && replies.size()<count):replies.size()==count,"Translation count mismatch");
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
        if(j.ui){
            for(size_t i=0;i<count;++i){
                if(answers[i].empty())continue;
                auto& task=j.labels[i];
                for(auto dest:task.destinations)j.rows[dest].ko=answers[i];
                j.writes.emplace_back(TranslationKeys{}.ui+task.text,std::move(answers[i]));
            }
        }else{
            for(size_t i=0;i<count;++i)j.story.items[j.story.pending[i]].result=std::move(answers[i]);
            j.nextHistory=j.story.resolved(j.rows,history,options.contextTurns);
            j.story.commit(j.rows,cache,&j.writes);
        }
        MobileBatch out{j.id,{},{},true};
        const auto env=makeEraseEnv(jobFrame,area);
        for(auto& row:j.rows){
            if(row.ko.empty() && !partial)continue; // Untranslated rows still block erase padding.
            Rect placement,erase;
            if(j.ui){
                placement=intersect(env.caption(jobFrame,row,row.box),area);
                if(!row.noErase)erase=intersect(env.dirtyBounds(jobFrame,row,EraseStyle{j.layout.subtitles}),area);
            }else if(j.layout.subtitles){
                // Movie subtitles replace the source inside the measured band.
                placement=intersect(row.box,j.layout.regions[1].pixels(area));
                erase=placement;
            }else{
                // Ordinary story captions leave the native dialogue intact.
                placement=(row.kind==BlockKind::Speaker?hud::mobileName:hud::mobileDialogue).pixels(area);
            }
            if(placement.w)out.captions.push_back({row.kind,{strToUtf8(row.ja),strToUtf8(row.ko)},
                                                   placement,erase,row.lines,row.ruby});
        }
        // A Result heading may be the only detection before the labels
        // fade in. AutoScan allows one verification per settled screen.
        if(partial)automatic.changed(now);
        else if(j.ui && options.mode==DisplayMode::AutoRoute && out.captions.empty())
            automatic.empty(j.captured);
        out.nextDueMs=delay(now);
        j.staged=true;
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
    state->history.clear();
    state->resetCapture();
}
FrameDecision MobileEngine::ingestFrame(FrameView source,Clock::time_point now,bool ocrAvailable){
    auto& s=*state;
    std::lock_guard lock(s.mutex);
    validateSize(source.width,source.height);
    auto v=viewport(source.width,source.height,s.options.insets,s.options.aspect);
    require(supportedView(v.w,v.h),"Game viewport below 320x180");
    const auto mask=s.options.hybridSubtitleMask;
    require(mask.x<=source.width-mask.w && mask.y<=source.height-mask.h,"Hybrid mask outside capture");
    s.analysis.invalidate();
    auto& pixels=s.scratch;
    source.copyInto(pixels);
    pixels.content=v;
    pixels.hybridSubtitleMask=mask;
    auto frame=s.analysis.borrow(pixels);
    if(s.area!=v || s.image!=frame.rect()){
        s.resetCapture();
        s.area=v;
        s.image=frame.rect();
    }
    auto detected=s.router.classify(frame,v);
    const bool automatic=s.options.mode==DisplayMode::AutoRoute;
    const bool provisional=s.router.provisional();
    const bool activeDialogue=s.job && !s.job->ui;
    const auto route=s.routing.select(detected,provisional,s.options.mode==DisplayMode::InPlace,
                                      routeFor(s.scene),s.tracker.display,&frame,now,activeDialogue);
    if(s.routing.movieGap){
        if(s.initialized)s.resetCapture(s.routing);
        return {0,v,SceneKind::Story,std::exchange(s.pendingClear,false),false};
    }
    // Story-only can start in either Story or Unknown. Keep that identity
    // across both translation and publication while the HUD is uncertain.
    if(provisional && !automatic)
        detected=(activeDialogue || s.tracker.display.inStory())?s.scene:SceneKind::Unknown;
    else if(route==ScanRoute::Dialogue)detected=SceneKind::Story;
    const bool ui=s.options.mode==DisplayMode::InPlace ||
                  (automatic && route!=ScanRoute::Dialogue && route!=ScanRoute::Pause);
    FrameDecision decision{0,v,detected,false,ui};
    if(detected==SceneKind::Transition || (!ui && !storyAllowed(detected))){
        s.resetCapture();
        decision.clear=std::exchange(s.pendingClear,false);
        return decision;
    }
    decision.clear=std::exchange(s.pendingClear,false);
    const bool force=!s.initialized || s.scene!=detected;
    const bool wasDialogue=routeFor(s.scene)==ScanRoute::Dialogue;
    if(automatic && s.initialized && wasDialogue!=(route==ScanRoute::Dialogue)){
        // Keep history, cache, sequence and classifier confidence across route changes.
        s.job.reset();
        s.snapshot.reset();
        s.tracker={};
        s.automatic={};
    }
    s.initialized=true;
    s.scene=detected;
    ScanPolicy layout;
    NarrationScan pass=NarrationScan::Skip;
    if(ui){
        auto hash=frame.hash(v,false);
        const auto phase=s.job?UiPhase::autoRequest:UiPhase::displayed;
        const UiMotion movement{s.screen,hash};
        if(force || movement.interior() || movement.moved(automatic && !s.snapshot) ||
           (s.snapshot && s.snapshot->stale(frame,hash,phase,false,now))){
            s.invalidateUi(hash,now);
            decision.clear=true;
        }else if(s.job && !s.job->awaitingReply){
            std::swap(s.latest,pixels);
            s.job->hasLatest=true;
            s.job->latestAt=now;
            return decision;
        }
        // AutoScan's desktop starvation cap must not schedule full-frame
        // mobile OCR in the middle of continuous walking or scrolling.
        if(!ocrAvailable || s.job || !s.automatic.due(now,automatic?400ms:0ms)){
            decision.nextDueMs=s.delay(now);
            return decision;
        }
        s.automatic.pending=false;
        s.automatic.lastStarted=now;
    }else{
        layout=storyLayout(layout,frame,v);
        // Report the active strip even between tickets for capture diagnostics.
        if(layout.subtitles){
            decision.ocrRegion=layout.regions[1].pixels(v);
            decision.subtitlePill=decision.ocrRegion==mobileSubtitlePill(frame,v);
        }
        // A lower-only ticket survives unrelated center changes.
        const bool watchCenter=s.job?s.job->centered:s.tracker.lowerEmpty;
        const auto observation=s.tracker.observeFrame(frame,v,layout,now,force,watchCenter,
                                                      automatic && provisional,s.routing.subtitleBar);
        if(observation.invalidated){
            s.job.reset();
            decision.clear=true;
        }
        // The desktop cap can expire between phone polls mid-typewriter.
        if(observation.emptyBar || (layout.subtitles && s.routing.subtitleBar &&
                                    now-s.tracker.stable<subtitleSettle))return decision;
        auto due=s.tracker.storyPass(frame,v,layout,frame.cinema(v),now);
        if(!ocrAvailable || !due || s.job)return decision;
        pass=*due;
    }
    auto j=std::make_unique<State::Job>();
    decision.ticket=j->id=++s.sequence;
    j->centerGeneration=s.tracker.centerGeneration;
    std::swap(s.jobFrame,pixels);
    if(!ui && !layout.subtitles){
        decision.dialogue=layout.regions[1].pixels(v);
        j->ink=dialogueInk(s.jobFrame,decision.dialogue);
        decision.firstLine=j->ink.upper;
        decision.secondLine=j->ink.lower;
    }
    j->layout=std::move(layout);
    j->captured=now;
    j->ui=ui;
    j->pass=pass;
    s.job=std::move(j);
    return decision;
}
MobileBatch MobileEngine::ingestOcr(uint64_t ticket,std::span<const MobileBox> boxes,Clock::time_point now){
    auto& s=*state;
    std::lock_guard lock(s.mutex);
    GlossaryScope scope(s.glossary);
    auto& j=s.pending(ticket);
    require(!j.awaitingReply,"OCR already submitted");
    j.rows=postprocess(s.jobFrame,j.layout,s.scene,j.ui,j.pass,j.ink,boxes);
    MobileBatch out{ticket,{},{},false};
    if(j.ui){
        auto hash=s.jobFrame.hash(s.area,false);
        UiSnapshot snapshot;
        snapshot.begin(s.jobFrame,hash,j.rows);
        if(j.hasLatest){
            auto current=s.latest.hash(s.area,false);
            if(snapshot.stale(s.latest,current,UiPhase::autoRequest,false,j.latestAt)){
                s.invalidateUi(current,j.latestAt);
                throw StaleCapture("Stale UI detection");
            }
            j.hasLatest=false;
        }
        s.snapshot=std::move(snapshot);
        for(const auto& row:j.rows)out.identity.push_back(strToUtf8(row.ja));
        Blocks visible;
        for(auto& row:j.rows)if(row.ko.empty())row.ko=glossaryLabel(row.ja);
        j.labels=planLabels(j.rows,s.cache,{},visible);
        for(auto& task:j.labels)out.requests.push_back(s.request(task.text,false));
    }else{
        j.centered=StoryDisplay::isCentered(j.rows);
        // A joint pass may still supply a valid lower dialogue after the
        // center changes. Never acknowledge the newer center with this pass.
        if(j.centerGeneration!=s.tracker.centerGeneration){
            if(j.centered || j.rows.empty()){
                s.tracker.storyPending=false;
                s.tracker.lowerEmpty=true;
                s.job.reset();
                throw StaleCapture("Stale centered narration");
            }
            j.pass=NarrationScan::Skip;
        }
        if(!s.tracker.confirmRead(j.rows,j.centered,j.pass,s.jobFrame,s.area,j.layout,
                                  s.jobFrame.cinema(s.area),j.captured)){
            s.job.reset();
            return out;
        }
        j.story.prepare(j.rows,s.cache,{},[]{return false;});
        for(auto i:j.story.pending)out.requests.push_back(s.request(j.story.items[i].input,j.rows[i].kind==BlockKind::Dialogue));
    }
    j.awaitingReply=true;
    if(out.requests.empty())return s.publish({},UiStatus::Complete,now);
    out.nextDueMs=s.delay(now);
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
    require(state->pending(ticket).ui,"Expected UI ticket");
    GlossaryScope scope(state->glossary);
    return state->publish(replies,status,now);
}
void MobileEngine::commit(uint64_t ticket){
    std::lock_guard lock(state->mutex);
    state->commit(state->pending(ticket));
}
void MobileEngine::cancel(uint64_t ticket){
    std::lock_guard lock(state->mutex);
    state->pending(ticket);
    state->resetCapture();
}
Endpoint MobileEngine::validateEndpoint(TranslateProvider provider,std::string_view url,std::string_view region){
    (void)providerKey(provider);
    validateAzureRegion(utf8ToStr(region));
    return parseEndpoint(provider,utf8ToStr(url));
}

namespace {
std::string quote(std::string_view text){
    constexpr char hex[]="0123456789abcdef";
    std::string s="\"";
    for(char c:text){
        auto byte=uint8_t(c);
        if(byte<32){s+="\\u00";s+=hex[byte>>4];s+=hex[byte&15];}
        else{
            if(c=='"' || c=='\\')s+='\\';
            s+=c;
        }
    }
    return s+'"';
}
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
               ",\"lines\":"+arrayJson(c.lines,rectJson)+",\"ruby\":"+arrayJson(c.ruby,rectJson)+"}";
    };
    return "{\"ticket\":"+std::to_string(ticket)+",\"replace\":"+(replace?"true":"false")+
           ",\"nextDueMs\":"+std::to_string(nextDueMs)+",\"identity\":"+arrayJson(identity,quote)+
           ",\"requests\":"+arrayJson(requests,request)+",\"captions\":"+arrayJson(captions,caption)+"}";
}
}
