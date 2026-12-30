#include "portable/mobile_engine.h"
#include "erase.h"
#include "frame_observations.h"
#include "scan_scheduler.h"
#include "story_tracker.h"
#include "translation_plan.h"
#include "ui_ocr.h"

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

Blocks postprocess(const Frame& f,const Config& layout,SceneKind scene,bool ui,
                   NarrationScan pass,std::span<const MobileBox> boxes){
    require(boxes.size()<=4096,"Excessive OCR detections");
    size_t remaining=MobileLimits::ocrBatch;
    for(const auto& box:boxes)consumeBytes(box.text.size(),MobileLimits::ocrBox,remaining);
    const auto view=f.view();
    const bool battle=scene==SceneKind::BattleAction || scene==SceneKind::BattleCommand;
    Blocks rows;
    for(const auto& b:boxes){
        auto r=intersect(boxPixels(b,f.rect()),view);
        auto text=trim(utf8ToStr(b.text));
        if(!r.w || text.empty())continue;
        if(!ui && layout.subtitles && boxes.size()==1 &&
           (b.confidence<.78f || r.h<view.h/60 || r.h>view.h/12) && japanese(text)){
            const auto band=layout.regions[1].pixels(view);
            if(band==letterboxBand.pixels(view) || band==mobileSubtitlePill(f,view)){
                if(auto ink=movieInk(f,view,band,r)){
                    // Leave the desktop confidence unset. selectStory still
                    // checks Japanese, centering, size and short-reaction ink.
                    rows.push_back(Block{1,*ink,std::move(text),{},{*ink}});
                    continue;
                }
            }
        }
        appendDetection(f,rows,r,std::move(text),b.confidence,ui,battle);
    }
    std::ranges::sort(rows,{},[](const Block& b){return b.box.y*2+b.box.h;});
    removeRuby(rows);
    if(ui){
        for(auto& b:rows)if(!guideRow(b.box,view))normalizeLabel(b,view);
        arrangeUi(f,view,rows);
    }else{
        std::optional<Block> name,body;
        auto speaker=speakerCrop(f,view,layout.regions[0].pixels(view));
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
    StoryTracker tracker;
    AutoScan automatic;
    Frame::Hash screen{};
    std::optional<UiSnapshot> snapshot;
    bool pendingClear=false;
    Rect area{},image{};
    bool initialized=false;
    SceneKind scene=SceneKind::Unknown;
    Clock::time_point movieUntil{};
    uint64_t sequence{};
    struct Job {
        uint64_t id{},centerGeneration{};
        // Before OCR supplies label geometry keep only the latest capture
        // so we can validate the original boxes against it on submission.
        std::optional<Frame> latest;
        Clock::time_point latestAt{};
        Frame frame;
        Clock::time_point captured;
        Config layout;
        NarrationScan pass=NarrationScan::Skip;
        bool ui=false,centered=false,awaitingReply=false;
        Blocks rows;
        StoryPlan story;
        std::vector<LabelTask> labels;
    };
    std::unique_ptr<Job> job;
    explicit State(std::unique_ptr<SceneModel> model):router(std::move(model)){}
    void resetCapture(){
        pendingClear|=initialized;
        job.reset();
        snapshot.reset();
        tracker={};
        automatic={};
        router.reset();
        movieUntil={};
        initialized=false;
    }
    void invalidateUi(const Frame::Hash& hash,Clock::time_point now){
        screen=hash;
        automatic.changed(now);
        job.reset();
        snapshot.reset();
    }
    Job& pending(uint64_t ticket){
        require(job && job->id==ticket,"Stale mobile capture");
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
    MobileBatch publish(std::span<const std::string> translations){
        auto& j=*job;
        require(translations.size()==(j.ui?j.labels.size():j.story.pending.size()),"Translation count mismatch");
        size_t remaining=MobileLimits::replyBatch;
        for(const auto& value:translations)consumeBytes(value.size(),MobileLimits::reply,remaining);
        std::vector<Str> answers;
        for(auto& value:translations){
            answers.push_back(trim(utf8ToStr(value)));
            require(!answers.back().empty(),"Empty translation");
        }
        if(j.ui){
            for(size_t i=0;i<answers.size();++i){
                auto& task=j.labels[i];
                for(auto dest:task.destinations)j.rows[dest].ko=answers[i];
                cache.set(TranslationKeys{}.ui+task.text,answers[i]);
            }
        }else{
            for(size_t i=0;i<answers.size();++i)j.story.items[j.story.pending[i]].result=answers[i];
            auto next=j.story.resolved(j.rows,history,options.contextTurns);
            j.story.commit(j.rows,cache);
            history=std::move(next);
            tracker.display.commit(StoryDisplay::identity(j.rows),j.captured);
            tracker.display.centered=j.centered;
            tracker.display.setLayer(j.rows,j.layout.subtitles,j.frame.cinema(area));
        }
        MobileBatch out{j.id,{},{},true};
        const auto env=makeEraseEnv(j.frame,area);
        for(auto& row:j.rows){
            if(row.ko.empty())continue;
            Rect placement,erase;
            if(j.ui){
                placement=intersect(env.caption(j.frame,row,row.box),area);
                if(!row.noErase)erase=intersect(env.dirtyBounds(j.frame,row,j.layout),area);
            }else if(j.layout.subtitles){
                // Movie subtitles replace the source inside the measured band.
                placement=intersect(row.box,j.layout.regions[1].pixels(area));
                erase=placement;
            }else{
                // Ordinary story captions leave the native dialogue intact.
                placement=(row.kind==0?Roi{.1,.51,.8,.06}:Roi{.06,.57,.88,.14}).pixels(area);
            }
            if(placement.w)out.captions.push_back({row.kind,{strToUtf8(row.ja),strToUtf8(row.ko)},
                                                   placement,erase,row.lines,row.ruby});
        }
        job.reset();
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
FrameDecision MobileEngine::ingestFrame(FrameView source,Clock::time_point now){
    auto& s=*state;
    std::lock_guard lock(s.mutex);
    validateSize(source.width,source.height);
    auto v=viewport(source.width,source.height,s.options.insets,s.options.aspect);
    require(supportedView(v.w,v.h),"Game viewport below 320x180");
    const auto mask=s.options.hybridSubtitleMask;
    require(mask.x<=source.width-mask.w && mask.y<=source.height-mask.h,"Hybrid mask outside capture");
    auto pixels=source.copy();
    pixels.content=v;
    pixels.hybridSubtitleMask=mask;
    auto frame=s.analysis.borrow(pixels);
    if(s.area!=v || s.image!=frame.rect()){
        s.resetCapture();
        s.area=v;
        s.image=frame.rect();
    }
    auto detected=s.router.classify(frame,v);
    const auto pill=mobileSubtitlePill(frame,v);
    const bool mobileMovie=pill.w || letterboxMovie(frame,v);
    if(mobileMovie && detected==SceneKind::Story)s.movieUntil=now+1350ms;
    else if(now<s.movieUntil && s.options.mode!=DisplayMode::InPlace &&
            (s.router.provisional() || detected==SceneKind::Transition || detected==SceneKind::Story) &&
            guideLayout(frame,v)==GuideLayout::None && !frame.hasAdvanceDiamond(v,frame.cinema(v))){
        // A blank beat between sentences has no anchors. Retire the old
        // line immediately, but don't start a full UI scan in the gap.
        if(s.initialized){
            const auto until=s.movieUntil;
            s.resetCapture();
            s.movieUntil=until;
        }
        return {0,v,SceneKind::Story,std::exchange(s.pendingClear,false),false};
    }else s.movieUntil={};
    // Auto keeps SceneRouter's conservative Full route on unclassified screens.
    // Story-only can still look for dialogue without a positive HUD anchor.
    const bool automatic=s.options.mode==DisplayMode::AutoRoute;
    if(s.router.provisional() && !automatic)detected=SceneKind::Unknown;
    const auto route=routeFor(detected);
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
    Config layout;
    NarrationScan pass=NarrationScan::Skip;
    if(ui){
        auto hash=frame.hash(v,false);
        const auto phase=s.job?UiPhase::autoRequest:UiPhase::displayed;
        if(force || Frame::changed(hash,s.screen,false) || Frame::interiorChanged(hash,s.screen) ||
           (automatic && !s.snapshot && Frame::panelChanged(hash,s.screen)) ||
           (s.snapshot && s.snapshot->stale(frame,hash,phase,false,now))){
            s.invalidateUi(hash,now);
            decision.clear=true;
        }else if(s.job && !s.job->awaitingReply){
            s.job->latest=std::move(pixels);
            s.job->latestAt=now;
            return decision;
        }
        // AutoScan's desktop starvation cap must not schedule full-frame
        // mobile OCR in the middle of continuous walking or scrolling.
        if(automatic && now-s.automatic.changedAt<400ms)return decision;
        if(!s.automatic.due(now))return decision;
        s.automatic.pending=false;
        s.automatic.lastStarted=now;
    }else{
        layout=storyLayout(layout,frame,v);
        // Report the active strip even between tickets for capture diagnostics.
        if(layout.subtitles){
            decision.ocrRegion=layout.regions[1].pixels(v);
            decision.subtitlePill=decision.ocrRegion==pill;
        }
        auto signature=storyHashes(frame,v,layout);
        // The published layer can still be the preceding narration. Only
        // the active ticket owns its invalidation. Unclassified OCR checks
        // the center generation when its boxes arrive.
        const bool watchCenter=s.job?s.job->centered:s.tracker.lowerEmpty;
        if(force || different(signature,s.tracker.story,true,watchCenter)){
            s.job.reset();
            decision.clear=true;
        }
        s.tracker.observeStory(signature,now,force);
        if(layout.subtitles && mobileMovie){
            // A movie never scans the narration band. The 100 ms desktop
            // subtitle cap expires between mobile polls, even mid-typewriter.
            // Wait for one settled sample and don't OCR an empty gutter.
            s.tracker.centerPending=false;
            if(now-s.tracker.stable<subtitleSettle)return decision;
            if(s.tracker.storyPending && std::ranges::none_of(signature,[](const Frame::Hash& band){
                return std::ranges::any_of(band,[](uint8_t cell){return cell!=0;});
            })){
                s.tracker.cancelPending();
                s.tracker.display.commit({},now);
                return decision;
            }
        }
        auto due=s.tracker.storyPass(frame,v,layout,frame.cinema(v),now);
        if(!due || s.job)return decision;
        pass=*due;
    }
    auto j=std::make_unique<State::Job>();
    decision.ticket=j->id=++s.sequence;
    j->centerGeneration=s.tracker.centerGeneration;
    j->frame=std::move(pixels);
    j->layout=std::move(layout);
    j->captured=now;
    j->ui=ui;
    j->pass=pass;
    s.job=std::move(j);
    return decision;
}
MobileBatch MobileEngine::ingestOcr(uint64_t ticket,std::span<const MobileBox> boxes){
    auto& s=*state;
    std::lock_guard lock(s.mutex);
    GlossaryScope scope(s.glossary);
    auto& j=s.pending(ticket);
    require(!j.awaitingReply,"OCR already submitted");
    j.rows=postprocess(j.frame,j.layout,s.scene,j.ui,j.pass,boxes);
    MobileBatch out{ticket,{},{},false};
    if(j.ui){
        auto hash=j.frame.hash(s.area,false);
        UiSnapshot snapshot;
        snapshot.begin(j.frame,hash,j.rows);
        if(j.latest){
            auto current=j.latest->hash(s.area,false);
            if(snapshot.stale(*j.latest,current,UiPhase::autoRequest,false,j.latestAt)){
                s.invalidateUi(current,j.latestAt);
                throw std::runtime_error("Stale UI detection");
            }
            j.latest.reset();
        }
        s.snapshot=std::move(snapshot);
        Blocks visible;
        for(auto& row:j.rows)if(row.ko.empty())row.ko=glossaryLabel(row.ja);
        j.labels=planLabels(j.rows,s.cache,{},visible);
        for(auto& task:j.labels)out.requests.push_back(s.request(task.text,false));
    }else{
        j.centered=std::ranges::any_of(j.rows,&Block::narration);
        // A joint pass may still supply a valid lower dialogue after the
        // center changes. Never acknowledge the newer center with this pass.
        if(j.centerGeneration!=s.tracker.centerGeneration){
            if(j.centered || j.rows.empty()){
                s.tracker.storyPending=false;
                s.tracker.lowerEmpty=true;
                s.job.reset();
                throw std::runtime_error("Stale centered narration");
            }
            j.pass=NarrationScan::Skip;
        }
        bool unmarked=!j.centered && !j.layout.subtitles && !j.frame.cinema(s.area) &&
                      !j.frame.hasAdvanceDiamond(s.area,false);
        if(s.tracker.holdIncomplete(j.rows,unmarked,j.captured) ||
           !s.tracker.acceptStoryRead(j.rows,j.centered,j.pass,j.captured)){
            s.job.reset();
            return out;
        }
        j.story.prepare(j.rows,s.cache,{},[]{return false;});
        for(auto i:j.story.pending)out.requests.push_back(s.request(j.story.items[i].input,j.rows[i].kind==1));
    }
    j.awaitingReply=true;
    if(out.requests.empty())return s.publish({});
    return out;
}
MobileBatch MobileEngine::complete(uint64_t ticket,std::span<const std::string> translations){
    std::lock_guard lock(state->mutex);
    require(state->pending(ticket).awaitingReply,"OCR missing");
    GlossaryScope scope(state->glossary);
    return state->publish(translations);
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
    auto request=[](const MobileRequest& r){
        return "{\"input\":"+quote(r.input)+",\"dialogue\":"+(r.dialogue?"true":"false")+
               ",\"context\":"+arrayJson(r.context,pairJson)+",\"terms\":"+arrayJson(r.terms,pairJson)+"}";
    };
    auto caption=[](const MobileCaption& c){
        return "{\"kind\":"+std::to_string(c.kind)+",\"text\":"+pairJson(c.text)+
               ",\"placement\":"+rectJson(c.placement)+",\"erase\":"+rectJson(c.erase)+
               ",\"lines\":"+arrayJson(c.lines,rectJson)+",\"ruby\":"+arrayJson(c.ruby,rectJson)+"}";
    };
    return "{\"ticket\":"+std::to_string(ticket)+",\"replace\":"+(replace?"true":"false")+
           ",\"requests\":"+arrayJson(requests,request)+",\"captions\":"+arrayJson(captions,caption)+"}";
}
}
