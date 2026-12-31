#include "portable/mobile_engine.h"
#include "portable/protocol_json.h"
#include "erase.h"
#include "frame_observations.h"
#include "scan_scheduler.h"
#include "ui_anchor_observer.h"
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

// The roster's advance button appears after the EXP animation starts.
// Verify both gold flanks, the gap above and the actual white lettering.
std::optional<Block> rosterAdvance(const Frame& f,Rect safe,std::span<const Block> rows){
    int x=0,nameCount=0;
    for(const auto& b:rows)if(b.eraseBottom && b.leading){
        if(!x)x=b.box.x;
        ++nameCount;
    }
    if(nameCount<2)return {};
    auto v=resultView(f,safe);
    auto scale=[&](int value){return scaledInt(value,v.h,2160);};
    int cx=x+scale(520),cy=v.y+scale(1978);
    if(cx-scale(300)<safe.x || cx+scale(300)>=safe.right())return {};
    for(int sign:{-1,1}){
        int gold=0;
        for(int i=140;i<=300;i+=10){
            int px=cx+sign*scale(i);
            auto color=f.pixels()[size_t(cy)*f.w+px];
            int red=color>>16&255,blue=color&255;
            gold+=red>125 && red-blue>=30 &&
                  luminance(f.pixels()[size_t(cy-scale(120))*f.w+px])<95;
        }
        if(gold<13)return {};
    }
    Rect label{cx-scale(86),cy-scale(42),scale(172),scale(84)};
    int white=0;
    for(int y=label.y;y<label.bottom();++y)for(int i=label.x;i<label.right();++i){
        auto color=f.pixels()[size_t(y)*f.w+i];
        white+=luminance(color)>217 && (color&255)>178;
    }
    if(white<label.w*label.h/25 || white>label.w*label.h/2)return {};
    Block b{BlockKind::Ui,label,L"次へ",L"다음",{label},true,false,true};
    b.inkHeight=scale(66);
    return b;
}

// Full publications and incremental snapshots share both the erase
// geometry and the untranslated rows that reserve neighbouring pixels.
void appendUiCaption(std::vector<MobileCaption>& out,const Frame& f,const EraseEnv& env,const Block& row){
    auto placement=intersect(env.caption(f,row,row.box),env.view);
    if(!placement.w)return;
    auto erase=row.noErase?Rect{}:intersect(env.dirtyBounds(f,row,EraseStyle{}),env.view);
    out.push_back({row.kind,{strToUtf8(row.ja),strToUtf8(row.ko)},placement,erase,row.lines,row.ruby,
                   row.inkHeight,row.leading,row.singleLine,row.eraseBottom});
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
    removeRuby(rows,ui?RubyMode::EraseOnly:RubyMode::Story,speaker,&f);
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
            rows=narration(joinNarration(std::move(rows)),view,&f);
        }else rows.clear();
    }
    finishOcr(f,view,layout,ui,false,false,rows);
    if(ui){
        splitResultLabels(f,view,rows);
        if(!inputProfile(f).keyboard){
            if(auto next=rosterAdvance(f,view,rows)){
                std::erase_if(rows,[&](const Block& b){return inside(b.box,next->box);});
                rows.push_back(std::move(*next));
            }
        }
    }
    return rows;
}
}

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
    History history;
    SceneRouter router;
    FrameAnalysis analysis,sourceFacts,latestFacts;
    LayoutProfile profile=LayoutProfile::touchOnly();
    UiAnchorObserver panels;
    std::optional<Frame::Hash> interiorBefore;
    // Retain exactly three allocations across cancellation, invalidation and
    // completion. Only a live job may read jobFrame or its latest capture.
    OwnedFrame scratch,jobFrame,latest;
    StoryTracker tracker;
    AutoScan automatic;
    std::optional<Clock::time_point> retryAt;
    // Match capture dimensions, independent of position or band. A bad
    // detector shape must not stall observation or other battle crops.
    struct Cooling {int w,h; Clock::time_point until;};
    std::vector<Cooling> cooling;
    // Kotlin trims the subtitle strip to its current ink before scaling.
    // The same strip can therefore require another detector shape next line.
    std::optional<Clock::time_point> subtitleCooldown;
    Clock::time_point blockedUntil(Rect r)const{
        for(auto& c:cooling)if(r.w==c.w && r.h==c.h)return c.until;
        return Clock::time_point::min();
    }
    Frame::Hash screen{};
    std::array<Frame::Hash,2> sideInk{};
    std::unique_ptr<UiObserver> displayed;
    bool pendingClear=false,lateAdvance=false;
    Rect area{},image{},storyView{},uiView{};
    BattleHud combat;
    Rect combatView{};
    bool initialized=false;
    SceneKind scene=SceneKind::Unknown;
    RoutePolicy routing;
    uint64_t sequence{};
    struct Job {
        uint64_t id{},centerGeneration{},capturedThrough{};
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
        std::optional<BattleHud::Crop> battleCrop;
        Rect originalCrop{}; // Worker reports coordinates in the submitted capture.
        std::optional<BattleHud::Plate> stagedPlate;
        std::unique_ptr<UiObserver> candidate;
        StoryPlan story;
        PendingWrites writes;
        History nextHistory;
        bool staged=false,keepDisplay=false,reuseUi=false;
        bool attempted=false;
        std::optional<int64_t> retryDelay;
        std::optional<Clock::time_point> retryAt;
        std::vector<LabelTask> labels;
    };
    std::unique_ptr<Job> job;
    explicit State(std::unique_ptr<SceneModel> model):router(std::move(model)){}
    void leaveRoute(){
        // Route changes invalidate both staged replies and their evidence.
        // History, cache and the monotonic ticket sequence survive.
        job.reset();
        displayed.reset();
        retryAt.reset();
        lateAdvance=false;
        tracker={};
        subtitleCooldown.reset();
        panels={};
        interiorBefore.reset();
        combat={};
        automatic.reset();
    }
    void resetCapture(RoutePolicy nextRoute={}){
        pendingClear|=initialized;
        leaveRoute();
        router.reset();
        routing=nextRoute;
        initialized=false;
    }
    void invalidateUi(const Frame::Hash& hash,Clock::time_point now,bool settledExit=false){
        screen=hash;
        interiorBefore.reset();
        if(!settledExit)automatic.request(now);
        job.reset();
        displayed.reset();
        retryAt.reset();
        lateAdvance=false;
    }
    Job& pending(uint64_t ticket){
        if(!job || job->id!=ticket)throw StaleCapture("Stale mobile capture");
        return *job;
    }
    MobileRequest request(const Str& input,bool dialogue)const{
        return protocol::snapshot(input,history,!dialogue,glossary.get());
    }
    int64_t delay(Clock::time_point now)const{
        auto deadline=automatic.nextDue(options.mode==DisplayMode::AutoRoute?400ms:0ms);
        if(!deadline)deadline=retryAt;
        if(!deadline)return -1;
        return std::max<int64_t>(0,std::chrono::ceil<std::chrono::milliseconds>(*deadline-now).count());
    }
    Str battleLabel(const Str& ja){
        auto ko=cache.get(TranslationKeys{}.ui+ja);
        return ko.empty()?glossaryLabel(ja):ko;
    }
    void cancelBattle(){
        combat.retry(*job->battleCrop);
        job.reset();
    }
    void commit(Job& j){
        require(j.staged,"Unprepared mobile commit");
        if(j.battleCrop){
            auto& crop=*j.battleCrop;
            if(!combat.valid(crop))throw StaleCapture("Stale battle crop");
            if(j.stagedPlate){
                auto& p=*j.stagedPlate;
                if(!j.rows.empty())p.label.ko=j.rows.front().ko;
                const bool retry=p.needsTranslation() && !p.misses;
                combat.commitPlate(crop,std::move(p));
                if(retry)combat.retry(crop,j.attempted,j.retryAt);
            }else{
                GlossaryScope scope(glossary);
                // Tracking can run before or after stageOcr. Apply the net
                // displacement once, only after the last frame was validated.
                auto moveBox=[&](Rect& r){
                    r.x+=crop.region.x-j.originalCrop.x;
                    r.y+=crop.region.y-j.originalCrop.y;
                };
                for(auto& row:j.rows){
                    moveBox(row.box);
                    for(auto& line:row.lines)moveBox(line);
                    for(auto& ruby:row.ruby)moveBox(ruby);
                }
                combat.acceptOcr(jobFrame,crop,std::move(j.rows),[&](const Str& ja){return battleLabel(ja);},j.originalCrop);
            }
        }else if(j.ui){
            retryAt=j.retryAt;
            if(j.keepDisplay && displayed && !retryAt){
                job.reset();
                return;
            }
            j.candidate->published(j.rows);
            // Track failed boxes until the retry so a changed label can
            // invalidate its retained source before the next paid request.
            if(!retryAt)j.candidate->retainTranslated(j.rows);
            if(displayed)j.candidate->inheritArrival(*displayed,j.capturedThrough,j.rows);
            displayed=std::move(j.candidate);
            lateAdvance=false;
            screen=jobFrame.hash(area,false);
            interiorBefore.reset();
        }
        else{
            tracker.display.publish(j.rows,j.layout.subtitles,jobFrame.cinema(area,profile.keyboard),j.captured);
            tracker.display.rememberInk(jobFrame,area);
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
        if(j.battleCrop){
            // A battle completion updates only the band it owns. The next
            // observation publishes the full, revalidated HUD atomically.
            if(partial && j.retryDelay){
                j.retryAt=*j.retryDelay?now+std::chrono::milliseconds(*j.retryDelay):Clock::time_point::max();
                out.nextDueMs=*j.retryDelay?*j.retryDelay:-1;
            }else if(partial)j.attempted=true; // Older clients only send the status.
            out.replace=false;
            j.staged=true;
            if(!options.deferCommit)commit(j);
            return out;
        }
        auto original=sourceFacts.borrow(jobFrame,profile,uiView);
        const auto env=makeEraseEnv(original,area);
        for(auto& row:j.rows){
            if(j.ui){
                appendUiCaption(out.captions,original,env,row);
                continue;
            }
            if(row.ko.empty())continue;
            Rect placement,erase;
            if(j.layout.subtitles){
                // Movie subtitles replace the source inside the measured band.
                placement=intersect(row.box,j.layout.regions[1].pixels(area));
                erase=placement;
            }else{
                // Ordinary story captions leave the native dialogue intact.
                placement=(row.kind==BlockKind::Speaker?hud::mobileName:hud::mobileDialogue).pixels(area);
            }
            if(placement.w)out.captions.push_back({row.kind,{strToUtf8(row.ja),strToUtf8(row.ko)},
                                                   placement,erase,row.lines,row.ruby,row.inkHeight,
                                                   row.leading,row.singleLine,row.eraseBottom});
        }
        // A Result heading may be the only detection before the labels
        // fade in. AutoScan allows one verification per settled screen.
        if(partial){
            if(j.retryDelay){
                if(*j.retryDelay>0 && options.mode==DisplayMode::AutoRoute)
                    j.retryAt=now+std::chrono::milliseconds(*j.retryDelay);
            }else if(!replies.empty())automatic.request(now); // Legacy clients and reply budget.
            if(std::ranges::none_of(j.rows,[](const Block& b){return !b.ko.empty();})){
                out.replace=false;
                j.keepDisplay=true;
            }
        }
        else if(j.ui && options.mode==DisplayMode::AutoRoute && out.captions.empty())
            automatic.scheduleEmptyFollowUp(j.captured);
        out.nextDueMs=j.retryAt?*j.retryDelay:delay(now);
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
    if(uiView!=v && s.options.mode!=DisplayMode::InPlace){
        // Full-screen controls can cover a letterboxed battle. Check the
        // outer UI before accepting combat anchors from either viewport.
        auto front=foreground(frame,uiView,false);
        if(front.bounds.w || front.close || touchMenu(frame,uiView) || pairedModal(frame,uiView)){
            detected=SceneKind::MenuPopup;provisional=false;
        }else if(automatic && BattleViews(uiView,frame.w).wide && battlePresence(frame,uiView)){
            battleView=uiView;
            detected=battleSurface(frame,uiView)==BattleSurface::Ordinary?
                SceneKind::BattleCommand:SceneKind::BattleAction;
            provisional=false;
        }else if(uiView.h>storyView.h && detected!=SceneKind::BattleCommand && detected!=SceneKind::BattleAction){
            auto full=SceneRouter::anchors(frame,uiView);
            if(full==SceneKind::BattleCommand || full==SceneKind::BattleAction){
                detected=full;
                provisional=false;
                battleView=uiView;
            }
        }
    }
    const bool activeDialogue=s.job && !s.job->ui;
    const auto route=s.routing.select(detected,provisional,s.options.mode==DisplayMode::InPlace,
                                      routeFor(s.scene),s.tracker.display,&frame,now,activeDialogue);
    if(s.routing.movieGap){
        if(s.initialized)s.resetCapture(s.routing);
        FrameDecision gap{0,v,SceneKind::Story,std::exchange(s.pendingClear,false),false};
        gap.clearReason="movieGap";
        return gap;
    }
    // Story-only can start in either Story or Unknown. Keep that identity
    // across both translation and publication while the HUD is uncertain.
    if(provisional && !automatic)
        detected=(activeDialogue || s.tracker.display.inStory())?s.scene:SceneKind::Unknown;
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
    if(automatic && s.initialized && (wasDialogue!=(route==ScanRoute::Dialogue) || s.combat.active!=battle ||
       (battle && s.combatView!=v))){
        decision.clear=true;
        s.leaveRoute();
    }
    s.initialized=true;
    s.scene=detected;
    if(battle){
        auto& hud=s.combat;
        s.combatView=v;
        hud.active=true;
        hud.observeFrame(frame,v,now);
        if(s.job && !hud.followCrop(*s.job->battleCrop)){
            decision.cancelledTicket=s.job->id;
            s.cancelBattle();
        }
        auto rows=hud.buildBlocks();
        decision.hudChanged=hud.different(rows);
        if(decision.hudChanged){
            hud.shown=rows;
            decision.hudBlocks=std::move(rows);
        }
        if(!ocrAvailable || s.job)return decision;
        auto crops=hud.planCrops(1,true,[&](Rect r){return now>=s.blockedUntil(r);});
        if(crops.empty())return decision;
        auto& job=*(s.job=std::make_unique<State::Job>());
        job.ui=true;
        job.captured=now;
        decision.ticket=job.id=++s.sequence;
        decision.battleCrop=job.battleCrop=crops.front();
        job.originalCrop=crops.front().region;
        std::swap(s.jobFrame,pixels);
        return decision;
    }
    ScanPolicy layout;
    NarrationScan pass=NarrationScan::Skip;
    if(ui){
        auto hash=frame.hash(v,false);
        auto* visible=s.displayed.get();
        auto* candidate=s.job?s.job->candidate.get():nullptr;
        auto changes=visible?visible->observe(frame,hash,UiPhase::displayed,false,now):UiChangeSet{};
        auto pending=candidate?candidate->observe(frame,hash,UiPhase::autoRequest,false,now):UiChangeSet{};
        auto* current=candidate?candidate:visible;
        const bool tracked=current && current->snapshot().tracksLabels();
        const bool home=current && current->snapshot().mobileHome();
        const bool modal=(visible && visible->snapshot().newModal(frame)) ||
                         (candidate && candidate->snapshot().newModal(frame));
        const bool panel=s.panels.observePanel(frame,frame.speechPanel(v,false));
        const UiMotion movement{s.screen,hash};
        bool sideChange=false;
        if(uiView.w>storyView.w){
            for(int i=0;i<2;++i){
                const int margin=i?uiView.right()-storyView.right():storyView.x-uiView.x;
                if(margin<=0)continue;
                auto side=frame.hash({i?v.right()-margin:v.x,v.y,margin,v.h},false);
                auto blank=[](const Frame::Hash& samples){
                    return std::ranges::count_if(samples,[](uint8_t l){return l>12;})<24;
                };
                const bool changed=Frame::changed(s.sideInk[i],side,false) ||
                    Frame::interiorChanged(s.sideInk[i],side) || blank(side)!=blank(s.sideInk[i]);
                sideChange|=changed;
                if(force || changed)s.sideInk[i]=side;
            }
        }
        const bool interior=movement.confirmInterior(s.interiorBefore);
        const bool moving=movement.moved(automatic && !tracked);
        // A label-free ticket has no local evidence against scrolling. Once
        // labels exist, only their own disappearance or a modal cuts the layer.
        enum class Update { Keep, Refresh, Retire, Clear };
        auto update=Update::Keep;
        if(force || modal || changes.replaced || (!visible && pending.replaced) || (!automatic && pending.stale) ||
           (!tracked && (sideChange || moving || interior || changes.stale || pending.stale)))
            update=Update::Clear;
        else if(!changes.changedLabels.empty())update=automatic?Update::Retire:Update::Clear;
        else if(changes.stale || pending.stale || panel || (interior && !home))update=Update::Refresh;
        if(update==Update::Clear){
            if(!force)decision.clearReason=modal?"modal":changes.replaced || pending.replaced?"labels":
                sideChange?"margin":moving?"motion":interior?"interior":"observer";
            // A reward plaque fades one label at a time. When the last
            // labels leave, consume the already settled replacement pass
            // instead of imposing a second quiet window on the Result screen.
            const bool settledExit=automatic && !force && !home && !s.job && visible &&
                s.automatic.due(now,400ms) && std::ranges::any_of(visible->snapshot().detectedRows(),[](const Block& b){
                    return b.ja==L"限界突破" || b.ja==L"プレイヤーLv. UP";
                });
            s.invalidateUi(hash,now,settledExit);
            decision.clear=true;
        }else{
            if(update==Update::Retire){
                if(auto kept=visible->retireChanged(changes)){
                    decision.hudChanged=true;
                    decision.hudBlocks=std::move(*kept);
                }
            }
            if(automatic && visible && !s.profile.keyboard){
                auto rows=visible->snapshot().detectedRows();
                if(std::ranges::find(rows,L"次へ",&Block::ja)==rows.end()){
                    auto next=rosterAdvance(frame,v,rows);
                    if(s.lateAdvance!=next.has_value() || (decision.hudChanged && next)){
                        s.lateAdvance=next.has_value();
                        decision.hudChanged=true;
                        decision.hudBlocks.clear();
                        for(const auto& b:rows)if(!b.ko.empty())decision.hudBlocks.push_back(b);
                        if(next)decision.hudBlocks.push_back(std::move(*next));
                    }
                }
            }
            if(candidate && pending.stale){
                decision.cancelledTicket=s.job->id;
                s.job.reset();
            }
            if(decision.hudChanged && visible){
                auto rows=visible->snapshot().overlayRows();
                if(s.lateAdvance)if(auto next=rosterAdvance(frame,v,rows))rows.push_back(std::move(*next));
                const auto env=makeEraseEnv(frame,v);
                for(const auto& row:rows)appendUiCaption(decision.uiCaptions,frame,env,row);
            }
            if(update!=Update::Keep)s.retryAt.reset();
            if(update!=Update::Keep && !s.job && (update==Update::Retire || !s.automatic.isPending())){
                s.screen=hash;
                s.automatic.request(now);
            }
        }
        if(s.job && !s.job->awaitingReply){
            std::swap(s.latest,pixels);
            s.job->hasLatest=true;
            s.job->latestAt=now;
            return decision;
        }
        // AutoScan's desktop starvation cap must not schedule full-frame
        // mobile OCR in the middle of continuous walking or scrolling.
        const bool resume=s.retryAt && now>=*s.retryAt && s.displayed && !s.automatic.isPending();
        if(!ocrAvailable || s.job || (!resume && !s.automatic.due(now,automatic?400ms:0ms))){
            decision.nextDueMs=s.delay(now);
            return decision;
        }
        if(auto until=s.blockedUntil(s.image);!resume && until>now){
            decision.nextDueMs=std::chrono::ceil<std::chrono::milliseconds>(until-now).count();
            return decision;
        }
        decision.reuseUi=resume;
        s.retryAt.reset();
        s.automatic.start(now);
    }else{
        layout=storyLayout(layout,frame,v);
        layout.episode=false; // Mobile never publishes episode titles.
        // Report the active strip even between tickets for capture diagnostics.
        if(layout.subtitles){
            decision.ocrRegion=layout.regions[1].pixels(v);
            decision.subtitlePill=decision.ocrRegion==mobileSubtitlePill(frame,v,s.profile.keyboard);
        }
        // A lower-only ticket survives unrelated center changes.
        const bool watchCenter=s.job?s.job->centered:s.tracker.emptyLower();
        const auto observation=s.tracker.observeFrame(frame,v,layout,now,force,watchCenter,
                                                      automatic && provisional,s.routing.subtitleBar);
        if(observation.invalidated || !layout.subtitles) s.subtitleCooldown.reset();
        if(observation.invalidated){
            if(!force)decision.clearReason="dialogue";
            s.job.reset();
            decision.clear=true;
        }
        // The desktop cap can expire between phone polls mid-typewriter.
        if(observation.emptyBar || (layout.subtitles && s.routing.subtitleBar &&
                                    now-s.tracker.stableSince()<subtitleSettle))return decision;
        auto due=s.tracker.storyPass(frame,v,layout,frame.cinema(v,s.profile.keyboard),now);
        if(!ocrAvailable || !due || s.job)return decision;
        if(layout.subtitles ? s.subtitleCooldown && now<*s.subtitleCooldown : now<s.blockedUntil(s.image))
            return decision;
        pass=*due;
    }
    auto j=std::make_unique<State::Job>();
    decision.ticket=j->id=++s.sequence;
    j->centerGeneration=s.tracker.centerVersion();
    std::swap(s.jobFrame,pixels);
    if(!ui && !layout.subtitles){
        decision.dialogue=layout.regions[1].pixels(v);
        j->ink=dialogueInk(s.jobFrame,decision.dialogue);
        decision.firstLine=j->ink.upper;
        decision.secondLine=j->ink.lower;
    }
    j->layout=std::move(layout);
    j->captured=now;
    if(ui && s.displayed)j->capturedThrough=s.displayed->arrivalGeneration();
    j->ui=ui;
    if(decision.reuseUi){
        j->rows=s.displayed->snapshot().overlayRows();
        j->reuseUi=true;
    }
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
    if(j.battleCrop){
        const auto& crop=*j.battleCrop;
        require(boxes.size()<=4096,"Excessive battle detections");
        size_t remaining=MobileLimits::ocrBatch;
        Blocks hits;
        for(auto& box:boxes){
            consumeBytes(box.text.size(),MobileLimits::ocrBox,remaining);
            auto r=boxPixels(box,s.image);
            if(box.confidence<.52f || !inside(r,j.originalCrop))continue;
            auto ja=trim(utf8ToStr(box.text));
            repair(ja,true);
            hits.push_back({BlockKind::Ui,r,std::move(ja),{},{r}});
        }
        removeRuby(hits,RubyMode::EraseOnly,{},&s.jobFrame);
        normalizeGlossary(hits);
        MobileBatch batch{ticket,{},{},false};
        if(s.combat.plate(crop.band)){
            j.stagedPlate=s.combat.readPlate(s.jobFrame,crop,std::move(hits),
                [&](const Str& ja){return s.battleLabel(ja);});
        }else j.rows=std::move(hits);
        if(j.stagedPlate && j.stagedPlate->needsTranslation() && !j.stagedPlate->misses){
            j.rows={j.stagedPlate->label};
            Blocks visible;
            j.labels=planLabels(j.rows,s.cache,{},visible);
            for(auto& task:j.labels)batch.requests.push_back(s.request(task.text,false));
        }
        j.awaitingReply=true;
        if(batch.requests.empty())return s.publish({},UiStatus::Complete,now);
        return batch;
    }
    auto original=s.sourceFacts.borrow(s.jobFrame,s.profile,s.uiView);
    if(j.reuseUi)require(boxes.empty(),"Unexpected OCR on retained UI retry");
    else j.rows=postprocess(original,j.layout,s.scene,j.ui,j.pass,j.ink,boxes);
    MobileBatch out{ticket,{},{},false};
    if(j.ui){
        auto hash=s.jobFrame.hash(s.area,false);
        auto candidate=std::make_unique<UiObserver>();
        if(s.displayed)s.displayed->snapshot().reconcile(original,j.rows);
        candidate->begin(original,hash,j.rows,s.displayed.get());
        if(j.hasLatest){
            auto current=s.latest.hash(s.area,false);
            auto live=s.latestFacts.borrow(s.latest,s.profile,s.uiView);
            if(candidate->observe(live,current,UiPhase::autoRequest).stale || candidate->snapshot().newModal(live)){
                // Only the new geometry failed. The displayed observer
                // still owns the layer and must continue revalidating it.
                s.screen=current;
                s.automatic.request(j.latestAt);
                s.job.reset();
                throw StaleCapture("Stale UI detection");
            }
            j.hasLatest=false;
        }
        j.candidate=std::move(candidate);
        for(const auto& row:j.rows)out.identity.push_back(strToUtf8(row.ja));
        Blocks visible;
        for(auto& row:j.rows)if(row.ko.empty())row.ko=glossaryLabel(row.ja);
        j.labels=planLabels(j.rows,s.cache,{},visible);
        for(auto& task:j.labels)out.requests.push_back(s.request(task.text,false));
    }else{
        j.centered=StoryDisplay::isCentered(j.rows);
        // A joint pass may still supply a valid lower dialogue after the
        // center changes. Never acknowledge the newer center with this pass.
        if(j.centerGeneration!=s.tracker.centerVersion()){
            if(j.centered || j.rows.empty()){
                s.tracker.staleCenter();
                s.job.reset();
                throw StaleCapture("Stale centered narration");
            }
            j.pass=NarrationScan::Skip;
        }
        if(!s.tracker.confirmRead(j.rows,j.centered,j.pass,s.jobFrame,s.area,j.layout,
                                  s.jobFrame.cinema(s.area,s.profile.keyboard),j.captured)){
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
void MobileEngine::deferOcr(uint64_t ticket,int64_t delayMs,Clock::time_point now){
    auto& s=*state;
    std::lock_guard lock(s.mutex);
    auto& j=s.pending(ticket);
    require(!j.awaitingReply && !j.reuseUi && delayMs>0 && delayMs<=30000,"Invalid OCR cooldown");
    const auto until=now+std::chrono::milliseconds(delayMs);
    if(!j.ui && j.layout.subtitles)s.subtitleCooldown=until;
    else{
        const auto r=j.battleCrop?j.originalCrop:s.image;
        if(s.cooling.size()>=32)s.cooling.erase(s.cooling.begin());
        s.cooling.push_back({r.w,r.h,until});
    }
    if(j.ui && !j.battleCrop)s.automatic.request(now);
    s.job.reset();
}
void MobileEngine::setUiRetry(uint64_t ticket,int64_t delayMs,bool attempted){
    std::lock_guard lock(state->mutex);
    auto& j=state->pending(ticket);
    require(j.ui && !j.staged && j.awaitingReply && delayMs>=0 && delayMs<=30000,"Invalid UI retry");
    j.retryDelay=delayMs;
    j.attempted=attempted;
}
void MobileEngine::commit(uint64_t ticket){
    std::lock_guard lock(state->mutex);
    state->commit(state->pending(ticket));
}
void MobileEngine::cancel(uint64_t ticket){
    std::lock_guard lock(state->mutex);
    if(state->pending(ticket).battleCrop){state->cancelBattle();return;}
    state->resetCapture();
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
