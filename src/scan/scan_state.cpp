#include "scan_state.h"
#include "ui_ocr.h"
#include <bit>

namespace md {
UiSnapshot::Samples UiSnapshot::sample(const Frame& f, Rect r) {
    Samples result{};
    auto pixels = f.pixels();
    for (int j = 0; j < 12; ++j) {
        auto row = pixels.data() + (r.y + (2 * j + 1) * r.h / 24) * f.w + r.x;
        for (int i = 0; i < 48; ++i) {
            auto p = row[(2 * i + 1) * r.w / 96];
            result[j * 48 + i] = uint8_t(luminance(p));
        }
    }
    return result;
}

// A moving horizontal rule can contribute twelve edges by itself. Count
// the two axes separately so only text-like detail starts a settle timer.
static std::pair<int,int> popupDetail(const Frame& f,Rect tile,std::array<uint8_t,144>* samples=nullptr){
    int horizontal=0,vertical=0,sum=0;
    int above[12]{};
    for(int y=0;y<12;++y){
        auto row=f.pixels().data()+size_t(tile.y+(2*y+1)*tile.h/24)*f.w+tile.x;
        int left=0;
        for(int x=0;x<12;++x){
            int l=luminance(row[(2*x+1)*tile.w/24]);
            if(samples)(*samples)[y*12+x]=uint8_t(l);
            horizontal+=x && abs(l-left)>62;
            vertical+=y && abs(l-above[x])>62;
            above[x]=left=l;
            sum+=l;
        }
    }
    return {2*std::min(horizontal,vertical),sum/144};
}

// Compare the locations of the edges, not just their number. A striped
// backdrop can keep the same total even when every other pixel changes.
static uint64_t spatialInk(const Frame& f,Rect r){
    uint64_t mask=0;
    for(int y=0;y<8;++y){
        auto row=f.pixels().data()+size_t(r.y+(2*y+1)*r.h/16)*f.w+r.x;
        for(int x=0;x<8;++x)mask=(mask<<1) | (luminance(row[(2*x+1)*r.w/16])>=165);
    }
    return mask;
}

static bool samePanel(Rect a,Rect b,Rect v){
    if(!a.w || !b.w)return a==b;
    int center=v.x+v.w/2;
    return (a.x<center)==(b.x<center) && abs(a.x-b.x)<=v.w/32 &&
           abs(a.right()-b.right())<=v.w/32 && abs(a.y-b.y)<=v.h/40 && abs(a.h-b.h)<=v.h/40;
}

// Remember the detected label across replacement attempts. The fallback
// rectangles cover the two Home layouts even before the first successful OCR.
void UiSnapshot::seedCollection(const Frame& f,Rect view){
    collectionProbes.clear();
    auto add=[&](Rect slot){
        collectionProbes.push_back({slot,sample(f,slot)});
    };
    if(lastCollection){
        auto r=lastCollection->pixels(view);
        int dx=std::max(1,r.w/6),dy=std::max(1,r.h/7);
        int x=std::max(view.x,r.x-dx),y=std::max(view.y,r.y-dy);
        add({x,y,std::min(view.right(),r.right()+dx)-x,std::min(view.bottom(),r.bottom()+dy)-y});
    }
    add(Roi{.123,.507,.033,.039}.pixels(view));
    add(Roi{.939,.519,.040,.034}.pixels(view));
}

// Compare the shape independently of global exposure.
static bool sameBackdrop(const auto& reference,const auto& current){
    int delta=0;
    for(size_t i=0;i<current.size();++i)delta+=int(current[i])-reference[i];
    delta/=int(current.size());
    int changed=0;
    for(size_t i=0;i<current.size();++i)
        changed+=abs(int(current[i])-reference[i]-delta)>=38;
    return changed<=int(current.size()/36);
}

// Compare signed horizontal and vertical differences at the original
// sample positions. Unrelated edges elsewhere do not count as retained ink.
static bool lostCardInk(const auto& vacant,const auto& original,const auto& current){
    int edges=0,kept=0;
    auto compare=[&](size_t i,size_t j){
        int before=int(original[i])-original[j];
        int background=int(vacant[i])-vacant[j];
        // A stroke already present on the vacant tile is not card evidence.
        if(abs(before)<=62 || (before>0?background:-background)>62)return;
        int after=int(current[i])-current[j];
        ++edges;
        kept+=(before>0?after:-after)>=38;
    };
    for(size_t i=0;i<original.size();++i){
        if(i%12)compare(i,i-1);
        if(i>=12)compare(i,i-12);
    }
    return edges>=6 && kept*3<edges;
}

bool UiSnapshot::collectionAppeared(const Frame& f,Rect view){
    // Area averaging attenuates both the cores and the edge contrast of
    // tiny glyphs. Keep two-axis detail and positional stability mandatory.
    int scale=std::clamp(view.h-180,0,270);
    int bright=145+scale/6,contrast=36+scale*20/270;
    bool arrived=false;
    for(auto& probe:collectionProbes){
        auto current=sample(f,probe.slot);
        int horizontal=0,vertical=0,cores=0,drift=0,newEdges=0;
        auto edge=[&](size_t i,size_t j){
            int gap=abs(int(current[i])-current[j]);
            if(gap<contrast)return false;
            newEdges+=gap>=abs(int(probe.baseline[i])-probe.baseline[j])+contrast*2/3;
            return true;
        };
        for(size_t i=0;i<current.size();++i){
            cores+=current[i]>=bright;
            horizontal+=i%48 && edge(i,i-1);
            vertical+=i>=48 && edge(i,i-48);
            drift+=(current[i]>=bright)!=(probe.last[i]>=bright);
        }
        bool text=cores>=10+scale/32 && cores<240 && horizontal>=20+scale/45 &&
                  vertical>=28 && newEdges>=24;
        if(probe.rejected){
            if(!text || sameBackdrop(probe.baseline,current)){
                if(++probe.vacantPolls>=2){
                    probe.rejected.reset();
                    probe.baseline=current;
                }
                probe.candidate=false;
                continue;
            }
            probe.vacantPolls=0;
            if(sameBackdrop(*probe.rejected,current))continue;
        }
        if(text && probe.candidate && drift<=std::max(4,cores/8)){
            if(std::ranges::find(arrivals,probe.slot)==arrivals.end())arrivals.push_back(probe.slot);
            arrived=true;
        }
        probe.last=current;
        probe.candidate=text;
    }
    return arrived;
}

void UiSnapshot::clearPopups(){
    popupAppeared=false;
    emptyTiles.clear();
    arrivals.clear();
    pendingCard={};
    collectionProbes.clear();
}

void UiSnapshot::begin(const Frame& f, const Frame::Hash& hash, const Blocks& found,const UiSnapshot* previous) {
    screen=popupScreen=hash;
    boxes.clear();
    clearPopups();
    if(previous)lastCollection=previous->lastCollection;
    lastScrollShift=0;
    visible.clear();
    changedLabels.clear();
    growth = replaced = false;
    auto view = viewport(f.w, f.h);
    front = foreground(f, view);
    panel = front.close || gachaMenu(f,view) || guideLayout(f,view)==GuideLayout::Corridor ? Rect{} : f.speechPanel(view);
    enemyPanel=front.close && std::ranges::find(found,L"敵情報",&Block::ja)!=found.end();
    map=mapHud(f,view);
    strip=guideLayout(f,view);
    guideOnly=!found.empty() && std::ranges::all_of(found,[&](const Block& b){return guideRow(b.box,view);});
    banner.reset();
    if (strip!=GuideLayout::Corridor && gachaMenu(f, view)) banner = BannerPage::read(f, view);
    exchangeGrid=std::ranges::any_of(found,[](const Block& row){return row.ja==L"交換所";}) &&
                 std::ranges::any_of(found,[](const Block& row){return row.ja==L"まとめて交換";});
    rankTitle.reset();
    if(std::ranges::any_of(found,[&](const Block& b){return rankDescription(b,view);})){
        auto heading=std::ranges::find_if(found,[&](const Block& b){return rankHeading(b,view);});
        if(heading!=found.end()){
            rankTitle=heading->box;
            rankInk=sample(f,*rankTitle);
        }
    }
    party.reset();
    collection.reset();
    // The selected party may be English-only and omitted from translated boxes.
    for (const auto& b : found) {
        if(strip==GuideLayout::Home && b.ja==L"受取"){
            collection=b.box;
            collectionInk=sample(f,b.box);
        }
        if (!b.ja.contains(L"編成") && !b.ja.contains(L"パーテ") && !b.ja.contains(L"Party")) continue;
        auto r = b.box;
        if (r.y >= view.y + view.h * .40 && r.y < view.y + view.h * .46)
            party = Roi{.508,.421,.032,.030}.pixels(view);
        if (r.y >= view.y + view.h * .50 && r.y < view.y + view.h * .56)
            party = Roi{.753,.518,.032,.032}.pixels(view);
    }
    if(strip!=GuideLayout::Home)lastCollection.reset();
    else if(collection)lastCollection=Roi::ratio(*collection,view);
    else seedCollection(f,view);
    if (party) partyInk = sample(f, *party);
    selected = commandSelection(f, view);
    // A guide-only overlay survives a Tab switch. Only a layer with
    // an actual moving action label needs to be dismissed immediately.
    bool hasAction=std::ranges::any_of(found,[&](const Block& row){return actionBanner(row.box,view);});
    underline=hasAction && (strip==GuideLayout::Tab || strip==GuideLayout::SingleTab)?
        underlinedCommand(f,view):CommandSelection::None;
    selectionChanged = partyChanged = false;
    // Every visible label needs its own disappearance baseline. Bound
    // the cost of optional neighbor probes separately for busy inventories.
    boxes.reserve(found.size());
    for (size_t index=0;index<found.size();++index) {
        const auto& block = found[index];
        // Movie guides are fixed. Verify their keycaps independently of
        // the rapidly changing camera behind the translucent strip.
        if(strip==GuideLayout::Cinema && guideRow(block.box,view))continue;
        auto baseline = [&](Rect r) {
            boxes.push_back({index, r, sample(f, r), {}});
            if(index>=64)return;
            auto& tiles = boxes.back().neighbors;
            int h = std::max({8, f.h / 55, r.h});
            // Keep the original box for disappearance. Tile empty space separately
            // so a single growing line isn't diluted by the rest of the panel.
            auto watch = [&](Rect strip) {
                int end = std::min(f.w, strip.right()), bottom = std::min(f.h, strip.bottom());
                for (int y = strip.y; y < bottom && tiles.size() < 80; y += h)
                    for (int x = strip.x; x < end && tiles.size() < 80; x += h) {
                        Rect tile{x, y, std::min(h, end - x), std::min(h, bottom - y)};
                        if (tile.w < h / 2 || tile.h < h / 2) continue;
                        if(front.close){
                            auto interior=front.bounds.w?front.bounds:Roi{.08,.08,.84,.84}.pixels(view);
                            if(enemyPanel)interior=Roi{.55,.09,.43,.84}.pixels(view);
                            if(!inside(tile,interior))continue;
                        }
                        int edges=f.strokeCount(tile);
                        if(edges<15)tiles.push_back({tile,edges});
                    }
            };
            watch({r.right(), r.y, f.w / 5, r.h});
            watch({r.x, r.bottom(), r.w + f.w / 5, 2 * h});
            int left = std::max(0, r.x - 3 * h);
            watch({left, r.y, r.x - left, r.h + 2 * h});
        };
        if (block.lines.empty())
            baseline(block.box);
        else
            for (auto r : block.lines) baseline(r);
    }
    // Watch coarse empty-space tiles on static Full menus so localized hover
    // tooltip cards or late-sliding gacha nameplates trigger a smooth refresh.
    if (!banner && !panel.w && !front.close && strip != GuideLayout::Home && strip != GuideLayout::Corridor &&
        !battleStrip(strip) && supportedView(view.w, view.h)) {
        constexpr int cols = 6, rows = 4;
        int x0 = view.x + view.w * 2 / 100, y0 = view.y + view.h * 10 / 100;
        int tw = view.w * 96 / (100 * cols), th = view.h * 82 / (100 * rows);
        for (int r = 0; r < rows; ++r) for (int c = 0; c < cols; ++c) {
            Rect tile{x0 + c * tw, y0 + r * th, tw, th};
            // The Exchange mascot occupies the left third. Only watch
            // unused space on the actual item grid for hover cards.
            if(exchangeGrid && tile.x<view.x+view.w*2/5)continue;
            bool overlaps = std::ranges::any_of(boxes, [&](const Box& b) {
                return b.region.x < tile.right() && tile.x < b.region.right() &&
                       b.region.y < tile.bottom() && tile.y < b.region.bottom();
            });
            if (overlaps) continue;
            auto& probe=emptyTiles.emplace_back();
            probe.region=tile;
            auto [edges,lum]=popupDetail(f,tile,&probe.quiet);
            probe.edges=probe.prevEdges=edges;
            probe.meanLum=probe.prevLum=lum;
        }
    }
}

std::optional<Blocks> UiSnapshot::retireChanged(){
    if(changedLabels.empty() || visible.empty())return {};
    auto changed=[&](size_t index){return std::ranges::binary_search(changedLabels,index);};
    if(collectionMoved)collection.reset();
    std::erase_if(boxes,[&](const Box& box){return changed(box.index);});
    for(auto index:changedLabels)visible.at(index).ko.clear();
    changedLabels.clear();
    Blocks kept;
    for(const auto& row:visible)if(!row.ko.empty())kept.push_back(row);
    return kept;
}

static bool sameSlot(const Block& a,const Block& b){
    auto r=a.box,s=b.box;
    return a.kind==b.kind &&
           2*(std::min(r.right(),s.right())-std::max(r.x,s.x))>=std::min(r.w,s.w) &&
           2*(std::min(r.bottom(),s.bottom())-std::max(r.y,s.y))>=std::min(r.h,s.h);
}

static bool sameLabel(const Block& a,const Block& b){
    return a.ja==b.ja && sameSlot(a,b);
}

// Tiles locate the card, not its individual rows. Exclude published labels
// before following the connected title, paragraph and footer, in any order.
std::vector<const Block*> UiSnapshot::arrivalRows(const Blocks& rows)const{
    std::vector<const Block*> pendingRows,card;
    if(arrivals.empty())return card;
    for(const auto& row:rows){
        if(strip==GuideLayout::Home && row.ja!=L"受取")continue;
        if(!japanese(row.ja) && row.ko.empty())continue;
        bool existing=visible.empty()
            ? std::ranges::any_of(boxes,[&](const Box& b){return b.region==row.box ||
                  std::ranges::find(row.lines,b.region)!=row.lines.end();})
            : std::ranges::any_of(visible,[&](const Block& b){return !b.ko.empty() && sameLabel(row,b);});
        if(!existing)pendingRows.push_back(&row);
    }
    auto tile=arrivals.front();
    auto connected=[&](Rect a,Rect b){
        int dx=std::max(a.x,b.x)-std::min(a.right(),b.right());
        int dy=std::max(a.y,b.y)-std::min(a.bottom(),b.bottom());
        return (dx<=tile.w/8 && dy<=tile.h/2) || (dy<=0 && dx<=tile.w/3);
    };
    std::vector<Rect> cluster=arrivals;
    for(size_t i=0;i<cluster.size() && !pendingRows.empty();++i){
        auto region=cluster[i];
        std::erase_if(pendingRows,[&](const Block* b){
            if(!connected(region,b->box))return false;
            card.push_back(b);
            cluster.push_back(b->box);
            return true;
        });
    }
    return card;
}

// A retry can spell every label differently. Register the captured ink
// before deciding whether the previous card's missing rows still matter.
std::optional<POINT> UiSnapshot::cardOffset(const std::vector<const Block*>& rows,const Frame* frame)const{
    const auto& card=pendingCard;
    if(card.required.empty())return POINT{};
    std::vector<POINT> offsets{{0,0}};
    auto propose=[&](int x,int y){
        if(std::ranges::none_of(offsets,[&](POINT p){return p.x==x && p.y==y;}))
            offsets.push_back({x,y});
    };
    bool subset=true;
    std::optional<POINT> shared;
    for(auto b:rows){
        bool known=false;
        for(const auto& old:card.required){
            if(b->kind!=old.kind)continue;
            Rect r=b->box;
            bool exact=b->ja==old.ja;
            if(exact){
                known=true;
                if(!shared)shared=POINT{r.x-old.box.x,r.y-old.box.y};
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
    if(!frame || card.signatures.empty())return shared.value_or(POINT{});
    auto aligned=[&](POINT delta){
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
    int radius=std::clamp(arrivals.front().w/24,2,16);
    for(auto delta:offsets)for(int dy=-radius;dy<=radius;++dy)for(int dx=-radius;dx<=radius;++dx){
        POINT adjusted{delta.x+dx,delta.y+dy};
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

bool UiSnapshot::rememberArrival(const Blocks& rows,const Frame* frame){
    auto card=arrivalRows(rows);
    if(card.empty())return false;
    auto registered=cardOffset(card,frame);
    if(!registered)pendingCard={};
    auto delta=registered.value_or(POINT{});
    // A registered card may be regrouped on retry. Keep each current
    // translation unit, and retire an old one only if every source band
    // has a distinct observation of the same kind in the new capture.
    Blocks required;
    struct Band {int kind;Rect box;};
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

bool UiSnapshot::coversArrival(const Blocks& recognized,const Blocks* translated)const{
    auto card=arrivalRows(recognized);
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

void UiSnapshot::retainTranslated(const Blocks& found) {
    std::erase_if(boxes, [&](const Box& b) { return found[b.index].ko.empty(); });
}

bool UiSnapshot::grew(const Frame& f) {
    auto view=viewport(f.w,f.h);
    if(!front.close && !samePanel(panel,f.speechPanel(view),view))return true;
    for (auto& b : boxes) {
        int hits = 0;
        for (auto& tile : b.neighbors) {
            int cur = f.strokeCount(tile.region);
            int added = cur - tile.edges;
            if(front.close){
                bool text=added>=23 && popupDetail(f,tile.region).first>=24;
                auto mask=text?spatialInk(f,tile.region):0;
                int density=std::popcount(mask);
                bool stable=text && density>=3 && density<=61 && tile.pending && std::popcount(mask^tile.lastInk)<=4;
                tile.lastInk=mask;
                tile.pending=text;
                if(!stable)continue;
            }
            bool sustained = std::exchange(tile.pending, added >= 23);
            if (!sustained && !(panel.w && tile.region.x >= panel.x && tile.region.x < panel.right() &&
                                tile.region.y >= panel.y && tile.region.y < panel.bottom()))
                continue;
            if (added >= 45 || (added >= 23 && ++hits >= 2)) return true;
        }
    }
    return false;
}

bool UiSnapshot::newModal(const Frame& f) const {
    auto next = foreground(f, viewport(f.w, f.h));
    return next.changed(front) ||
           next.close!=front.close || next.bounds!=front.bounds;
}

bool UiSnapshot::changedHud(const Frame& f,UiPhase phase) const {
    auto view=viewport(f.w,f.h);
    auto current=guideLayout(f,view);
    if(current==GuideLayout::Corridor || strip==GuideLayout::Corridor || map.active())
        return current!=strip || map.changed(mapHud(f,view));
    if(current==GuideLayout::None && mapHud(f,view).path==PathChoice::Single)return true;
    // Manual battle scans tolerate a moving camera and command-layout
    // changes. Disappearing map text above must still cancel publication.
    if(phase==UiPhase::manualRequest && battleStrip(strip) && battleStrip(current))return false;
    return current!=strip && (actionStrip(current) || actionStrip(strip) ||
        current==GuideLayout::SingleTarget || strip==GuideLayout::SingleTarget ||
        current==GuideLayout::Target || strip==GuideLayout::Target);
}

bool UiSnapshot::speakerChanged(const Frame& f) const {
    if (!panel.w) return false;
    auto next = f.speechPanel(viewport(f.w, f.h));
    return !next.w || (panel.x < f.w / 2) != (next.x < f.w / 2);
}

BannerPage BannerPage::read(const Frame& frame, Rect view) {
    BannerPage page{frame.hash(bannerHeading.pixels(view), true, false), frame.hash(bannerCards.pixels(view), false), {}};
    // At 2000x1125 the gold thumb spans x=1796..1801 inside a
    // y=305..387 rail. Ignore the green/yellow promo and the lower rule.
    if(!supportedView(view.w,view.h))return page;
    // Sample both partially covered edge columns. The gold core can be
    // narrower than one physical pixel, split almost evenly across two.
    int x0=view.x+int(view.w*.898),x1=view.x+int(std::ceil(view.w*.901));
    int top=view.y+MulDiv(view.h,271,1000),bottom=view.y+MulDiv(view.h,345,1000);
    page.bins=std::min(bottom-top,int(page.scroll.size()));
    int blend=std::clamp(600-view.w,0,300);
    auto warmth=[](UINT32 p){return int(p>>16&255)-int(p>>8&255);};
    for(int row=0;row<page.bins;++row){
        int y0=top+row*(bottom-top)/page.bins,y1=top+(row+1)*(bottom-top)/page.bins;
        int sum=0;
        for(int y=y0;y<y1;++y){
            auto line=frame.pixels().data()+size_t(y)*frame.w;
            int flank=std::min(warmth(line[x0-1]),warmth(line[x1]));
            int peak=0;
            for(int x=x0;x<x1;++x){
                auto p=line[x];
                int r=p>>16&255,g=p>>8&255,b=p&255;
                if(r<140 || g<110)continue;
                // Score gold continuously instead of dropping entire rows
                // when the green backdrop dilutes red by one more level.
                int score=std::min({(g-b-12)*4,(r-b-22)*5,(r-g+4+blend/15)*7});
                if(blend)score=std::min(score,(r-g-flank+2)*7);
                peak=std::max(peak,std::clamp(score,0,100));
            }
            sum+=peak;
        }
        page.scroll[row]=uint8_t(sum/(y1-y0));
    }
    for(int i=1;i+1<page.bins;++i){
        auto& score=page.scroll[i];
        if(score<30 && page.scroll[i-1]>=50 && page.scroll[i+1]>=50)
            score=std::min(page.scroll[i-1],page.scroll[i+1])/2+5;
    }
    return page;
}

static int changedCells(const Frame::Hash& a, const Frame::Hash& b) {
    int count = 0;
    for (size_t i = 0; i < a.size(); ++i) count += std::abs(a[i] - b[i]) > 48;
    return count;
}

bool BannerPage::headingChanged(const BannerPage& next) const {
    return changedCells(heading, next.heading) > 65;
}

int BannerPage::scrollShift(const BannerPage& next) const {
    if(!bins || bins!=next.bins)return 0;
    // An actual move takes gold off one end and adds it at the other.
    // Reject isolated glints, a second bright run, or a flooded rail.
    struct Thumb{int top,end;double center;};
    auto thumb=[](const BannerPage& page)->std::optional<Thumb>{
        int top=page.bins,end=0,on=0;
        for(int i=0;i<page.bins;++i)if(page.scroll[i]>=30){
            top=std::min(top,i);end=i+1;++on;
        }
        if(on<2 || end-top>on+1 || end-top>page.bins-2)return {};
        // Include partly covered endpoints even if they fall below the
        // segmentation threshold. A one-pixel move can round just one end.
        int weight=0,moment=0;
        for(int i=std::max(0,top-1);i<std::min(page.bins,end+1);++i){
            weight+=page.scroll[i];
            moment+=i*page.scroll[i];
        }
        return Thumb{top,end,double(moment)/weight};
    };
    auto a=thumb(*this),b=thumb(next);
    if(!a || !b)return 0;
    int top=b->top-a->top,end=b->end-a->end;
    double shift=b->center-a->center;
    if(std::abs(shift)<.45 || shift*top<0 || shift*end<0 ||
       abs(top-end)>std::max(1,(a->end-a->top)/4))return 0;
    int lost=0,gained=0;
    for(int i=0;i<bins;++i){
        int delta=next.scroll[i]-scroll[i];
        if((i-a->center)*shift<0)lost+=std::max(0,-delta);
        else gained+=std::max(0,delta);
    }
    if(lost<15 || gained<15)return 0;
    // Sub-bin and single-bin motion use the same two-poll confirmation.
    if(!top || !end || std::abs(shift)<1.4)return shift>0?2:-2;
    return int(std::round(shift*2));
}

bool BannerPage::changed(const BannerPage& next) const {
    return contentChanged(next) || scrollChanged(next);
}

bool BannerPage::contentChanged(const BannerPage& next)const{
    return headingChanged(next) || changedCells(cards,next.cards)>375;
}

static bool strokesChanged(const auto& before, const auto& after) {
    int delta = 0;
    for (size_t i = 0; i < before.size(); ++i) delta += int(after[i]) - before[i];
    delta /= int(before.size());
    std::array<int, 4> quarters{};
    int large = 0;
    for (size_t i = 0; i < before.size(); ++i) {
        if (std::abs(int(after[i]) - before[i] - delta) <= 50) continue;
        ++quarters[i % 48 / 12];
        ++large;
    }
    if (large * 100 >= 576 * 12 || std::abs(delta) > 95 ||
        std::ranges::any_of(quarters, [](int count) { return count * 100 >= 144 * 16; }))
        return true;
    // Detect vanished thin-stroke white text on dark-to-dark transitions
    // (e.g. gacha character reveal -> gacha result) whose stroke area is <12%.
    // Avoid a percentile selection on stationary labels.
    int losses=0;
    for(size_t i=0;i<before.size();++i)losses+=before[i]>=145 && int(before[i])-after[i]>=42;
    if(losses<7)return false;
    auto sorted = before;
    auto q1 = sorted.begin() + sorted.size() / 4;
    std::nth_element(sorted.begin(), q1, sorted.end());
    int bg=*q1;
    auto current=after;
    auto mid=current.begin()+current.size()/2;
    std::nth_element(current.begin(),mid,current.end());
    int threshold=std::max(145,bg+55);
    int bright=0,gone=0;
    unsigned sectors=0;
    for(size_t i=0;i<before.size();++i){
        if(before[i]<threshold)continue;
        ++bright;
        if(int(before[i])-after[i]>=42 && int(after[i])-*mid<30){
            ++gone;
            sectors|=1u<<(i%48/8);
        }
    }
    return bright>=10 && std::popcount(sectors)>=3 && gone*100>=bright*65;
}

// White price and product lettering is opaque even when background art or
// dust particles move behind it. Require intact bright strokes, preserved
// contrast against dark background pixels, and no localized quarter shift.
static bool stableProductInk(const auto& before,const auto& after,bool modal=false,bool product=false){
    // Dim modal labels can have few samples above 220 even at rest.
    const int white=modal?205:220;
    int ink=0,changed=0,dark=0;
    std::array<int,4> fixed{};
    int64_t inkBefore=0,inkAfter=0,darkBefore=0,darkAfter=0,darkDelta=0;
    for(size_t i=0;i<before.size();++i){
        if(before[i]>=white){
            ++ink;
            inkBefore+=before[i];
            inkAfter+=after[i];
        }else if(before[i]<=165){
            ++dark;
            darkBefore+=before[i];
            darkAfter+=after[i];
            darkDelta+=std::abs(int(after[i])-before[i]);
        }
        if(product && (before[i]>=white || after[i]>=white)){
            if(abs(int(before[i])-after[i])>16)product=false;
            else ++fixed[i%48/12];
        }
        if((before[i]>=white && after[i]<200) || (after[i]>=white && before[i]<200))++changed;
    }
    if(ink<12 || ink>=int(before.size())/3 || dark<48 || changed>1)return false;
    int baseContrast=int(inkBefore/ink-darkBefore/dark);
    int curContrast=int(inkAfter/ink-darkAfter/dark);
    if(curContrast<55 || curContrast*100<baseContrast*60)return false;
    if(darkDelta>=int64_t(dark)*45)return false;
    // Exchange artwork may cross a whole quarter of the product name.
    // Only bypass the midtone veto if every white core is unchanged and
    // there is ample evidence across the entire name (never a quantity).
    if(product && std::ranges::all_of(fixed,[](int n){return n>=6;}))return true;
    int darkShift=int((darkAfter-darkBefore)/dark);
    int midLost=0;
    std::array<int,4> quarters{};
    for(size_t i=0;i<before.size();++i){
        if(before[i]>=white)continue;
        bool midDrop=before[i]>=166 && before[i]-int(after[i])>=45;
        midLost+=midDrop;
        if(midDrop || std::abs(int(after[i])-before[i]-darkShift)>50)
            ++quarters[i%48/12];
    }
    if(midLost>=8)return false;
    return std::ranges::none_of(quarters,[](int count){return count*100>=144*16;});
}

void UiSnapshot::stabilizeExchangeHeading(const Frame& f,Rect view,Blocks& rows)const{
    if(!exchangeGrid || visible.empty())return;
    auto heading=hudBox(view,1500,240,3800,420);
    for(const auto& box:boxes){
        if(box.index>=visible.size() || !inside(box.region,heading))continue;
        const auto& old=visible[box.index];
        if(!old.ja.ends_with(L"交換所") || old.ja.size()<6)continue;
        auto fresh=sample(f,box.region);
        int ink=0,changes=0;
        for(size_t i=0;i<fresh.size();++i){
            ink+=box.samples[i]>=185;
            changes+=abs(int(fresh[i])-box.samples[i])>30;
        }
        if(ink<12 || changes>1)continue;
        for(auto& row:rows){
            if(!inside(row.box,heading) || !row.ja.ends_with(L"交換所") || !inside(row.box,old.box))continue;
            if(abs(int(row.ja.size())-int(old.ja.size()))<=1)row=old;
        }
    }
}

static bool collectionInkHeld(const auto& before,const auto& after){
    int cores=0,kept=0,dark=0,background=0,light=0;
    for(size_t i=0;i<before.size();++i){
        if(before[i]>=210){
            ++cores;
            kept+=after[i]>=195;
            light+=after[i];
        }else if(before[i]<165){
            ++dark;
            background+=after[i];
        }
    }
    return cores>=8 && dark>=24 && kept*10>=cores*9 && light/cores-background/dark>=32;
}

bool UiSnapshot::stale(const Frame& f, const Frame::Hash& hash, UiPhase phase, bool battle) {
    growth = popupAppeared = selectionChanged = partyChanged = collectionMoved = replaced = false;
    changedLabels.clear();
    auto view = viewport(f.w, f.h);
    if (banner) {
        // Card art is translucent. Only a different heading or leaving the
        // page warrants a blank layer. Control and card updates swap in place.
        auto next = BannerPage::read(f, view);
        replaced = !gachaMenu(f, view) || banner->headingChanged(next);
        if (replaced) return true;
        int shift=banner->scrollShift(next);
        int previousShift=std::exchange(lastScrollShift,shift);
        if(abs(shift)>2 || (shift && previousShift==shift) ||
           (phase==UiPhase::displayed && banner->contentChanged(next)))return true;
        auto controls = Roi{.48,.54,.51,.24}.pixels(view);
        for (const auto& box : boxes) {
            if (!inside(box.region,controls)) continue;
            // A flare can push the translucent fill above 218. Count only
            // crossings of the near-white cores of the control lettering.
            auto fresh = sample(f,box.region);
            int crossings=0;
            for (size_t i=0;i<fresh.size();++i) {
                if ((box.samples[i]>=238 && fresh[i]<185) || (fresh[i]>=238 && box.samples[i]<185))
                    if (++crossings>=9) return true;
            }
        }
        return false;
    }
    if(rankTitle && strokesChanged(rankInk,sample(f,*rankTitle))){
        replaced=true;
        return true;
    }
    if(changedHud(f,phase))return true;
    // A translucent notice can fade into a bright background without
    // crossing the usual luminance delta in any tracked character.
    if(front.toast && !foreground(f,view).toast)return true;
    // Portal effects and scrolling scenery cannot invalidate the independently
    // sampled pickup strips and speech bubble.
    if(strip==GuideLayout::Corridor)return false;
    // A manual request uses Full even in battle. Only an actual battle
    // strip may tolerate command and camera changes during translation.
    if(phase==UiPhase::manualRequest && (battle || (battleStrip(strip) && battleStrip(guideLayout(f,view)))))
        return false;
    bool anchoredHome=strip==GuideLayout::Home && guideLayout(f,view)==GuideLayout::Home;
    if(collection){
        auto cur=sample(f,*collection);
        collectionMoved=strokesChanged(collectionInk,cur) && !(anchoredHome && collectionInkHeld(collectionInk,cur));
        if(collectionMoved && !anchoredHome)return true;
        if(collectionMoved)seedCollection(f,view);
    }
    if (battle || selected != CommandSelection::None) {
        auto next = commandSelection(f, view);
        selectionChanged = next != CommandSelection::None && selected != next;
        if(underline!=CommandSelection::None && underline!=underlinedCommand(f,view)){
            replaced=selectionChanged=true;
            return true;
        }
    }
    const bool cut = !battle && strip!=GuideLayout::Corridor && Frame::sceneCut(screen, hash, sceneCutPercent(phase));

    // Count logical labels once even if a paragraph has several baselines.
    size_t previous = SIZE_MAX;
    int tracked = 0, changed = 0;
    bool dirty = false;
    for (auto& box : boxes) {
        if (box.index != previous) {
            ++tracked;
            previous = box.index;
            dirty = false;
        }
        if(dirty)continue;
        if(anchoredHome && collection && box.region==*collection){
            if(collectionMoved)changedLabels.push_back(box.index);
            continue;
        }
        auto current=sample(f,box.region);
        if(!strokesChanged(box.samples,current))continue;
        if((!cut || front.close) && (((phase==UiPhase::displayed || phase==UiPhase::autoRequest) && !front.toast && !battle) ||
           (exchangeGrid && inside(box.region,hudBox(view,1600,396,3840,1890))))){
            auto y=MulDiv(box.region.y+box.region.h/2-view.y,2160,view.h);
            bool product=exchangeGrid && box.region.x>=view.x+view.w*2/5 &&
                         (abs(y-596)<=16 || abs(y-1500)<=16);
            if(stableProductInk(box.samples,current,front.close,product))continue;
        }
        dirty=true;
        changedLabels.push_back(box.index);
        ++changed;
    }
    replaced = changed > 0 && changed * 2 >= tracked;
    partyChanged = party && strokesChanged(partyInk, sample(f, *party));
    if (collectionMoved || (cut && (boxes.empty() || phase==UiPhase::manualRequest)) || selectionChanged || changed || partyChanged)
        return true;
    if(anchoredHome && !collection && phase==UiPhase::displayed && collectionAppeared(f,view)){
        popupAppeared=true;
        return true;
    }
    // Detect settled hover tooltip cards or late-sliding gacha nameplates in
    // previously empty regions without cancelling in-flight translations.
    // Preserve the scan-time quiet anchor across small changes. A fade can
    // add less than one threshold of detail on every single observation.
    if (phase == UiPhase::displayed && !battle && !emptyTiles.empty()) {
        observeTiles(f,Frame::sceneCut(popupScreen,hash,sceneCutPercent(phase)));
        popupScreen=hash;
    }
    if(popupAppeared)return true;
    // Bright, uniform cream panels can light every Home key sample.
    growth=!battle && (strip!=GuideLayout::Home || panel.w) && grew(f);
    return growth;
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

void UiSnapshot::observeTiles(const Frame& f,bool pan){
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
        bool strong=returning || gain>=22 || (drop>=20 && gain>=14) || (guideOnly && gain>=12) ||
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
                }
                t.arrivalEdges=t.vacantPolls=0;
                t.quiet=t.current;
                t.edges=edges;
                t.meanLum=lum;
                std::erase(arrivals,t.region);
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
        bool rebase=pan && (!tracksLabels() || (!strong && !paired) || moved);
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
        if(std::ranges::find(arrivals,t.region)==arrivals.end())arrivals.push_back(t.region);
        popupAppeared=true;
    }
    if(arrivals.empty())pendingCard={};
}

static bool bannerCandidate(const Block& b, Rect view, bool ultimate) {
    if(b.ja==L"通常攻撃" || b.ja==L"戦闘スキル")return false;
    if (b.kind != 3 || b.ja.size() < 2 || b.ja.contains(L'\n')) return false;
    auto band = skillAreas[ultimate ? 1 : 0].pixels(view);
    int y = b.box.y + b.box.h / 2;
    return y >= band.y && y < band.bottom() && b.box.x < band.right() &&
           (ultimate ? b.box.x >= band.x : b.box.right() > band.x);
}

void SkillBanner::remember(const Blocks& shown, Rect view, bool ultimate) {
    const Block* best = nullptr;
    auto distance = [&](Rect r) { return abs(2 * (r.x - view.x) + r.w - view.w); };
    for (auto& b : shown)
        if (!b.ko.empty() && bannerCandidate(b, view, ultimate) && (!best || distance(b.box) < distance(best->box)))
            best = &b;
    if (best) {
        displayed = *best;
        expires = {};
    }
}

bool SkillBanner::restore(Blocks& found, Rect view, Clock::time_point now, bool ultimate) {
    // Only the next scan of the same banner can inherit a visible translation.
    auto old = std::exchange(displayed, std::nullopt);
    if (!old || (expires != Clock::time_point{} && now > expires)) return false;
    for (auto& b : found) {
        if (!bannerCandidate(b, view, ultimate) || b.ja.size() >= old->ja.size()) continue;
        auto r = b.box, p = old->box;
        if (r.right() <= p.x || p.right() <= r.x || abs((2 * r.y + r.h) - (2 * p.y + p.h)) > std::max(r.h, p.h))
            continue;
        if (old->ja.starts_with(b.ja) || (4 * b.ja.size() < 3 * old->ja.size() && old->ja.contains(b.ja))) {
            b = std::move(*old);
            return true;
        }
    }
    return false;
}

// Measure both frames at the same stroke and gap locations, even when
// the background brightens past the threshold used to select the strokes.
static std::pair<int,int> narrationLevels(const StoryInk& head, const Frame& frame) {
    auto light = frame.hash(head.region, false);
    int strokes=0, gaps=0, ink=0, spaces=0;
    for (size_t i=0;i<head.samples.size();++i) {
        if (head.samples[i]>=120) { strokes+=light[i]; ++ink; }
        if (!head.samples[i]) { gaps+=light[i]; ++spaces; }
    }
    if (ink<24 || spaces<24) return {};
    return {strokes/ink-gaps/spaces, gaps/spaces};
}

// Compare old bright strokes only: extending the line adds ink, but does not
// remove the initial glyphs. Use the OCR baseline, not an empty ROI margin.
bool StoryInk::lost(const Frame& frame, bool checkContrast) const {
    if (!region.w) return false;
    auto fresh = checkContrast?frame.narrationHash(region):frame.hash(region,true);
    int ink = 0, gone = 0;
    for (size_t i = 0; i < samples.size(); ++i) {
        if (samples[i] < 120) continue;
        ++ink;
        // Enter at 120, release below 85 with a substantial drop.
        // A stationary stroke near either boundary remains latched.
        gone += fresh[i]<85 && int(samples[i])-fresh[i]>=46;
    }
    if (ink >= 24 && gone * 100 >= ink * 46) return true;
    // A fade to a brighter scene keeps the old glyph positions bright.
    // Compare them to the original gaps, which are now equally bright.
    if (!checkContrast || baselineContrast<=0) return false;
    const auto [contrast, background]=narrationLevels(*this,frame);
    return background>145 && contrast<20 && contrast*2<=baselineContrast;
}

void TitleInk::remember(const Frame& f,const Block& row){
    // New dialogue can appear while the same title is fading. Do not
    // rebase the original glyphs on a partially transparent frame.
    if(caption==row.ja && width==f.w && height==f.h && strokes.size()>=8)return;
    width=f.w;height=f.h;
    caption=row.ja;
    auto r=row.box;
    strokes.clear();
    strong=false;
    if(r.x<0 || r.y<0 || r.w<=0 || r.h<=0 || r.right()>f.w || r.bottom()>f.h)return;
    std::array<int,6> columns{};
    const int step=std::max(1,r.h/32),gap=std::max(1,r.h/14);
    auto pixels=f.pixels();
    for(int y=r.y;y<r.bottom();y+=step)for(int x=r.x+gap;x<r.right();x+=step){
        size_t i=size_t(y)*f.w+x;
        auto p=pixels[i];
        int red=p>>16&255,green=p>>8&255,blue=p&255;
        if(red<115 || red-blue<22 || red-green<4 || green-blue<8)continue;
        int contrast=luminance(p)-luminance(pixels[i-gap]);
        if(contrast>=40)strokes.push_back({i,i-gap,contrast});
        if(contrast>=60)++columns[(x-r.x)*6/r.w];
    }
    // A ceiling edge or the last bright letter of a fading heading
    // cannot seed a fresh baseline across the entire name.
    // At 320 px a whole glyph is only a few source samples wide.
    int required=std::clamp(MulDiv(f.w,1,320),1,3);
    strong=strokes.size()>=8 && std::ranges::count_if(columns,[](int n){return n>=2;})>=required;
}
bool TitleInk::lost(const Frame& f,int percent)const{
    if(strokes.size()<8)return false;
    if(width!=f.w || height!=f.h)return true;
    auto pixels=f.pixels();
    int64_t baseline=0,remaining=0;
    for(auto [ink,gap,contrast]:strokes){
        if(ink>=pixels.size())return true;
        baseline+=contrast;
        remaining+=std::clamp(luminance(pixels[ink])-luminance(pixels[gap]),0,contrast);
    }
    return remaining*100<baseline*percent;
}

void StoryDisplay::rememberInk(const Frame& frame, Rect) {
    heads = {};
    remainingLines.clear();
    centered = false;
    auto heading=std::ranges::find(layer,4,&Block::kind);
    if(heading==layer.end())title={};
    else title.remember(frame,*heading);
    for (auto& b : layer) {
        if (b.kind != 0 && b.kind != 1) continue;
        auto r = b.lines.empty() ? b.box : b.lines.front();
        if (b.kind == 1) {
            centered = b.narration;
            // A repeated opening word or unchanged first row must not keep
            // the old ending alive. Only track ink that has already appeared.
            if(!centered){
                if(r.w>3*r.h){
                    Rect tail{r.x+3*r.h,r.y,r.w-3*r.h,r.h};
                    remainingLines.push_back({tail,frame.hash(tail,true)});
                }
                for(size_t i=1;i<b.lines.size();++i)
                    remainingLines.push_back({b.lines[i],frame.hash(b.lines[i],true)});
            }else{
                for(size_t i=1;i<b.lines.size();++i){
                    remainingLines.push_back({b.lines[i],frame.narrationHash(b.lines[i])});
                }
            }
            r.w = std::min(r.w, 3 * r.h);
        }
        heads[b.kind] = {r, b.kind==1 && centered?frame.narrationHash(r):frame.hash(r,true)};
        if (b.kind==1 && centered) heads[1].baselineContrast=narrationLevels(heads[1],frame).first;
    }
}

bool StoryDisplay::retireTitle(const Frame& f,Clock::time_point now){
    // Retire the vanished heading without waiting for the typewriter
    // debounce or clearing the unchanged speaker and dialogue beneath it.
    // A bounded scan may seed the title during fade-in. Retire at the
    // visible fade edge even when that first sample was slightly dim.
    if(!title.lost(f,45))return false;
    std::erase_if(layer,[](const Block& b){return b.kind==4;});
    retiredTitle=std::exchange(title,TitleInk{});
    titleRetry=now+800ms;
    displayed=identity(layer);
    return true;
}

void StoryDisplay::preserveTitle(const Frame& f,Blocks& rows,Clock::time_point now)const{
    // OCR can still read the outgoing text on a diamond-triggered scan.
    // A different high-contrast heading may appear during the cooldown.
    if(now<titleRetry)std::erase_if(rows,[&](const Block& row){
        if(row.kind!=4)return false;
        if(retiredTitle.matches(row.ja))return retiredTitle.lost(f,65);
        TitleInk candidate;
        candidate.remember(f,row);
        return !candidate.fresh();
    });
    if(std::ranges::find(rows,4,&Block::kind)!=rows.end() || !title.present(f))return;
    for(const auto& b:layer)if(b.kind==4)rows.push_back(b);
}

bool StoryDisplay::replaced(const Frame& frame) const {
    return heads[0].lost(frame) || heads[1].lost(frame,centered) ||
           std::ranges::any_of(remainingLines,[&](const StoryInk& line){return line.lost(frame,centered);});
}

// Four dialogue quadrants keep a single newly typed kana visible in a wide ROI.
Signature storyHashes(const Frame& f, Rect view, const Config& cfg) {
    Signature sig{};
    for (size_t i = 0; i < 4; ++i) {
        if ((i == 2 && !cfg.choices) || (i == 3 && !cfg.episode)) continue;
        auto r = cfg.regions[i].pixels(view);
        if(cfg.subtitles && i!=1)continue;
        if (i != 1) {
            sig[i] = i==3?f.episodeHash(r):f.hash(r,true);
            continue;
        }
        for (int j = 0; j < 4; ++j) {
            int x = j % 2 ? r.w / 2 : 0, y = j / 2 ? r.h / 2 : 0;
            int width = j % 2 ? r.w - x : r.w / 2, height = j / 2 ? r.h - y : r.h / 2;
            sig[j ? 3 + j : 1] = f.hash({r.x + x, r.y + y, width, height}, true,true,false,cfg.subtitles);
        }
    }
    if(!cfg.subtitles)sig[7] = f.narrationHash(narrationBand.pixels(view));
    return sig;
}

static bool dialogueInkChanged(const Frame::Hash& a,const Frame::Hash& b){
    // A single sample suffices at the edge of a blank interval. After
    // a pause within a line, count newly lit cells before the faint
    // antialiased strokes reach the ordinary per-cell motion threshold.
    auto occupied=[](const Frame::Hash& band){return std::ranges::count_if(band,[](uint8_t c){return c!=0;});};
    auto before=occupied(a),after=occupied(b);
    return (!before)!=(!after) || std::abs(after-before)>=5;
}

bool different(const Signature& a, const Signature& b, bool title, bool center) {
    for (size_t i = 0; i < a.size() - (center ? 0 : 1); ++i) {
        // Ignore a few shimmering pixels around the speaker and title.
        if (i==0 || i==3) {
            if(i==3 && title && a[i].front()!=b[i].front())return true;
            // With no gold ink in either title sample, these cells are scenery.
            if ((i==0 || (title && a[i].front())) && changedCells(a[i],b[i])>42) return true;
        } else if (Frame::changed(a[i], b[i], true)) return true;
        else if ((i==1 || (i>=4 && i<=6)) && dialogueInkChanged(a[i],b[i])) return true;
    }
    return false;
}

void ScanState::acceptVerified(const Signature& next,NarrationScan mode){
    // A lower-only OCR retry never examined the center. Leave its accepted
    // baseline intact so the next observation can detect an arriving title.
    std::copy_n(next.begin(),next.size()-(mode==NarrationScan::Skip),story.begin());
}

void ScanState::observeStory(const Signature& next, Clock::time_point now, bool force) {
    bool lower=force || different(next,story,true,false);
    bool center=force || Frame::changed(next[7],story[7],true);
    if (lower) {
        bracketUntil={};
        display.emptyOnce=false;
        dirtyStory(now);
        // Keep the growth deadline through balanced churn as glyphs move
        // into place. Only a clear loss of ink cancels it early.
        int added=0,lost=0;
        for(int i:{1,4,5,6})for(size_t k=0;k<story[i].size();++k){
            added+=!story[i][k] && next[i][k];
            lost+=story[i][k] && !next[i][k];
        }
        if(lost>=5 && lost>added*2)lastGrowth={};
        else if(added>=5 && added>lost*2 && !force)lastGrowth=now;
        lowerEmpty=false;
    }
    if (center) {
        if (display.centered) display.emptyOnce=false;
        centerStable=now;
        centerPending=true;
    }
    // Accumulate sub-threshold changes against the last accepted title
    // signature instead of continually moving the baseline with each tick.
    auto baseline=story[3],middle=story[7];
    story=next;
    if(!center)story[7]=middle;
    if(!force && baseline.front()==next[3].front() && changedCells(baseline,next[3])<=42)
        story[3]=baseline;
}

Clock::time_point ScanState::nextStoryWake(Clock::time_point captured, const Config& layout) const {
    const int delay = display.delay(layout.debounce);
    if (storyPending) {
        if(captured<bracketUntil)return bracketUntil;
        // Probe the diamond once at its earliest deadline, then keep polling
        // for it until the ordinary typewriter deadline. A miss always uses
        // the independent empty-frame confirmation interval.
        bool probe = !display.emptyOnce && !layout.subtitles && captured < stable + diamondSettle;
        auto due = stable + storyDelay(delay, probe, layout.subtitles && !display.emptyOnce);
        if(!display.emptyOnce){
            if(layout.subtitles)due=std::min(due,firstDirty+subtitleCap);
            else if(stable>firstDirty && captured<firstDirty+diamondCap)due=std::min(due,firstDirty+diamondCap);
            else due=std::min(due,std::max(firstDirty+dialogueCap,lastGrowth+std::chrono::milliseconds(delay)));
        }
        if (captured < due) return due;
    } else if (centerPending && lowerEmpty) {
        auto due = centerStable + std::chrono::milliseconds(delay);
        if (captured < due) return due;
    }
    return Clock::time_point::max();
}

std::optional<NarrationScan> ScanState::storyPass(Clock::time_point now, int debounce, bool diamond, bool subtitles) const {
    const int delay=display.delay(debounce);
    if(storyPending && !diamond && now<bracketUntil)return {};
    const auto cap=subtitles?subtitleCap:diamond?diamondCap:dialogueCap;
    bool typing=!diamond && !subtitles && now-lastGrowth<std::chrono::milliseconds(delay);
    if (storyPending && (display.emptyOnce || typing || now-firstDirty<cap) &&
        !storyReady(now-stable,delay,diamond && !display.emptyOnce,subtitles && !display.emptyOnce)) return {};
    // The joint pass still reads the lower band first. Only a confirmed
    // empty lower band permits the independent center timer to drive a scan.
    if (centerPending && (storyPending || lowerEmpty) && storyReady(now-centerStable,delay,false))
        return NarrationScan::Confirmed;
    if (storyPending) return NarrationScan::Skip;
    return {};
}

std::optional<NarrationScan> ScanState::storyPass(const Frame& frame,Rect view,const Config& layout,
                                                   bool cinema,Clock::time_point now)const{
    bool diamond=storyPending && !display.emptyOnce && !layout.subtitles &&
                 (now-stable>=diamondSettle || now-firstDirty>=diamondCap) && frame.hasAdvanceDiamond(view,cinema);
    return storyPass(now,layout.debounce,diamond,layout.subtitles);
}

bool ScanState::acceptStoryRead(const Blocks& rows,bool centered,NarrationScan pass,Clock::time_point now){
    storyPending=false;
    // A title can precede an intertitle by several ticks.
    lowerEmpty=centered || std::ranges::all_of(rows,[](const Block& b){return b.kind==4;});
    if(pass==NarrationScan::Confirmed)centerPending=false;
    if(lowerEmpty && display.centered && pass==NarrationScan::Skip){
        centerPending=true;
        return false;
    }
    if(!display.confirmEmpty(rows.empty()))return true;
    if(display.centered){
        centerPending=true;
        centerStable=now;
    }else{
        dirtyStory(now);
    }
    return false;
}

bool ScanState::refreshGuides(const Frame& frame, Rect view, bool enabled, Cache& cache, Clock::time_point now) {
    auto strip=enabled?guideLayout(frame,view):GuideLayout::None;
    if(strip!=GuideLayout::Movie && frame.film(view))strip=GuideLayout::None;
    bool changed=false;
    if(strip!=guideStrip || strip==GuideLayout::None){
        guideCheck={};
        changed=!guides.empty();
        guides.clear();
        guideStrip=strip;
    }
    if(strip!=GuideLayout::Story && strip!=GuideLayout::ShortStory && strip!=GuideLayout::Movie)return changed;
    size_t count=strip==GuideLayout::Movie?2:strip==GuideLayout::Story?5:3;
    if(guides.size()==count || (guideCheck!=Clock::time_point{} && now-guideCheck<120ms))return changed;
    guideCheck=now;
    // Confirm each slot once. A transient flare can hide arbitrary subsets.
    for(auto& next:storyGuides(frame,view,&cache)){
        if(std::ranges::find(guides,next.box.x,[](const Block& b){return b.box.x;})!=guides.end())continue;
        guides.push_back(std::move(next));
        changed=true;
    }
    std::ranges::sort(guides,{},[](const Block& b){return b.box.x;});
    return changed;
}

bool SkillWatch::changed(const Frame& f, Rect view, Clock::time_point now) {
    auto current=guideLayout(f,view);
    bool buttons=current==GuideLayout::Battle && compactCommands(f,view);
    bool dirty=seeded && (strip!=current || compact!=buttons);
    strip=current;
    compact=buttons;
    // Only a strong loss of title strokes bypasses the two-miss debounce.
    // A fast wipe can leave the guide intact for several more seconds.
    titleGone=false;
    if(ultimate.displayed && current==GuideLayout::Cinema){
        auto r=ultimate.displayed->box;
        auto ink=f.hash(r,true);
        titleGone=std::ranges::count_if(ink,[](int value){return value>=105;})<12;
    }
    if(!dirty && !titleGone && now<next)return false;
    if(dirty || titleGone)next=now;
    for (size_t i = 0; i < skillAreas.size(); ++i) {
        auto ink = f.hash(skillAreas[i].pixels(view), true);
        dirty |= seeded && Frame::changed(baseline[i], ink, true);
        baseline[i] = ink;
    }
    seeded = true;
    return dirty || titleGone;
}

bool SkillWatch::retryMissingTitle(const Blocks& rows,Rect v) {
    // The independent movie strip can survive a dropped OCR batch. Use
    // the same two-miss rule as an entirely empty skill scan.
    return !titleGone && (banner.displayed || ultimate.displayed) &&
           std::ranges::all_of(rows,[&](const Block& b){return guideRow(b.box,v);}) &&
           !std::exchange(emptyOnce,true);
}

void SkillWatch::remember(const Blocks& shown, Rect v) {
    banner.remember(shown, v);
    ultimate.remember(shown, v, true);
}

void SkillWatch::restore(Blocks& found, Rect v, Clock::time_point now) {
    banner.restore(found, v, now);
    ultimate.restore(found, v, now, true);
}

bool ScanState::selectRoute(SceneKind scene, bool provisional, bool manual) {
    auto next = routeFor(scene, manual);
    // Uncertain CNN frames are not evidence of a story exit. Revalidate
    // through the same two-empty-read path as ordinary story changes.
    if (provisional && !manual && display.inStory() && scene == SceneKind::MenuPopup) next = ScanRoute::Dialogue;
    if (next == route) return false;
    if(route==ScanRoute::Dialogue){guideCheck={};guideStrip=GuideLayout::None;}
    holdingMenu=false;
    retirePopups();
    if (route == ScanRoute::Skills) skills = {};
    command = CommandSelection::None;
    commandSettle={};
    route = next;
    return true;
}

bool ScanState::observePanel(const Frame& frame, Rect next) {
    auto view=viewport(frame.w,frame.h);
    if(next.w && foreground(frame,view).close)next={};
    bool changed=!samePanel(panel,next,view);
    // Anchor the hash grid until the geometry really changes.
    if(changed)panel=next;
    dualPanel=panel.w && frame.dualBubble(viewport(frame.w,frame.h)).w;
    if (panel.w) {
        auto anchor=frame.speechInkBounds(panel);
        auto ink=frame.hash(anchor,true,false);
        if(dualPanel && panel!=next){
            // Keep the anchor's grid, but only compare cells whose samples
            // still fall inside the current protected writing surface.
            auto safe=frame.speechInkBounds(next);
            // Frame::hash takes two samples per axis per cell.
            for(int y=0;y<24;++y)for(int x=0;x<96;++x){
                if(anchor.x+(4*x+1)*anchor.w/384>=safe.x && anchor.x+(4*x+3)*anchor.w/384<safe.right() &&
                   anchor.y+(4*y+1)*anchor.h/96>=safe.y && anchor.y+(4*y+3)*anchor.h/96<safe.bottom())continue;
                ink[y*96+x]=panelInk[y*96+x];
            }
        }
        // Keep the last timer reset as the reference. A tiny glyph can
        // take several frames to light five samples on a reduced client.
        changed |= Frame::changed(panelInk, ink, true);
        if(changed)panelInk=ink;
    }
    return changed;
}

void ScanState::filterFadingNotice(Blocks& rows,Rect view,Clock::time_point now)const{
    if(now>=noticeFadeUntil || (route!=ScanRoute::Full && route!=ScanRoute::Map) || front.toast || front.bounds.w || front.close)return;
    // At half opacity the rails have vanished, but OCR can still read
    // a fragment of the outgoing notice as a regular menu label.
    auto center=hudBox(view,634,869,3206,1231);
    std::erase_if(rows,[&](const Block& b){
        return inside(b.box,center) && (b.ja.contains(L"解放") || b.ja.contains(L"されました"));
    });
}

bool ScanState::observeUi(const Frame& frame, Rect view, const Frame::Hash& hash, Clock::time_point now,
                          bool panelChange, bool& skipUi) {
    const bool battle = route == ScanRoute::Skills || route == ScanRoute::Commands;
    auto nextMap=(route==ScanRoute::Map || route==ScanRoute::Full)?mapHud(frame,view):MapHud{};
    auto nextFront=route==ScanRoute::Full?foreground(frame,view):Foreground{};
    // Esc resets the worker. The first capture is the dismissal baseline.
    auto strip=guideLayout(frame,view);
    const bool corridor=strip==GuideLayout::Corridor;
    hudChanged=(!skipUi || initialized) && (map.changed(nextMap) || front.changed(nextFront) ||
        ((corridor || lastStrip==GuideLayout::Corridor) && strip!=lastStrip));
    lastStrip=strip;
    if(front.toast && !nextFront.toast && front.reward==RewardPanel::None && front.bounds!=stoneBand.pixels(view))
        noticeFadeUntil=now+500ms;
    if(nextFront.toast || (route!=ScanRoute::Full && route!=ScanRoute::Map))noticeFadeUntil={};
    front=nextFront;
    map=nextMap;
    // A moving portal is not a new command. During dismissal the map
    // signature owns rearming, including a change to the corridor strip.
    if(skipUi && route==ScanRoute::Map && corridor && !hudChanged){
        interiorBefore.reset();
        interiorRefresh=false;
        return false;
    }
    // Keep the last unambiguous ring through animation gaps and empty OCR reads.
    bool tab = false;
    if (route == ScanRoute::Commands) {
        auto next = commandSelection(frame, view);
        if (next != CommandSelection::None) {
            bool entered = command == CommandSelection::None;
            tab = !entered && next != command;
            command = next;
            // The underline swaps before the two buttons finish resizing, and
            // entering Commands also expands the selected ring. Keep the
            // immediate scan, then sample the settled captions once.
            if((tab || entered) && !skipUi)commandSettle=now+100ms;
        }
    }
    bool settled=commandSettle!=Clock::time_point{} && now>=commandSettle;
    if(settled){
        commandSettle={};
        automatic.changed(now,true);
    }
    // A dismissed overlay may start on a provisional Full frame. Seed both
    // bands there too, so classifier settling alone cannot undo dismissal.
    const bool ink = (route == ScanRoute::Skills || (skipUi && !skills.seeded)) && skills.changed(frame, view, now);
    bool pageChanged = false;
    bool menu = route == ScanRoute::Full && gachaMenu(frame, view);
    if (menu) {
        auto next = BannerPage::read(frame, view);
        // While displayed, the snapshot owns the persistent thumb baseline
        // and confirms one-bin movement on two consecutive observations.
        pageChanged=!banner || banner->contentChanged(next) ||
                    (!(showingUi && ui.isBanner()) && abs(banner->scrollShift(next))>2);
        banner = std::move(next);
    } else if (banner) {
        pageChanged = true;
        banner.reset();
    }
    // Confirm an interior-only cut against the pre-change image, not the
    // previous tick. A static replacement then survives the second check.
    bool interior = false;
    const bool visibleMenu = showingUi && route==ScanRoute::Full && !ui.isBanner();
    if (initialized && route!=ScanRoute::Dialogue && !menu && (visibleMenu || (!showingUi && !battle && !panel.w))) {
        if (interiorBefore) {
            interior = Frame::interiorChanged(*interiorBefore, hash);
            interiorBefore.reset();
        } else if (Frame::interiorChanged(screen, hash)) {
            interiorBefore = screen;
        }
    } else interiorBefore.reset();
    interiorRefresh = interior && visibleMenu;
    // Always sample the labels, even on ticks with a panel or ring event.
    bool labelsChanged = initialized && showingUi && ui.stale(frame, hash, UiPhase::displayed, battle);
    if(popupAt!=Clock::time_point{} && !ui.hasArrival()){
        popupAt={};
        popupRetried=automatic.pending=false;
    }
    holdingMenu=visibleMenu && ui.tracksLabels() && (!labelsChanged || ui.popupAppeared) && !hudChanged && !panelChange &&
                !ui.newModal(frame);
    bool motion = route!=ScanRoute::Dialogue && !showingUi && !menu && (!battle || skipUi) && !panel.w && Frame::changed(screen, hash, false);
    const bool visual = settled || hudChanged || (initialized && (labelsChanged || interior || motion || panelChange || tab || pageChanged));
    if (route == ScanRoute::Map && panel.w && panelChange) automatic.changed(now);
    if (hudChanged && route!=ScanRoute::Dialogue) automatic.changed(now,true);
    if (menu && pageChanged) automatic.changed(now);
    if (ink || visual) skipUi = false;
    if (ink && route == ScanRoute::Skills) automatic.changed(now,true);
    return visual;
}

bool ScanState::retireLine(const Frame& frame,Clock::time_point now){
    if(!display.replaced(frame))return false;
    // Speaker and dialogue are independent of the upper-left heading.
    Blocks remaining;
    display.retireTitle(frame,now);
    display.preserveTitle(frame,remaining,now);
    display.commit(StoryDisplay::identity(remaining),now);
    if(!remaining.empty()){
        display.layer=std::move(remaining);
        display.heads={};
        display.remainingLines.clear();
        display.centered=false;
    }
    dirtyStory(now);
    return true;
}

bool ScanState::expireStoryLayout(bool film, bool cinema, Clock::time_point now) {
    if (display.layer.empty() ||
        (display.showingFilm == film && display.showingCinema == (cinema && !film))) return false;
    if(display.showingFilm && !film)display.filmExitUntil=now+3s;
    display.commit({}, now);
    bracketUntil={};
    dirtyStory(now);
    return true;
}

bool ScanState::discontinuity(const Frame& frame, const Frame::Hash& hash, bool switched, UiPhase phase,
                              const UiSnapshot* candidate) const {
    if (switched) return true;
    const auto& snapshot = candidate ? *candidate : ui;
    if (snapshot.changedHud(frame,phase)) return true;
    if((route==ScanRoute::Full || route==ScanRoute::Map) && hudChanged && !candidate)return true;
    if (route==ScanRoute::Map && guideLayout(frame,viewport(frame.w,frame.h))==GuideLayout::Corridor)return false;
    if ((route == ScanRoute::Map || route == ScanRoute::Full) && snapshot.speakerChanged(frame)) return true;
    if (snapshot.newModal(frame)) return true;
    if (route == ScanRoute::Full || route == ScanRoute::Commands) {
        if(snapshot.replaced)return true;
        if(snapshot.collectionMoved)return guideLayout(frame,viewport(frame.w,frame.h))!=GuideLayout::Home;
        if(route==ScanRoute::Full && snapshot.tracksLabels() && !snapshot.isBanner() &&
           (candidate || holdingMenu || snapshot.popupAppeared || snapshot.canPrune()))return false;
        if (snapshot.isBanner()) return !gachaMenu(frame, viewport(frame.w, frame.h));
    }
    // Flash effects behind a battle banner are not evidence that its text
    // disappeared. Actual white/black frames are handled by FlashGate.
    return route != ScanRoute::Skills && Frame::sceneCut(screen, hash, sceneCutPercent(phase));
}

bool ScanState::uiDue(Clock::time_point now) const {
    if(popupAt!=Clock::time_point{})return automatic.pending && now>=popupAt;
    if (route == ScanRoute::Skills) return automatic.pending && (skills.titleGone || now >= skills.next);
    if (banner && automatic.pending && now-automatic.firstChange >= 600ms) return true;
    if (banner && banner->loading()) return false;
    // Short map replies can disappear within 400 ms of the last glyph.
    // Bound moving dual-bubble scenery only. A long single speech panel
    // can still be typing its second row well after 600 ms.
    if (banner || (route == ScanRoute::Map && panel.w))
        return automatic.pending && (automatic.urgent || now - automatic.changedAt >= (banner ? 170ms : 165ms) ||
                                     (dualPanel && now - automatic.firstChange >= 600ms));
    return automatic.due(now);
}

// A popup and its rejection probes belong to one displayed snapshot.
void ScanState::retirePopups(){
    if(popupPending())automatic.pending=false;
    popupAt={};
    popupRetried=false;
    ui.clearPopups();
}

void ScanState::clearUi(){
    // Keep the independent manual deadline and any replacement refresh
    // already scheduled for the new scene.
    retirePopups();
    showingUi=holdingMenu=interiorRefresh=false;
    interiorBefore.reset();
    ui={};
}

bool ScanState::scheduleRefresh(Clock::time_point now, bool interrupted, bool retryNow) {
    if(interrupted || !showingUi)retirePopups();
    if(showingUi && route==ScanRoute::Full && !interrupted && ui.popupAppeared){
        if(popupAt==Clock::time_point{})popupAt=now+AutoScan::settle;
        automatic.pending=true;
        return false;
    }
    // The old snapshot stays stale until replacement. Do not restart the
    // settle timer on every poll or a visible menu can starve its own refresh.
    const bool corridor=route==ScanRoute::Map && lastStrip==GuideLayout::Corridor;
    const bool commandChange=route==ScanRoute::Commands && (!showingUi || interrupted || ui.selectionChanged);
    bool immediate=retryNow || hudChanged || corridor || commandChange || (showingUi && ui.collectionMoved);
    if (interrupted || (showingUi && ui.partyChanged)) automatic.lastStarted = {};
    if (interrupted || immediate || !automatic.pending || (!showingUi && !automatic.urgent && !banner))
        automatic.changed(now, immediate);
    return showingUi && interrupted;
}

bool UiSnapshot::hasRejectedCard()const{
    return std::ranges::any_of(emptyTiles,[](const PopupTile& tile){
        return tile.rejection==CardRejection::Suppressed;
    }) || std::ranges::any_of(collectionProbes,[](const CollectionProbe& probe){
        return probe.rejected.has_value();
    });
}

void UiSnapshot::rejectArrival(){
    for(auto& tile:emptyTiles)if(std::ranges::find(arrivals,tile.region)!=arrivals.end()){
        tile.rejection=CardRejection::Suppressed;
        tile.settled=0;
    }
    for(auto& probe:collectionProbes)if(probe.candidate && std::ranges::find(arrivals,probe.slot)!=arrivals.end()){
        probe.rejected=probe.last;
        probe.vacantPolls=0;
        probe.candidate=false;
    }
    arrivals.clear();
    pendingCard={};
    popupAppeared=false;
}

bool ScanState::popupMiss(Clock::time_point now){
    if(!popupRetried){
        popupRetried=true;
        popupAt=now+170ms;
        automatic.pending=true;
        return true;
    }
    ui.rejectArrival();
    popupAt={};
    popupRetried=automatic.pending=false;
    return false;
}

bool ScanState::deferPopup(const Blocks& rows,Clock::time_point now,ManualTrigger trigger,const Frame* frame){
    // Passing OCR is provisional. Only a published translation completes
    // the replacement. OCR and translation misses share one retry budget.
    if(!popupPending() || !showingUi)return false;
    // Authorization belongs to the capture, not the OCR completion time.
    // An intervening ordinary read must leave the scheduled retry intact.
    if(trigger!=ManualTrigger::Popup || now<popupAt)return true;
    if(ui.rememberArrival(rows,frame))return false;
    if(popupMiss(now) || !rows.empty())return true;
    holdingMenu=false;
    return false;
}

bool ScanState::clearAfterScan(bool empty, Clock::time_point now) {
    if (!empty) {
        skills.emptyOnce = false;
        return false;
    }
    if (route == ScanRoute::Skills && showingUi && std::exchange(skills.emptyOnce, true)) {
        automatic.pending = false;
        clearUi();
        skills.banner = {};
        skills.ultimate = {};
        return true;
    }
    automatic.empty(now);
    if (showingUi && route != ScanRoute::Skills && !holdingMenu) {
        clearUi();
        return true;
    }
    return false;
}

bool ScanState::acceptStory(const Result<void>& result) const {
    // A cancelled WinHTTP wait can finish as either an error or a late success.
    if (flash.paused || route != ScanRoute::Dialogue) return false;
    if (!result) throw std::runtime_error(utf(result.error().message));
    return true;
}
}
