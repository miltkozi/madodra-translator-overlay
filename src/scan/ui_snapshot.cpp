#include "frame_observations.h"
#include "ui_snapshot.h"
#include "scan_samples.h"
#include "ui_ocr.h"
#include "label_ink.h"

namespace md {
UiSnapshot::Samples UiSnapshot::sample(const Frame& f,Rect r,int halfX,int halfY) {
    auto grid=[&](auto read){
        Samples result{};
        auto pixels=f.pixels();
        for(int j=0;j<12;++j){
            auto row=pixels.data()+(r.y+(2*j+1)*r.h/24)*f.w+r.x;
            for(int i=0;i<48;++i)result[j*48+i]=uint8_t(read(row+(2*i+1)*r.w/96));
        }
        return result;
    };
    if(!halfX && !halfY)return grid([](auto p){return luminance(*p);});
    int dx=halfX,dy=halfY*f.w;
    if(!dx || !dy)return grid([&](auto p){return (luminance(*p)+luminance(p[dx+dy])+1)/2;});
    return grid([&](auto p){return (luminance(*p)+luminance(p[dx])+luminance(p[dy])+luminance(p[dx+dy])+2)/4;});
}

bool UiSnapshot::retainedInk(const Box& box,const Frame& f,const Samples& current,Registration mode){
    const bool plate=mode==Registration::WholePlate;
    auto matches=[&](const LabelInk& ink){return plate?ink.wholePlate():ink.stationary();};
    auto original=LabelInk::compare(box.samples,current);
    if(matches(original))return true;
    // No shift can recover more directed edges than the reference owns.
    if(plate && std::ranges::any_of(original.bands,[](auto c){return c.total<LabelInk::minimumBandEdges;}))return false;
    // A one-pixel step of the native artwork is half a pixel at 1080p.
    // Shift the whole grid together within the original erasure padding.
    const int units=plate && f.w<3840?2:1;
    int radius=units*std::min(box.region.h/10,f.w/640);
    for(int d=1;d<=radius;++d)for(int dy=-d;dy<=d;++dy)for(int dx=-d;dx<=d;++dx){
        if(std::max(abs(dx),abs(dy))!=d)continue;
        auto r=box.region;
        r.x+=dx/units;
        r.y+=dy/units;
        int hx=dx%units,hy=dy%units;
        if(r.x+std::min(hx,0)<0 || r.y+std::min(hy,0)<0 ||
           r.right()+std::max(hx,0)>f.w || r.bottom()+std::max(hy,0)>f.h)continue;
        if(matches(LabelInk::compare(box.samples,sample(f,r,hx,hy))))return true;
    }
    return false;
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
    add(hud::leftAnchor.pixels(view));
    add(hud::rightAnchor.pixels(view));
}

bool UiSnapshot::collectionAppeared(const Frame& f,Rect view){
    // Area averaging attenuates both the cores and the edge contrast of
    // tiny glyphs. Keep two-axis detail and positional stability mandatory.
    int scale=std::clamp(view.h-180,0,270);
    int bright=145+scale/6,contrast=36+scale*20/270;
    bool arrived=false;
    for(auto& probe:collectionProbes){
        auto current=sample(f,probe.slot);
        const auto& previous=probe.candidate?probe.provisional:probe.confirmed;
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
            drift+=(current[i]>=bright)!=(previous[i]>=bright);
        }
        bool text=cores>=10+scale/32 && cores<240 && horizontal>=20+scale/45 &&
                  vertical>=28 && newEdges>=24;
        const bool rejected=probe.state==CollectionState::Rejected;
        if(probe.state!=CollectionState::Vacant){
            // Low-contrast text can also match the vacant backdrop. Its
            // confirmed signature takes precedence while the ink is visible.
            if(rejected && text && sameBackdrop(probe.confirmed,current)){
                probe.vacantPolls=0;
                probe.candidate=false;
                continue;
            }
            if(!text || (rejected && sameBackdrop(probe.baseline,current))){
                // The retry may land on the first blank. Keep its confirmed
                // evidence and count that poll even if rejection happens now.
                probe.candidate=false;
                if(++probe.vacantPolls<2)continue;
                probe.state=CollectionState::Vacant;
                probe.vacantPolls=0;
                probe.baseline=current;
                withdraw(probe.slot);
                continue;
            }
            probe.vacantPolls=0;
        }
        if(text && (probe.candidate || probe.state==CollectionState::Confirmed) &&
           drift<=std::max(4,cores/8)){
            probe.confirmed=current;
            probe.state=CollectionState::Confirmed;
            probe.candidate=false;
            arrive(probe.slot);
            arrived=true;
        }else{
            probe.candidate=text;
            if(text)probe.provisional=current;
        }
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
    if(previous){
        lastCollection=previous->lastCollection;
        generation=previous->generation;
    }
    lastScrollShift=0;
    visible.clear();
    changedLabels.clear();
    growth = replaced = false;
    auto view = f.view();
    sourceView=view;
    front = foreground(f, view);
    panel = front.close || gachaMenu(f,view) ? Rect{} : f.speechPanel(view);
    enemyPanel=front.close && std::ranges::find(found,L"敵情報",&Block::ja)!=found.end();
    std::optional<MapHud> scratch;
    map=FrameAnalysis::mapFor(f,view,scratch);
    strip=guideLayout(f,view);
    surface=battleSurface(f,view);
    homeSpeaking=strip==GuideLayout::Home && homeSpeechVisible(f,view);
    speechPending=speechReady=false;
    if(homeSpeaking)homeInk=f.hash(hud::homeSpeech.pixels(view),true,false);
    if(strip==GuideLayout::Corridor && panel.w){
        auto writing=f.speechInkBounds(panel);
        if(std::ranges::none_of(found,[&](const Block& b){return inside(b.box,writing);}))panel={};
        else writingInk=speechSignature(f,panel,panel,f.dualBubble(view).w!=0,{});
    }
    guideOnly=!found.empty() && std::ranges::all_of(found,[&](const Block& b){return guideRow(b.box,view);});
    banner.reset();
    if (strip!=GuideLayout::Corridor && gachaMenu(f, view)){
        std::optional<BannerPage> page;
        banner=FrameAnalysis::bannerFor(f,view,page);
    }
    const bool equivalent=previous && previous->sourceView==view &&
        previous->strip==strip && previous->front.close==front.close && previous->isBanner()==isBanner() &&
        previous->front.reward==front.reward && (!banner || !previous->banner->headingChanged(*banner));
    content.seed(f,view,found,front.close && guideOnly,banner.has_value(),equivalent?&previous->content:nullptr);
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
            party = hud::partyIconLeft.pixels(view);
        if (r.y >= view.y + view.h * .50 && r.y < view.y + view.h * .56)
            party = hud::partyIconRight.pixels(view);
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
            int h = std::max({8, view.h / 55, r.h});
            // Keep the original box for disappearance. Tile empty space separately
            // so a single growing line isn't diluted by the rest of the panel.
            auto watch = [&](Rect strip) {
                // Store only safe-area pixels for both the baseline and all
                // later grew() samples. System bars can animate independently.
                const int end=std::min(view.right(),strip.right());
                const int bottom=std::min(view.bottom(),strip.bottom());
                for (int y = std::max(view.y,strip.y); y < bottom && tiles.size() < 80; y += h)
                    for (int x = std::max(view.x,strip.x); x < end && tiles.size() < 80; x += h) {
                        Rect tile{x, y, std::min(h, end - x), std::min(h, bottom - y)};
                        if (tile.w < h / 2 || tile.h < h / 2) continue;
                        if(front.close){
                            auto interior=front.bounds.w?front.bounds:hud::modalInterior.pixels(view);
                            if(enemyPanel)interior=hud::enemyPanel.pixels(view);
                            if(!inside(tile,interior))continue;
                        }
                        int edges=f.strokeCount(tile);
                        if(edges<15)tiles.push_back({tile,edges});
                    }
            };
            watch({r.right(), r.y, view.w / 5, r.h});
            watch({r.x, r.bottom(), r.w + view.w / 5, 2 * h});
            int left = std::max(view.x, r.x - 3 * h);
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

std::optional<Blocks> UiSnapshot::retirePlate(Rect plate){
    // A cinematic cut can disturb every sampled label. Only the confirmed
    // disappearance authorizes removal of a published combat caption.
    changedLabels.clear();
    for(size_t i=0;i<visible.size();++i)
        if(visible[i].box==plate && !visible[i].ko.empty())changedLabels.push_back(i);
    return retireChanged();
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

void UiSnapshot::retainTranslated(const Blocks& found) {
    std::erase_if(boxes, [&](const Box& b) { return found[b.index].ko.empty(); });
}

// Preserve an omission only with positive per-line evidence. A new or
// regrouped OCR row always owns its occupied space.
void UiSnapshot::reconcile(const Frame& f,Blocks& rows)const{
    if(visible.empty() || banner || battleStrip(strip) || newModal(f) || changedHud(f))return;
    for(size_t i=0;i<visible.size();++i){
        const auto& old=visible[i];
        if(old.ko.empty() || old.noErase || guideRow(old.box,sourceView))continue;
        if(strip==GuideLayout::Home && inside(old.box,hud::homeSpeech.pixels(sourceView)) &&
           (homeSpeaking || homeSpeechVisible(f,sourceView)))continue;
        if(std::ranges::any_of(rows,[&](const Block& row){
            return inside(row.box,old.box) || inside(old.box,row.box);
        }))continue;
        bool held=false;
        for(const auto& b:boxes)if(b.index==i){
            held=retainedInk(b,f,sample(f,b.region));
            if(!held)break;
        }
        if(held)rows.push_back(old);
    }
}

bool UiSnapshot::withdrawn(const Blocks& rows,const Frame& f)const{
    for(const auto& box:boxes){
        if(box.index>=visible.size() || visible[box.index].ko.empty())continue;
        const auto& old=visible[box.index];
        if(guideRow(old.box,sourceView) || old.noErase)continue;
        if(std::ranges::any_of(rows,[&](const Block& b){return inside(b.box,old.box);}))continue;
        if(LabelInk::compare(box.samples,sample(f,box.region)).vanished())return true;
    }
    return false;
}

bool UiSnapshot::grew(const Frame& f) {
    auto view=f.view();
    if(!front.close && !samePanel(panel,f.speechPanel(view),view))return true;
    for (auto& b : boxes) {
        int hits = 0;
        for (auto& tile : b.neighbors) {
            int cur = f.strokeCount(tile.region);
            int added = cur - tile.edges;
            if(front.close){
                auto mask=added>=23?growthInk(f,tile.region):0;
                bool stable=mask && tile.pending && std::popcount(mask^tile.lastInk)<=4;
                tile.lastInk=mask;
                tile.pending=mask!=0;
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
    auto next = foreground(f, f.view());
    return next.changed(front) ||
           next.close!=front.close || next.bounds!=front.bounds;
}

bool UiSnapshot::changedHud(const Frame& f,UiPhase phase) const {
    auto view=f.view();
    std::optional<MapHud> scratch;
    auto current=guideLayout(f,view);
    if(current==GuideLayout::Corridor || strip==GuideLayout::Corridor || map.active())
        return current!=strip || map.changed(FrameAnalysis::mapFor(f,view,scratch));
    if(current==GuideLayout::None && FrameAnalysis::mapFor(f,view,scratch).path==PathChoice::Single)return true;
    // Tab and compact commands may swap during a camera move. Never
    // carry the command masks across targeting, a lost ring or a movie.
    if(battleStrip(strip) || battleStrip(current)){
        if(surface!=battleSurface(f,view))return true;
        if(phase==UiPhase::manualRequest)return false;
    }
    return current!=strip && (actionStrip(current) || actionStrip(strip) ||
        current==GuideLayout::SingleTarget || strip==GuideLayout::SingleTarget ||
        current==GuideLayout::Target || strip==GuideLayout::Target);
}

bool UiSnapshot::speakerChanged(const Frame& f) const {
    if (!panel.w) return false;
    auto next = f.speechPanel(f.view());
    return !next.w || (panel.x < f.w / 2) != (next.x < f.w / 2) ||
           (strip==GuideLayout::Corridor && !samePanel(panel,next,sourceView));
}

static void readBanner(const Frame& frame,Rect view,BannerPage& page){
    page.heading=frame.hash(bannerHeading.pixels(view),true,false);
    page.cards=frame.hash(bannerCards.pixels(view),false);
    page.scroll={};page.bins=0;
    // At 2000x1125 the gold thumb spans x=1796..1801 inside a
    // y=305..387 rail. Ignore the green/yellow promo and the lower rule.
    if(!supportedView(view.w,view.h))return;
    // Sample both partially covered edge columns. The gold core can be
    // narrower than one physical pixel, split almost evenly across two.
    int x0=view.x+int(view.w*.898),x1=view.x+int(std::ceil(view.w*.901));
    int top=view.y+scaledInt(view.h,271,1000),bottom=view.y+scaledInt(view.h,345,1000);
    page.bins=std::min(bottom-top,int(page.scroll.size()));
    int blend=std::clamp(600-view.w,0,300);
    auto warmth=[](uint32_t p){return int(p>>16&255)-int(p>>8&255);};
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
}
BannerPage BannerPage::read(const Frame& frame,Rect view){
    BannerPage page;
    readBanner(frame,view,page);
    return page;
}
const BannerPage& FrameAnalysis::bannerFor(const Frame& f,Rect v,std::optional<BannerPage>& scratch){
    auto* owner=current(f);
    if(!owner){
        readBanner(f,v,scratch.emplace());
        return *scratch;
    }
    auto& slot=owner->banner;
    if(!slot.current(owner->epoch,v)){
        slot.stamp=0;
        readBanner(f,v,slot.value);
        slot.view=v;
        slot.stamp=owner->epoch;
    }
    return slot.value;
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
    auto heading=hud::exchangeHeading.pixels(view);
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

// A nearly saturated source needs the reverse check. Otherwise retain
// registered cores through localized changes in the plate's exposure.
static std::optional<bool> exposureVerdict(const Frame& f,Rect view,Rect plate,const auto& before,const auto& after){
    int lifted=0,darkened=0;
    for(size_t i=0;i<after.size();++i){
        lifted+=after[i]-before[i]>=96;
        darkened+=before[i]-after[i]>=96;
    }
    int half=int(after.size()/2);
    if(lifted>half && washedOut(f,view,plate))return true;
    if(darkened>half)return LabelInk::recoveredStrokes(before,after,plate.h);
    return LabelInk::registeredCores(before,after);
}

bool UiSnapshot::retainsPlate(const Frame& f,Rect plate)const{
    auto old=std::ranges::find(boxes,plate,&Box::region);
    if(old==boxes.end())return false;
    auto cur=sample(f,plate);
    return LabelInk::registeredCores(old->samples,cur).value_or(false) ||
           LabelInk::compare(old->samples,cur).stationary() ||
           LabelInk::recoveredStrokes(old->samples,cur,plate.h);
}

bool UiSnapshot::speechChanged(const Frame& f)const{
    if(strip!=GuideLayout::Home || guideLayout(f,f.view())!=strip)return false;
    return homeSpeaking!=homeSpeechVisible(f,f.view()) ||
           (homeSpeaking && Frame::changed(homeInk,f.hash(hud::homeSpeech.pixels(f.view()),true,false),true));
}

// Paint-only wakes must not advance a popup, debounce or OCR candidate.
// Revalidate the displayed surfaces without mutating any observer.
bool UiSnapshot::canRepaint(const Frame& f,Rect plate)const{
    if(speechChanged(f))return false;
    if(!sourceView.w)return true;
    if(changedHud(f) || speakerChanged(f) || newModal(f))return false;
    if(strip!=GuideLayout::None && guideLayout(f,sourceView)!=strip)return false;
    if(banner && !gachaMenu(f,sourceView))return false;
    for(const auto& box:boxes){
        if(strip==GuideLayout::Home && guideRow(box.region,sourceView))continue;
        auto cur=sample(f,box.region);
        if(plate.w && inside(box.region,plate)){
            if(auto exposed=exposureVerdict(f,sourceView,plate,box.samples,cur)){
                if(!*exposed && !retainedInk(box,f,cur,Registration::WholePlate))return false;
                continue;
            }
        }
        if(LabelInk::compare(box.samples,cur).lost() && !retainedInk(box,f,cur))return false;
    }
    return true;
}

bool UiSnapshot::stale(const Frame& f,const Frame::Hash& hash,UiPhase phase,bool battle,
                       std::optional<Clock::time_point> observed) {
    growth = popupAppeared = selectionChanged = partyChanged = collectionMoved = replaced = false;
    changedLabels.clear();
    auto view = f.view();
    // Only an analysis tick can schedule this request. A nested uiCurrent
    // validation must not consume it behind the scheduler's back.
    if(phase==UiPhase::displayed && observed && content.settled(f,*observed))growth=true;
    if (banner) {
        // Card art is translucent. Only a different heading or leaving the
        // page warrants a blank layer. Control and card updates swap in place.
        std::optional<BannerPage> page;
        const auto& next=FrameAnalysis::bannerFor(f,view,page);
        replaced = !gachaMenu(f, view) || banner->headingChanged(next);
        if (replaced) return true;
        int shift=banner->scrollShift(next);
        int previousShift=std::exchange(lastScrollShift,shift);
        if(abs(shift)>2 || (shift && previousShift==shift) ||
           (phase==UiPhase::displayed && banner->contentChanged(next)))return true;
        auto controls = hud::panelControls.pixels(view);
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
        return growth;
    }
    if(rankTitle && strokesChanged(rankInk,sample(f,*rankTitle)) &&
       !LabelInk::compare(rankInk,sample(f,*rankTitle)).stationary()){
        replaced=true;
        return true;
    }
    if(changedHud(f,phase))return true;
    // A translucent notice can fade into a bright background without
    // crossing the usual luminance delta in any tracked character.
    if(front.toast && !foreground(f,view).toast)return true;
    // Portal effects and scrolling scenery cannot invalidate the independently
    // sampled pickup strips and speech bubble.
    if(strip==GuideLayout::Corridor){
        if(!panel.w)return false;
        if(speakerChanged(f))return true;
        auto writing=f.speechInkBounds(panel);
        for(const auto& b:boxes)if(inside(b.region,writing)){
            auto current=sample(f,b.region);
            if((strokesChanged(b.samples,current) || LabelInk::compare(b.samples,current).vanished()) &&
               !retainedInk(b,f,current)){
                replaced=true;
                return true;
            }
        }
        if(phase!=UiPhase::displayed){
            auto ink=speechSignature(f,panel,f.speechPanel(view),f.dualBubble(view).w!=0,writingInk);
            growth=Frame::changed(writingInk,ink,true);
        }
        return growth;
    }
    // changedHud already validated the battle surface on the fresh frame.
    if(phase==UiPhase::manualRequest && battleStrip(strip))
        return false;
    bool anchoredHome=strip==GuideLayout::Home && guideLayout(f,view)==GuideLayout::Home;
    if(!anchoredHome && observed)speechPending=speechReady=false;
    if(anchoredHome && speechChanged(f)){
        // Retire occluded ink on the first observation. Only the analysis
        // clock can advance the settle timer or request a replacement.
        auto region=hud::homeSpeech.pixels(view);
        bool active=homeSpeechVisible(f,view);
        for(size_t i=0;i<visible.size();++i)
            if(!visible[i].ko.empty() && inside(visible[i].box,region))changedLabels.push_back(i);
        if(phase!=UiPhase::displayed)return true;
        if(observed){
            auto ink=active?f.hash(region,true,false):Frame::Hash{};
            if(!speechPending || Frame::changed(pendingInk,ink,true)){
                pendingInk=ink;
                speechSince=*observed;
            }
            speechPending=true;
            speechReady=!active || *observed-speechSince>=85ms;
        }
        return speechReady || !changedLabels.empty();
    }
    if(anchoredHome && observed && speechPending){
        // A very short tap can end before the scheduled read. Restore
        // the retired chapter link even when the original ink is back.
        speechReady=true;
        return true;
    }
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
        // Home guide slots are fixed by the complete keyboard signature.
        // Their translucent backplates are not disappearance evidence.
        if(anchoredHome && guideRow(box.region,view))continue;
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
        if(box.samples==current)continue;
        const auto ink=LabelInk::compare(box.samples,current);
        if(!ink.lost() && !strokesChanged(box.samples,current))continue;
        if(!battle && !exchangeGrid && retainedInk(box,f,current))continue;
        if((!cut || front.close) && (((phase==UiPhase::displayed || phase==UiPhase::autoRequest) && !front.toast && !battle) ||
           (exchangeGrid && inside(box.region,hud::exchangeGrid.pixels(view))))){
            auto y=scaledInt(box.region.y+box.region.h/2-view.y,2160,view.h);
            bool product=exchangeGrid && box.region.x>=view.x+view.w*2/5 &&
                         std::ranges::any_of(hud::productRows,[&](int row){return abs(y-row)<=16;});
            if(!ink.lost() && stableProductInk(box.samples,current,front.close,product))continue;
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
    growth=growth || (!battle && (strip!=GuideLayout::Home || panel.w) && grew(f));
    return growth;
}
}
