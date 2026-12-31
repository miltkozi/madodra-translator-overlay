#include "mobile_internal.h"
#include "madodra_text_rules.h"

namespace md::mobile_detail {
namespace {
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

Blocks storyRows(const Frame& f,const StoryJob& work,Detections boxes){
    const auto& layout=work.layout;
    const auto ink=work.ink;
    const auto view=f.view();
    Blocks rows;
    std::optional<Block> weak;
    for(auto& b:boxes){
        auto r=intersect(b.box,view);
        auto& text=b.text;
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
        if(layout.subtitles && boxes.size()==1 &&
           (b.confidence<.78f || r.h<view.h/60 || r.h>view.h/12) && japanese(text)){
            const auto band=layout.regions[1].pixels(view);
            if(band==letterboxBand.pixels(view) || band==mobileSubtitlePill(f,view,inputProfile(f).keyboard)){
                if(auto movie=movieInk(f,view,band,r)){
                    // Leave the desktop confidence unset. selectStory still
                    // checks Japanese, centering, size and short-reaction ink.
                    rows.push_back(Block{BlockKind::Dialogue,*movie,std::move(text),{},{*movie}});
                    continue;
                }
            }
        }
        appendDetection(f,rows,r,std::move(text),b.confidence,false,false);
    }
    std::ranges::sort(rows,{},[](const Block& b){return b.box.y*2+b.box.h;});
    auto speaker=layout.subtitles?Rect{}:speakerCrop(f,view,layout.regions[0].pixels(view));
    removeRuby(rows,RubyMode::Story,speaker,&f);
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
    std::optional<Block> name,body;
    if(!selectStory(f,view,layout,speaker,rows,name,body))return {};
    if(body){
        rows.clear();
        if(name)rows.push_back(std::move(*name));
        rows.push_back(std::move(*body));
    }else if(!layout.subtitles && allowNarration(work.pass,f,view)){
        const auto band=narrationBand.pixels(view);
        std::erase_if(rows,[&](const Block& b){return !inside(b.box,band);});
        rows=narration(joinNarration(std::move(rows)),view,&f);
    }else rows.clear();
    finishOcr(f,view,layout,false,false,false,rows);
    return rows;
}
}

std::optional<StoryJob> StoryState::observe(const Observation& o,bool provisional,bool subtitleBar){
    const auto& frame=o.frame;
    auto& decision=o.decision;
    const auto v=frame.view();
    const auto now=o.now;
    const bool keyboard=inputProfile(frame).keyboard;
    auto layout=storyLayout(ScanPolicy{},frame,v);
    layout.episode=false; // Mobile never publishes episode titles.
    // Report the active strip even between tickets for capture diagnostics.
    if(layout.subtitles){
        decision.ocrRegion=layout.regions[1].pixels(v);
        decision.subtitlePill=decision.ocrRegion==mobileSubtitlePill(frame,v,keyboard);
    }
    // A lower-only ticket survives unrelated center changes.
    auto* active=o.job?o.job->get<StoryJob>():nullptr;
    const bool watchCenter=active?active->centered:tracker.emptyLower();
    const auto signature=storyHashes(frame,v,layout);
    const auto observation=tracker.observeSignature(signature,layout,now,o.force,watchCenter,
                                                     o.automatic && provisional,subtitleBar);
    // The mobile story layer has fixed placement. A vanished baseline
    // retires the layer even if the wide dialogue hash barely changed.
    const bool lost=tracker.display.inStory() && tracker.retireLine(frame,now) && !tracker.display.inStory();
    if(observation.invalidated || lost || !layout.subtitles)subtitleCooldown.reset();
    if(observation.invalidated || lost){
        if(!o.force)decision.clearReason="dialogue";
        decision.clear=true;
        active=nullptr;
    }
    if(observation.emptyBar || (layout.subtitles && subtitleBar && now-tracker.stableSince()<subtitleSettle))
        return {};
    auto due=tracker.storyPass(frame,v,layout,frame.cinema(v,keyboard),now);
    if(!o.available || !due || active)return {};
    if(layout.subtitles ? subtitleCooldown && now<*subtitleCooldown : now<o.blockedUntil)return {};
    // Anchor the lower comparison to these exact pixels, even if the
    // last settled observation differed from them by only a few cells.
    tracker.acceptVerified(signature,NarrationScan::Skip);
    StoryJob work;
    work.layout=layout;
    work.pass=*due;
    work.centerGeneration=tracker.centerVersion();
    if(!layout.subtitles){
        decision.dialogue=layout.regions[1].pixels(v);
        work.ink=dialogueInk(frame,decision.dialogue);
        decision.firstLine=work.ink.upper;
        decision.secondLine=work.ink.lower;
    }
    return work;
}

bool StoryState::submitOcr(StoryJob& work,Job& j,const Frame& source,Detections boxes,Translation tx,MobileBatch& out){
    j.rows=storyRows(source,work,std::move(boxes));
    work.centered=StoryDisplay::isCentered(j.rows);
    // A joint pass may still supply a valid lower dialogue after the
    // center changes. Never acknowledge the newer center with this pass.
    if(work.centerGeneration!=tracker.centerVersion()){
        if(work.centered || j.rows.empty()){
            tracker.staleCenter();
            throw StaleCapture("Stale centered narration");
        }
        work.pass=NarrationScan::Skip;
    }
    if(!tracker.confirmRead(j.rows,work.centered,work.pass,source,source.view(),work.layout,
                            source.cinema(source.view(),inputProfile(source).keyboard),j.captured))return false;
    work.plan.prepare(j.rows,tx.cache,{},[]{return false;});
    for(auto i:work.plan.pending)
        out.requests.push_back(tx.request(work.plan.items[i].input,j.rows[i].kind==BlockKind::Dialogue));
    return true;
}

void StoryState::stage(StoryJob& work,Job& j,std::vector<Str>& answers,Translation tx,MobileBatch& out,Rect area){
    auto& plan=work.plan;
    for(size_t i=0;i<answers.size();++i)plan.items[plan.pending[i]].result=std::move(answers[i]);
    work.nextHistory=plan.resolved(j.rows,tx.history,tx.options.contextTurns);
    plan.commit(j.rows,tx.cache,&j.writes);
    for(const auto& row:j.rows){
        if(row.ko.empty())continue;
        Rect placement,erase;
        if(work.layout.subtitles){
            // Movie subtitles replace the source inside the measured band.
            placement=intersect(row.box,work.layout.regions[1].pixels(area));
            erase=placement;
        }else{
            // Ordinary story captions leave the native dialogue intact.
            placement=(row.kind==BlockKind::Speaker?hud::mobileName:hud::mobileDialogue).pixels(area);
        }
        if(placement.w)out.captions.push_back({row.kind,{strToUtf8(row.ja),strToUtf8(row.ko)},
                                               placement,erase,row.lines,row.ruby,row.inkHeight,
                                               row.leading,row.singleLine,row.eraseBottom});
    }
}

void StoryState::commit(StoryJob& work,Job& j,const Frame& source,const Frame* live,History& history){
    auto next=tracker.display;
    next.publish(j.rows,work.layout.subtitles,source.cinema(source.view(),inputProfile(source).keyboard),j.captured);
    next.rememberInk(source,source.view());
    // The observation grid can miss strokes between its columns. Validate
    // the exact OCR baselines even if the last poll arrived before OCR.
    if(live && next.replaced(*live)){
        tracker.retryTranslation(work.centered,*work.latestAt);
        throw StaleCapture("Stale dialogue ink");
    }
    static_assert(std::is_nothrow_move_assignable_v<StoryDisplay>);
    tracker.display=std::move(next);
    history.swap(work.nextHistory);
}
}
