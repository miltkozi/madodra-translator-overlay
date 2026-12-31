#include "mobile_internal.h"
#include "erase.h"

namespace md::mobile_detail {
namespace {
std::array<int,4> position(Rect r){return {r.x,r.y,r.w,r.h};}

// The map key indexes the current observer's box for retirement. Match
// against the original failed detection so repeated jitter cannot drift.
std::vector<uint8_t> reconcileParked(const ParkedRows& parked,const Frame& source,const Frame* live,
                                     Blocks& rows,ParkedRows& next){
    if(parked.empty())return {};
    const auto detected=rows.size();
    std::vector<uint8_t> held(detected);
    for(const auto& entry:parked){
        const auto& stamp=entry.second;
        const auto original=stamp.row.box;
        bool occupied=false;
        size_t match=detected;
        int best=INT_MAX;
        for(size_t i=0;i<detected;++i){
            const auto& row=rows[i];
            const auto box=row.box;
            if(!inside(box,original) && !inside(original,box))continue;
            // A different or regrouped label owns this space even when
            // the OCR omitted the exact original wording.
            occupied=true;
            if(held[i] || !row.ko.empty() || row.ja!=stamp.row.ja)continue;
            const int delta=std::max({abs(box.x-original.x),abs(box.y-original.y),
                                      abs(box.right()-original.right()),abs(box.bottom()-original.bottom())});
            if(delta<=std::max(2,std::min(box.h,original.h)/4) && delta<best){
                best=delta;
                match=i;
            }
        }
        const bool missed=match==detected;
        if((missed && occupied) || !stamp.unchanged(source,missed) || (live && !stamp.unchanged(*live,missed)))
            continue;
        if(missed){
            // Restore lines and ruby before begin() seeds its visual probes.
            // The restored row remains an obstacle, never a paid request.
            match=rows.size();
            rows.push_back(stamp.row);
            held.push_back(1);
        }else held[match]=1;
        next.emplace(position(rows[match].box),stamp);
    }
    return held;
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

Blocks uiRows(const Frame& f,SceneKind scene,Detections boxes){
    const auto view=f.view();
    const bool battle=scene==SceneKind::BattleAction || scene==SceneKind::BattleCommand;
    Blocks rows;
    for(auto& box:boxes){
        auto r=intersect(box.box,view);
        if(r.w && !box.text.empty())appendDetection(f,rows,r,std::move(box.text),box.confidence,true,battle);
    }
    std::ranges::sort(rows,{},[](const Block& b){return b.box.y*2+b.box.h;});
    removeRuby(rows,RubyMode::EraseOnly,{},&f);
    for(auto& b:rows)if(!guideRow(b.box,view))normalizeLabel(b,view);
    recoverTower(f,view,rows,{});
    arrangeUi(f,view,rows);
    finishOcr(f,view,ScanPolicy{},true,false,false,rows);
    splitResultLabels(f,view,rows);
    if(!inputProfile(f).keyboard){
        if(auto next=rosterAdvance(f,view,rows)){
            std::erase_if(rows,[&](const Block& b){return inside(b.box,next->box);});
            rows.push_back(std::move(*next));
        }
    }
    return rows;
}

int64_t delay(const AutoScan& scan,bool autoRoute,std::optional<Time> retryAt,Time now){
    auto deadline=scan.nextDue(autoRoute?400ms:0ms);
    if(!deadline)deadline=retryAt;
    if(!deadline)return -1;
    return std::max<int64_t>(0,std::chrono::ceil<std::chrono::milliseconds>(*deadline-now).count());
}
}

int64_t UiState::delayMs(bool autoRoute,Time now)const{
    return delay(automatic,autoRoute,retryAt,now);
}

bool UiState::observe(const Observation& o,Rect storyView){
    auto& decision=o.decision;
    const auto& frame=o.frame;
    const auto now=o.now;
    const auto v=frame.view();
    const auto force=o.force,autoRoute=o.automatic;
    auto* active=o.job;
    auto hash=frame.hash(v,false);
    // Only published owns the layer. A failed replacement keeps its own
    // visual evidence, even when the provider has parked it indefinitely.
    auto* visible=published.get();
    auto* watched=observed();
    auto* candidate=active?active->get<UiJob>()->candidate.get():nullptr;
    auto changes=watched?watched->observe(frame,hash,UiPhase::displayed,false,now):UiChangeSet{};
    // The old layer can still lose labels, but its empty neighbors have
    // already been read by the failed replacement. Only the latter can
    // report new growth, popup arrivals or movement of the retry source.
    const auto losses=visible && retry?visible->observe(frame,hash,UiPhase::displayed,false,now):UiChangeSet{};
    const auto& displayChanges=visible && retry?losses:changes;
    // The same unrendered card can stay confirmed on every observation.
    // A provider delay or a parked failure applies only to that generation.
    if(changes.popupAppeared && !changes.growth && changes.arrivalGeneration<=blockedThrough)
        changes.stale=false;
    auto pending=candidate?candidate->observe(frame,hash,UiPhase::autoRequest,false,now):UiChangeSet{};
    auto* current=candidate?candidate:watched;
    const bool tracked=current && current->snapshot().tracksLabels();
    const bool home=current && current->snapshot().mobileHome();
    const bool modal=(watched && watched->snapshot().newModal(frame)) ||
                     (visible && retry && visible->snapshot().newModal(frame)) ||
                     (candidate && candidate->snapshot().newModal(frame));
    const bool panel=panels.observePanel(frame,frame.speechPanel(v,false));
    const UiMotion movement{screen,hash};
    bool sideChange=false;
    if(v.w>storyView.w){
        for(int i=0;i<2;++i){
            const int margin=i?v.right()-storyView.right():storyView.x-v.x;
            if(margin<=0)continue;
            auto side=frame.hash({i?v.right()-margin:v.x,v.y,margin,v.h},false);
            auto blank=[](const Frame::Hash& samples){
                return std::ranges::count_if(samples,[](uint8_t l){return l>12;})<24;
            };
            const bool changed=Frame::changed(sideInk[i],side,false) ||
                Frame::interiorChanged(sideInk[i],side) || blank(side)!=blank(sideInk[i]);
            sideChange|=changed;
            if(force || changed)sideInk[i]=side;
        }
    }
    const bool interior=movement.confirmInterior(interiorBefore);
    const bool moving=movement.moved(autoRoute && !tracked);
    // A label-free ticket has no local evidence against scrolling. Once
    // labels exist, only their own disappearance or a modal cuts the layer.
    enum class Update { Keep, Refresh, Retire, Clear };
    auto update=Update::Keep;
    if(force || modal || displayChanges.replaced || (!visible && pending.replaced) || (!autoRoute && pending.stale) ||
       (!tracked && (sideChange || moving || interior || changes.stale || pending.stale)))
        update=Update::Clear;
    else if(!displayChanges.changedLabels.empty())update=autoRoute && visible?Update::Retire:Update::Clear;
    else if(changes.stale || pending.stale || panel || (interior && !home))update=Update::Refresh;
    auto unpark=[&](const UiObserver* owner,const UiChangeSet& delta){
        if(!owner || parked.empty())return;
        auto rows=owner->snapshot().detectedRows();
        for(auto i:delta.changedLabels)if(i<rows.size()){
            const auto box=rows[i].box;
            auto it=parked.find(position(box));
            if(it==parked.end())continue;
            // Until OCR arrives we cannot tell whether this ticket covers
            // the newly changed label. A full clear already schedules OCR.
            if(active && active->phase==JobPhase::AwaitingOcr && update!=Update::Clear)
                active->get<UiJob>()->unparked.push_back({box,now});
            parked.erase(it);
        }
    };
    unpark(watched,changes);
    unpark(visible,losses);
    if(update==Update::Clear){
        if(!force)decision.clearReason=modal?"modal":displayChanges.replaced || pending.replaced?"labels":
            sideChange?"margin":moving?"motion":interior?"interior":"observer";
        // A reward plaque fades one label at a time. When the last
        // labels leave, consume the already settled replacement pass
        // instead of imposing a second quiet window on the Result screen.
        const bool settledExit=autoRoute && !force && !home && !active && visible &&
            automatic.due(now,400ms) && std::ranges::any_of(visible->snapshot().detectedRows(),[](const Block& b){
                return b.ja==L"限界突破" || b.ja==L"プレイヤーLv. UP";
            });
        screen=hash;
        interiorBefore.reset();
        if(!settledExit)automatic.request(now);
        active=nullptr;
        published.reset();
        retry.reset();
        if(force || modal)parked.clear();
        retryAt.reset();
        blockedThrough=0;
        lateAdvance=false;
        decision.clear=true;
    }else{
        if(update==Update::Retire){
            if(auto kept=visible->retireChanged(displayChanges)){
                decision.hudChanged=true;
                decision.hudBlocks=std::move(*kept);
            }
        }
        if(autoRoute && visible && !inputProfile(frame).keyboard){
            auto rows=visible->snapshot().detectedRows();
            if(std::ranges::find(rows,L"次へ",&Block::ja)==rows.end()){
                auto next=rosterAdvance(frame,v,rows);
                if(lateAdvance!=next.has_value() || (decision.hudChanged && next)){
                    lateAdvance=next.has_value();
                    decision.hudChanged=true;
                    decision.hudBlocks.clear();
                    for(const auto& b:rows)if(!b.ko.empty())decision.hudBlocks.push_back(b);
                    if(next)decision.hudBlocks.push_back(std::move(*next));
                }
            }
        }
        if(candidate && pending.stale){
            decision.cancelledTicket=active->id;
            active=nullptr;
        }
        if(decision.hudChanged && visible){
            auto rows=visible->snapshot().overlayRows();
            if(lateAdvance)if(auto next=rosterAdvance(frame,v,rows))rows.push_back(std::move(*next));
            const auto env=makeEraseEnv(frame,v);
            for(const auto& row:rows)appendUiCaption(decision.uiCaptions,frame,env,row);
        }
        if(update!=Update::Keep){
            retryAt.reset();
            blockedThrough=0;
            if(!active && (update==Update::Retire || !automatic.isPending())){
                screen=hash;
                automatic.request(now);
            }
        }
    }
    if(active && active->phase==JobPhase::AwaitingOcr)return false;
    const bool resume=retryAt && now>=*retryAt && (retry || published) && !automatic.isPending();
    if(!o.available || active || (!resume && !automatic.due(now,autoRoute?400ms:0ms))){
        decision.nextDueMs=delayMs(autoRoute,now);
        return false;
    }
    if(!resume && o.blockedUntil>now){
        decision.nextDueMs=std::chrono::ceil<std::chrono::milliseconds>(o.blockedUntil-now).count();
        return false;
    }
    decision.reuseUi=resume;
    retryAt.reset();
    automatic.start(now);
    return true;
}

UiJob UiState::begin(Job& j,bool reuse){
    UiJob work;
    const auto* previous=observed();
    if(previous)work.capturedThrough=previous->arrivalGeneration();
    if(reuse){
        work.source=UiJob::Source::Retained;
        j.rows=previous->snapshot().overlayRows();
    }
    return work;
}

void UiState::submitOcr(UiJob& work,Job& j,SceneKind scene,const Frame& original,const Frame* live,
                        Detections boxes,Translation tx,MobileBatch& out){
    if(work.source==UiJob::Source::Fresh)j.rows=uiRows(original,scene,std::move(boxes));
    // Only this ticket's detections can cover a change during OCR. Restored
    // obstacles and cached rows from the previous layer are not evidence.
    std::optional<Time> missed;
    for(const auto& change:work.unparked){
        if(work.source==UiJob::Source::Retained ||
           std::ranges::none_of(j.rows,[&](const Block& row){return inside(change.region,row.box);}))
            missed=change.changedAt;
    }
    auto candidate=std::make_unique<UiObserver>();
    if(published)published->snapshot().reconcile(original,j.rows);
    ParkedRows retained;
    auto held=reconcileParked(parked,original,live,j.rows,retained);
    candidate->begin(original,original.hash(original.view(),false),j.rows,observed());
    if(live){
        auto current=live->hash(live->view(),false);
        if(candidate->observe(*live,current,UiPhase::autoRequest).stale || candidate->snapshot().newModal(*live)){
            screen=current;
            automatic.request(*work.latestAt);
            throw StaleCapture("Stale UI detection");
        }
        work.latestAt.reset();
    }
    work.candidate=std::move(candidate);
    work.parked.swap(retained);
    for(const auto& row:j.rows)out.identity.push_back(strToUtf8(row.ja));
    for(auto& row:j.rows)if(row.ko.empty())row.ko=glossaryLabel(row.ja);
    work.labels.prepare(j.rows,tx,out,held);
    if(missed){
        work.publication.followUp=UiJob::Publication::FollowUp::Rescan;
        work.publication.requested=*missed;
    }
}

void UiJob::Publication::apply(AutoScan& scan)const noexcept{
    if(followUp==FollowUp::Rescan)scan.request(requested);
    if(followUp==FollowUp::VerifyEmpty)scan.scheduleEmptyFollowUp(requested);
}

void UiState::stage(UiJob& work,Job& j,bool partial,bool hasReplies,Time now,const Frame& source,
                    bool autoRoute,MobileBatch& out){
    using FollowUp=UiJob::Publication::FollowUp;
    auto& result=work.publication;
    const auto env=makeEraseEnv(source,source.view());
    for(const auto& row:j.rows)appendUiCaption(out.captions,source,env,row);
    // Empty targets reserve layout space but never count as visible ink.
    const bool drawable=std::ranges::any_of(out.captions,[](const MobileCaption& c){return !c.text.target.empty();});
    if(partial){
        if(work.retryDelay){
            if(*work.retryDelay>0 && autoRoute)result.retryAt=now+std::chrono::milliseconds(*work.retryDelay);
            if(*work.retryDelay==0){
                for(const auto& task:work.labels.tasks)for(auto index:task.destinations){
                    const auto& row=j.rows[index];
                    if(row.ko.empty())work.parked.try_emplace(position(row.box),source,row);
                }
            }
        }else if(hasReplies){
            result.followUp=FollowUp::Rescan;
            result.requested=now;
        }
        result.replace=out.replace=drawable;
    }else if(autoRoute && !drawable && result.followUp==FollowUp::None){
        result.followUp=FollowUp::VerifyEmpty;
        result.requested=j.captured;
    }
    // Preview the deadline without overwriting later live observations.
    auto preview=automatic;
    result.apply(preview);
    out.nextDueMs=delay(preview,autoRoute,result.retryAt,now);
}

void UiState::commit(UiJob& work,Job& j,const Frame& source){
    const auto hash=source.hash(source.view(),false);
    const auto* previous=observed();
    // Inheritance and exhaustion allocate. Prepare them on a private copy
    // so an exception leaves the staged candidate and its rows retryable.
    std::unique_ptr<UiObserver> prepared;
    if(previous && previous->hasPopupEvidence()){
        prepared=std::make_unique<UiObserver>(*work.candidate);
        prepared->published(j.rows);
        prepared->inheritArrival(*previous,work.capturedThrough,j.rows);
        if(work.source==UiJob::Source::Fresh && prepared->hasArrival())
            prepared->retryArrivals(work.capturedThrough);
    }
    // From here to ticket retirement all ownership transfers are no-throw.
    if(!prepared){
        prepared=std::move(work.candidate);
        prepared->published(std::move(j.rows));
    }
    auto& result=work.publication;
    result.apply(automatic);
    retryAt=result.retryAt;
    blockedThrough=work.retryDelay && (retryAt || *work.retryDelay==0)?work.capturedThrough:0;
    parked.swap(work.parked);
    screen=hash;
    interiorBefore.reset();
    if(result.replace){
        published=std::move(prepared);
        retry.reset();
        lateAdvance=false;
    }else retry=std::move(prepared);
}
}
