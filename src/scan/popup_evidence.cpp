#include "ui_snapshot.h"
#include "scan_samples.h"
#include "ui_ocr.h"

namespace md {
// Use the same signed edge evidence for withdrawal and publication.
static void forCardEdges(const auto& vacant,const auto& original,auto visit){
    auto compare=[&](size_t i,size_t j){
        int before=int(original[i])-original[j];
        int background=int(vacant[i])-vacant[j];
        // A stroke already present on the vacant tile is not card evidence.
        if(abs(before)<=62 || (before>0?background:-background)>62)return;
        visit(i,j,before);
    };
    for(size_t i=0;i<original.size();++i){
        if(i%12)compare(i,i-1);
        if(i>=12)compare(i,i-12);
    }
}

static bool lostCardInk(const auto& vacant,const auto& original,const auto& current){
    int edges=0,kept=0;
    forCardEdges(vacant,original,[&](size_t i,size_t j,int before){
        int after=int(current[i])-current[j];
        ++edges;
        kept+=(before>0?after:-after)>=38;
    });
    return edges>=6 && kept*3<edges;
}

// A row may cross a tile boundary with less than half its width on either
// side. Register the confirmed ink on popupDetail's original 12x12 grid.
// At the outline of a glyph the unchanged endpoint can lie outside the row.
static bool coveredCardInk(const auto& tile,std::span<const Rect> rows){
    std::array<bool,12*12> edge{},covered{};
    forCardEdges(tile.quiet,tile.card,[&](size_t i,size_t j,int){edge[i]=edge[j]=true;});
    // Estimate exposure only from uncovered background. Neither dense
    // translated text nor a neighboring new stroke can bias this reference.
    const auto r=tile.region;
    int delta=0,background=0;
    for(size_t i=0;i<tile.card.size();++i){
        int x=r.x+(2*int(i%12)+1)*r.w/24;
        int y=r.y+(2*int(i/12)+1)*r.h/24;
        covered[i]=std::ranges::any_of(rows,[&](Rect box){
            return x>=box.x && x<box.right() && y>=box.y && y<box.bottom();
        });
        if(covered[i] || edge[i])continue;
        delta+=int(tile.card[i])-tile.quiet[i];
        ++background;
    }
    if(background)delta/=background;
    bool found=false;
    for(size_t i=0;i<tile.card.size();++i){
        if(!edge[i] || abs(int(tile.card[i])-tile.quiet[i]-delta)<38)continue;
        if(!covered[i])return false;
        found=true;
    }
    return found;
}

static bool sameSlot(Rect r,Rect s){
    return 2*(std::min(r.right(),s.right())-std::max(r.x,s.x))>=std::min(r.w,s.w) &&
           2*(std::min(r.bottom(),s.bottom())-std::max(r.y,s.y))>=std::min(r.h,s.h);
}

static bool sameLabel(const Block& a,const Block& b){
    return a.kind==b.kind && a.ja==b.ja && sameSlot(a.box,b.box);
}

static bool connected(Rect a,Rect b,Rect tile){
    int dx=std::max(a.x,b.x)-std::min(a.right(),b.right());
    int dy=std::max(a.y,b.y)-std::min(a.bottom(),b.bottom());
    return (dx<=tile.w/8 && dy<=tile.h/2) || (dy<=0 && dx<=tile.w/3);
}

// Tiles locate the card, not its individual rows. Exclude published labels
// before following the connected title, paragraph and footer, in any order.
std::vector<const Block*> UiObserver::arrivalRows(const Blocks& rows,uint64_t capturedThrough)const{
    std::vector<const Block*> pendingRows,card;
    if(arrivals.empty())return card;
    for(const auto& row:rows){
        if(baseline.strip==GuideLayout::Home && row.ja!=L"受取")continue;
        if(!japanese(row.ja) && row.ko.empty())continue;
        bool existing=baseline.visible.empty()
            ? std::ranges::any_of(baseline.boxes,[&](const Box& b){return b.region==row.box ||
                  std::ranges::find(row.lines,b.region)!=row.lines.end();})
            : std::ranges::any_of(baseline.visible,[&](const Block& b){return !b.ko.empty() && sameLabel(row,b);});
        if(!existing)pendingRows.push_back(&row);
    }
    std::vector<Rect> cluster;
    for(const auto& a:arrivals)if(a.generation<=capturedThrough)cluster.push_back(a.region);
    if(cluster.empty())return card;
    auto tile=cluster.front();
    for(size_t i=0;i<cluster.size() && !pendingRows.empty();++i){
        auto region=cluster[i];
        std::erase_if(pendingRows,[&](const Block* b){
            if(!connected(region,b->box,tile))return false;
            card.push_back(b);
            cluster.push_back(b->box);
            return true;
        });
    }
    return card;
}

// OCR reads the entire screen. A distant update may publish independently
// but does not count as evidence for a tile or a partially recognized card.
bool UiObserver::remoteUpdate(const Blocks& rows,const Blocks* translated)const{
    if(arrivals.empty() || baseline.visible.empty() || baseline.strip==GuideLayout::Home || !pendingCard.required.empty())return false;
    bool changed=false;
    for(const auto& row:rows){
        if(guideRow(row.box,baseline.sourceView) || (!japanese(row.ja) && row.ko.empty()))continue;
        if(std::ranges::any_of(baseline.visible,[&](const Block& old){return !old.ko.empty() && sameLabel(row,old);}))continue;
        if(translated && std::ranges::none_of(*translated,[&](const Block& out){
            return !out.ko.empty() && sameLabel(row,out);
        }))return false;
        changed=true;
    }
    return changed;
}

// Only the captured component can be explained or exhausted. Later
// arrivals survive even at a shared corner and cannot bridge two cards.
std::vector<UiObserver::Arrival> UiObserver::disconnected(std::vector<Rect> seeds,uint64_t capturedThrough)const{
    auto remaining=arrivals;
    for(size_t i=0;i<seeds.size() && !remaining.empty();++i){
        auto region=seeds[i];
        std::erase_if(remaining,[&](const Arrival& a){
            if(a.generation>capturedThrough || !connected(region,a.region,a.region))return false;
            seeds.push_back(a.region);
            return true;
        });
    }
    return remaining;
}

bool UiObserver::inheritArrival(const UiObserver& old,uint64_t capturedThrough,std::span<const Block> rendered){
    generation=std::max(generation,old.generation);
    if(baseline.sourceView!=old.baseline.sourceView)return false;
    // Exhausted cards no longer have an Arrival. Seeding from a frame
    // that still contains A would make A the quiet backdrop when B is
    // published. Transfer both the confirmed ink and the vacancy count,
    // only for slots that remain unoccupied in the new snapshot.
    for(const auto& tile:old.emptyTiles)if(tile.rejection!=CardRejection::None){
        auto slot=std::ranges::find(emptyTiles,tile.region,&PopupTile::region);
        if(slot!=emptyTiles.end())*slot=tile;
    }
    for(const auto& probe:old.collectionProbes)if(probe.state==CollectionState::Rejected){
        auto slot=std::ranges::find(collectionProbes,probe.slot,&CollectionProbe::slot);
        if(slot!=collectionProbes.end())*slot=probe;
    }
    if(old.arrivals.empty())return false;
    std::vector<Rect> explained;
    for(const auto& b:old.pendingCard.required)explained.push_back(b.box);
    // A replacement can read a tooltip before the displayed observer has
    // confirmed its second poll. Only direct coverage explains later tiles:
    // adjacent arrivals must not be consumed through a shared corner.
    const auto newRows=old.arrivalRows(baseline.visible,UINT64_MAX);
    auto covered=[&](const PopupTile& tile){
        const auto region=tile.region;
        bool spanning=false;
        std::vector<Rect> translated;
        for(const auto* row:newRows){
            const auto box=row->box;
            if(box.right()<=region.x || region.right()<=box.x ||
               box.bottom()<=region.y || region.bottom()<=box.y)continue;
            if(std::ranges::none_of(rendered,[&](const Block& out){
                return !out.ko.empty() && sameLabel(*row,out);
            }))return false;
            translated.push_back(box);
            spanning|=box.x<region.x || box.right()>region.right() ||
                      box.y<region.y || box.bottom()>region.bottom();
        }
        return !translated.empty() && (!spanning || coveredCardInk(tile,translated));
    };
    for(const auto& a:old.disconnected(std::move(explained),capturedThrough)){
        // Home uses collection probes instead of empty menu tiles. Keep
        // the confirmed ink, quiet baseline and first vacancy together.
        if(old.baseline.strip==GuideLayout::Home && baseline.strip==GuideLayout::Home){
            // OCR can see the collection button before its second poll.
            // Only the translated row at this slot explains that arrival.
            if(std::ranges::any_of(rendered,[&](const Block& row){
                return row.ja==L"受取" && !row.ko.empty() && sameSlot(row.box,a.region);
            }))continue;
            auto probe=std::ranges::find(old.collectionProbes,a.region,&CollectionProbe::slot);
            if(probe==old.collectionProbes.end())continue;
            auto slot=std::ranges::find(collectionProbes,a.region,&CollectionProbe::slot);
            if(slot==collectionProbes.end())collectionProbes.push_back(*probe);
            else *slot=*probe;
            arrivals.push_back(a);
            continue;
        }
        auto tile=std::ranges::find(old.emptyTiles,a.region,&PopupTile::region);
        if(tile==old.emptyTiles.end() || covered(*tile))continue;
        auto slot=std::ranges::find(emptyTiles,a.region,&PopupTile::region);
        if(slot==emptyTiles.end())emptyTiles.push_back(*tile);
        else *slot=*tile;
        arrivals.push_back(a);
    }
    return !arrivals.empty();
}

// A retry can spell every label differently. Register the captured ink
// before deciding whether the previous card's missing rows still matter.
std::optional<Point> UiObserver::cardOffset(const std::vector<const Block*>& rows,const Frame* frame)const{
    const auto& card=pendingCard;
    if(card.required.empty())return Point{};
    std::vector<Point> offsets{{0,0}};
    auto propose=[&](int x,int y){
        if(std::ranges::none_of(offsets,[&](Point p){return p.x==x && p.y==y;}))
            offsets.push_back({x,y});
    };
    bool subset=true;
    std::optional<Point> shared;
    for(auto b:rows){
        bool known=false;
        for(const auto& old:card.required){
            if(b->kind!=old.kind)continue;
            Rect r=b->box;
            bool exact=b->ja==old.ja;
            if(exact){
                known=true;
                if(!shared)shared=Point{r.x-old.box.x,r.y-old.box.y};
            }
            auto proposeBox=[&](Rect a,bool matched){
                if(!matched && (std::max(a.h,r.h)>2*std::min(a.h,r.h) ||
                                std::max(a.w,r.w)>2*std::min(a.w,r.w)))return;
                propose(r.x-a.x,r.y-a.y);
                // A changed reading can resize a centered or right-aligned box.
                propose(r.x-a.x+(r.w-a.w)/2,r.y-a.y+(r.h-a.h)/2);
                propose(r.right()-a.right(),r.y-a.y);
            };
            proposeBox(old.box,exact);
            // A split or truncated reading may be the only remaining anchor.
            if(old.lines.size()>1)for(auto line:old.lines)proposeBox(line,false);
        }
        subset&=known;
    }
    if(!frame || card.signatures.empty())return shared.value_or(Point{});
    auto aligned=[&](Point delta){
        size_t needed=card.signatures.size()/2+1,remaining=card.signatures.size();
        for(const auto& stamp:card.signatures){
            if(remaining<needed)return false;
            --remaining;
            Rect r=stamp.region;
            r.x+=delta.x;
            r.y+=delta.y;
            if(r.x<0 || r.y<0 || r.right()>frame->w || r.bottom()>frame->h)continue;
            TileInk ink{};
            popupDetail(*frame,r,&ink);
            if(sameBackdrop(stamp.ink,ink) && --needed==0)return true;
        }
        return false;
    };
    for(auto delta:offsets)if(aligned(delta))return delta;
    // Search around each plausible anchor for independent OCR jitter.
    int radius=std::clamp(arrivals.front().region.w/24,2,16);
    for(auto delta:offsets)for(int dy=-radius;dy<=radius;++dy)for(int dx=-radius;dx<=radius;++dx){
        Point adjusted{delta.x+dx,delta.y+dy};
        if(aligned(adjusted))return adjusted;
    }
    // A strict label subset alone cannot prove replacement. Otherwise
    // mismatching image samples at every proposed location retire the card.
    return subset?shared:std::nullopt;
}

static std::vector<Rect> cardLines(const Block& block){
    Rect box=block.box;
    std::vector<Rect> lines;
    // A shortened detection can still carry line metadata from the full
    // paragraph. Only the part inside its current OCR box is evidence.
    for(auto line:block.lines){
        int x=std::max(line.x,box.x),y=std::max(line.y,box.y);
        int w=std::min(line.right(),box.right())-x,h=std::min(line.bottom(),box.bottom())-y;
        if(w>0 && h>0)lines.push_back({x,y,w,h});
    }
    if(lines.empty() || (lines.size()==1 && lines.front()==box)){
        // Some backends supply only a box and explicit line breaks.
        int count=1+int(std::ranges::count(block.ja,L'\n'));
        lines.clear();
        for(int i=0;i<count;++i){
            int y=box.y+i*box.h/count;
            lines.push_back({box.x,y,box.w,box.y+(i+1)*box.h/count-y});
        }
    }
    return lines;
}

bool UiObserver::rememberArrival(const Blocks& rows,const Frame* frame,uint64_t capturedThrough){
    auto card=arrivalRows(rows,capturedThrough);
    if(card.empty())return false;
    auto registered=cardOffset(card,frame);
    if(!registered)pendingCard={};
    auto delta=registered.value_or(Point{});
    // A registered card may be regrouped on retry. Keep each current
    // translation unit, and retire an old one only if every source band
    // has a distinct observation of the same kind in the new capture.
    Blocks required;
    struct Band {BlockKind kind;Rect box;};
    std::vector<Band> available;
    for(auto b:card){
        auto& slot=required.emplace_back(b->kind,b->box,b->ja,Str{},cardLines(*b));
        for(auto r:slot.lines)available.push_back({slot.kind,r});
    }
    for(auto& old:pendingCard.required){
        old.box.x+=delta.x;
        old.box.y+=delta.y;
        for(auto& line:old.lines){
            line.x+=delta.x;
            line.y+=delta.y;
        }
        bool complete=std::ranges::all_of(old.lines,[&](Rect line){
            auto found=std::ranges::find_if(available,[&](const Band& band){
                auto r=band.box;
                // Measure coverage against the original line. A smaller
                // rectangle contained in it is not sufficient by itself.
                return old.kind==band.kind &&
                       2*(std::min(line.right(),r.right())-std::max(line.x,r.x))>line.w &&
                       2*(std::min(line.bottom(),r.bottom())-std::max(line.y,r.y))>line.h;
            });
            if(found==available.end())return false;
            available.erase(found);
            return true;
        });
        if(!complete)required.push_back(std::move(old));
    }
    pendingCard.required=std::move(required);
    // Sample the actual text rectangles, independent of tile boundaries.
    // Empty surroundings and adjacent moving scenery must not cast votes.
    pendingCard.signatures.clear();
    if(frame)for(const auto& slot:pendingCard.required){
        Rect r=slot.box;
        if(r.x<0 || r.y<0 || r.w<=0 || r.h<=0 || r.right()>frame->w || r.bottom()>frame->h)continue;
        TileInk ink{};
        if(popupDetail(*frame,r,&ink).first>0)pendingCard.signatures.push_back({r,ink});
    }
    return true;
}

bool UiObserver::coversArrival(const Blocks& recognized,const Blocks* translated,uint64_t capturedThrough)const{
    auto card=arrivalRows(recognized,capturedThrough);
    if(card.empty() || card.size()<pendingCard.required.size())return false;
    auto present=[&](const Block& required){
        const auto& output=translated?*translated:recognized;
        return std::ranges::any_of(output,[&](const Block& row){
            return (!translated || !row.ko.empty()) && sameLabel(required,row);
        });
    };
    return std::ranges::all_of(pendingCard.required,present) &&
           std::ranges::all_of(card,[&](const Block* b){return present(*b);});
}

// Compare the original sample positions at small pixel offsets, rather
// than moving by a whole cell of the coarse 12x12 detector. Only rejected
// cards need this search, and a static background never enters it.
static bool nearbyCard(const Frame& f,Rect tile,const auto& card){
    std::array<uint8_t,144> shifted{};
    for(int dy=-4;dy<=4;++dy)for(int dx=-4;dx<=4;++dx){
        if(!dx && !dy)continue;
        Rect r{tile.x+dx,tile.y+dy,tile.w,tile.h};
        if(r.x<0 || r.y<0 || r.right()>f.w || r.bottom()>f.h)continue;
        popupDetail(f,r,&shifted);
        if(sameBackdrop(card,shifted))return true;
    }
    return false;
}

bool UiObserver::observeTiles(const Frame& f,bool pan){
    bool appeared=false;
    for(auto& t:emptyTiles){
        auto previous=t.current;
        auto [edges,lum]=popupDetail(f,t.region,&t.current);
        int lastEdges=std::exchange(t.prevEdges,edges);
        int lastLum=std::exchange(t.prevLum,lum);
        t.strong=t.paired=t.separated=false;

        bool suppressed=t.rejection==CardRejection::Suppressed;
        bool lost=suppressed && lostCardInk(t.quiet,t.card,t.current);
        bool vacant=t.arrivalEdges && (edges<=std::max(2,t.arrivalEdges/4) || sameBackdrop(t.quiet,t.current));
        bool resurfaced=t.rejection==CardRejection::Rearmed && !sameBackdrop(t.quiet,t.current);
        bool returning=resurfaced && (sameBackdrop(t.card,t.current) || nearbyCard(f,t.region,t.card));
        int gain=edges-t.edges,drop=t.meanLum-lum;
        bool strong=returning || gain>=22 || (drop>=20 && gain>=14) || (baseline.guideOnly && gain>=12) ||
                    (drop>=45 && lum<110 && edges>=16);
        // Thin strokes can be diluted by area averaging. Accept weaker
        // evidence only on quiet tiles and only in a stable adjacent pair.
        bool paired=t.edges<=8 && gain>=8;
        int residual=0,drift=0;
        std::array<unsigned,24> runs{};
        // Once the exposed backdrop changes, a new card may have fewer
        // edges than the background. Also test for displaced lettering
        // against the original quiet image, independently of registration.
        const auto& reference=resurfaced?t.priorQuiet:t.quiet;
        int offset=resurfaced?t.priorLum-lum:drop;
        if(strong || paired || lost || resurfaced)for(size_t i=0;i<t.current.size();++i){
            if(abs(int(t.current[i])-reference[i]+offset)>=38){
                ++residual;
                runs[i/12]|=1u<<(i%12);
                runs[12+i%12]|=1u<<(i/12);
            }
            drift+=abs(int(t.current[i])-previous[i])>=32;
        }
        // Each 0-to-1 transition starts a run. A disk or a rectangle
        // has at most one run in any row or column.
        t.separated=std::ranges::any_of(runs,[](unsigned bits){
            return std::popcount(bits & ~(bits<<1))>=2;
        });
        // Losing the old strokes can mean that the lettering moved.
        // Test sparse, separated detail against the original empty region
        // before allowing a new image to become the vacant baseline.
        bool replacement=(lost || resurfaced) && edges>=8 && t.separated && residual>=7 &&
                         residual<=int(t.current.size()/3);
        if((lost || vacant) && !replacement){
            t.settled=0;
            if(++t.vacantPolls>=2){
                if(suppressed){
                    t.priorQuiet=t.quiet;
                    t.priorLum=t.meanLum;
                    t.rejection=CardRejection::Rearmed;
                    // A neighboring label can have a growth probe across
                    // this same tile. The first vacancy can be blank, with
                    // the exposed texture arriving only on confirmation.
                    for(auto& box:neighbors)for(auto& probe:box.tiles){
                        auto r=probe.region;
                        if(r.right()<=t.region.x || r.x>=t.region.right() ||
                           r.bottom()<=t.region.y || r.y>=t.region.bottom())continue;
                        // Keep independent bright lettering eligible for growth.
                        if(growthInk(f,r))continue;
                        probe.edges=f.strokeCount(r);
                        probe.pending=false;
                    }
                }
                t.arrivalEdges=t.vacantPolls=0;
                t.quiet=t.current;
                t.edges=edges;
                t.meanLum=lum;
                withdraw(t.region);
            }
            continue;
        }
        t.vacantPolls=0;
        if(suppressed && (sameBackdrop(t.card,t.current) || nearbyCard(f,t.region,t.card))){
            t.settled=0;
            continue;
        }
        strong=(strong && residual>=5) || replacement;
        paired&=residual>=7 && residual<=int(t.current.size()/2);
        auto mask=strong || paired?spatialInk(f,t.region):0;
        bool still=std::popcount(mask^t.lastInk)<=5;
        bool moved=t.settled && !still && abs(lum-lastLum)>8;
        bool rebase=pan && (!baseline.tracksLabels() || (!strong && !paired) || moved);
        if(rebase || (!strong && !paired)){
            t.settled=0;
            if(rebase && !t.arrivalEdges){
                t.rejection=CardRejection::None;
                t.quiet=t.current;
                t.edges=edges;
                t.meanLum=lum;
            }
            continue;
        }
        t.lastInk=mask;
        if(still && abs(edges-lastEdges)<=4 && abs(lum-lastLum)<=8)
            t.settled=std::min(2,t.settled+1);
        else t.settled=1;
        t.strong=t.settled>=2 && strong;
        t.paired=t.settled>=2 && paired && drift<=4;
    }

    // Evaluate neighbors only after all signatures belong to this poll.
    for(auto& t:emptyTiles){
        bool corroborated=t.paired && std::ranges::any_of(emptyTiles,[&](const PopupTile& other){
            if(!other.paired || !(t.separated || other.separated))return false;
            if(t.prevEdges-t.edges+other.prevEdges-other.edges<22)return false;
            int dx=abs(t.region.x-other.region.x),dy=abs(t.region.y-other.region.y);
            return (!dx && dy==t.region.h) || (!dy && dx==t.region.w);
        });
        if(!t.strong && !corroborated)continue;
        // Keep the last confirmed signature through a transient blank,
        // including one that coincides with a failed translation callback.
        t.card=t.current;
        t.rejection=CardRejection::None;
        t.arrivalEdges=t.prevEdges;
        arrive(t.region);
        appeared=true;
    }
    return appeared;
}

bool UiObserver::hasPopupEvidence()const{
    return hasArrival() || hasRejectedCard() || std::ranges::any_of(emptyTiles,[](const PopupTile& tile){
        return tile.rejection==CardRejection::Rearmed;
    });
}

bool UiObserver::hasRejectedCard()const{
    return std::ranges::any_of(emptyTiles,[](const PopupTile& tile){
        return tile.rejection==CardRejection::Suppressed;
    }) || std::ranges::any_of(collectionProbes,[](const CollectionProbe& probe){
        return probe.state==CollectionState::Rejected;
    });
}

bool UiObserver::retryArrivals(uint64_t capturedThrough){
    std::vector<Rect> used;
    for(const auto& a:arrivals)if(a.retried && a.generation<=capturedThrough)used.push_back(a.region);
    auto next=disconnected(std::move(used),capturedThrough);
    auto exhausted=[&](Rect r){
        return std::ranges::find(arrivals,r,&Arrival::region)!=arrivals.end() &&
               std::ranges::find(next,r,&Arrival::region)==next.end();
    };
    for(auto& tile:emptyTiles)if(exhausted(tile.region)){
        tile.rejection=CardRejection::Suppressed;
        tile.settled=0;
    }
    for(auto& probe:collectionProbes)if(exhausted(probe.slot)){
        probe.state=CollectionState::Rejected;
        probe.candidate=false;
    }
    bool retired=next.size()!=arrivals.size();
    arrivals=std::move(next);
    // Revalidation can discover another card while a translation is in
    // flight. Schedule it with the batch, but its first OCR is still due.
    for(auto& a:arrivals)if(a.generation<=capturedThrough)a.retried=true;
    if(arrivals.empty())pendingCard={};
    else if(retired && !pendingCard.required.empty()){
        // A failed translation may span both generations. Keep only the
        // required rows and registration evidence belonging to survivors.
        Blocks remaining;
        for(auto b:arrivalRows(pendingCard.required,capturedThrough))remaining.push_back(*b);
        pendingCard.required=std::move(remaining);
        std::erase_if(pendingCard.signatures,[&](const auto& sig){
            return std::ranges::find(pendingCard.required,sig.region,&Block::box)==pendingCard.required.end();
        });
    }
    return !arrivals.empty();
}
}
