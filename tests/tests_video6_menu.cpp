#include "video6.h"

namespace md {
// The six card anchors are measured from the native slot dividers, not
// from the OCR rectangles. Duplicate products must stay in their own cell.
struct ShopCell {
    int x,y;
    const wchar_t* name;
    const wchar_t* count;
    const wchar_t* korean;
};
constexpr ShopCell shopCells[]{
    {1968,596,L"オープンヴェイス",L"残り12回",L"남은 횟수 12회"},
    {2706,596,L"エンハンスグロウ",L"残り200回",L"남은 횟수 200회"},
    {3446,596,L"エンハンスグロウ",L"残り100回",L"남은 횟수 100회"},
    {1968,1500,L"エンハンスグロウ",L"残り100回",L"남은 횟수 100회"},
    {2706,1500,L"プリズムストーン",L"残り1000回",L"남은 횟수 1000회"},
    {3446,1500,L"プリズムストーン",L"残り400回",L"남은 횟수 400회"}
};

Rect glyphBounds(const Frame& layer,Rect box,bool count){
    int left=box.right(),top=box.bottom(),right=box.x,bottom=box.y;
    for(int y=box.y;y<box.bottom();++y)for(int x=box.x;x<box.right();++x){
        auto px=layer.pixels()[size_t(y)*layer.w+x];
        // The six count labels use champagne ink on the dark inventory grid.
        if(count ? px!=0xfff2e0a8 : (px!=0xfff6f7fb && px!=0xff1c1e26))continue;
        left=std::min(x,left);right=std::max(x+1,right);
        top=std::min(y,top);bottom=std::max(y+1,bottom);
    }
    return {left,top,right-left,bottom-top};
}

struct ShopReplay {
    std::array<Rect,12> initial{},ink{};
    int badFrames=0,publications=0;
    void check(const Frame& f,const Blocks& visible,const Config& cfg,int index,bool changed,Str& log){
        // A published layer stays on screen until the next replacement.
        // Render each replacement, and check every visible slot every tick.
        OwnedFrame layer;
        if(changed || !publications){
            layer=OwnedFrame(f.w,f.h);
            Blocks grid;
            for(auto& b:visible)if(inside(b.box,{1610,505,2230,1160}) && !b.ko.empty())grid.push_back(b);
            if(!draw(layer,f,grid,cfg)){++badFrames;return;}
            ++publications;
        }
        bool valid=true;
        size_t slot=0;
        for(auto& cell:shopCells)for(bool count:{false,true}){
            int x=cell.x,y=cell.y+(count?124:0);
            auto within=[&](const Block& b){return inside(b.box,{x-325,y-60,650,120});};
            auto it=std::ranges::find_if(visible,within);
            if(it==visible.end() || std::ranges::count_if(visible,within)!=1){
                valid=false;
                ++slot;
                continue;
            }
            const auto& b=*it;
            auto r=b.box;
            if(layer.w)ink[slot]=glyphBounds(layer,r,count);
            auto g=ink[slot];
            if(!initial[slot].w)initial[slot]=g;
            bool ok=b.ja==(count?cell.count:cell.name) && !b.ko.empty() &&
                    (!count || b.ko==cell.korean) && b.lines.size()==1 && b.lines[0]==r &&
                    b.singleLine && r.x+r.w/2==x && r.y+r.h/2==y && r.h==(count?62:84) &&
                    r.w==(count?360:552) && g.w>90 && g.h>18 && g.h<=r.h &&
                    abs(g.y+g.h/2-y)<9 && g==initial[slot];
            if(!ok && !badFrames)log+=L"\nslot "+std::to_wstring(slot)+L" "+b.ja+L" "+b.ko+
                L" glyphs "+std::to_wstring(g.x)+L","+std::to_wstring(g.y)+L" "+
                std::to_wstring(g.w)+L"x"+std::to_wstring(g.h);
            valid&=ok;
            ++slot;
        }
        if(!valid){++badFrames;log+=L" grid@"+std::to_wstring(index);}
    }
};

// Replay real captures on the source clock. OCR is synchronous here so
// publication and retirement can be checked on every frame, including
// the first full-menu scan after the toast rails disappear.
void replayMenu(TestSuite& suite,TimedOcr& engine,const Str& tier,bool shop,ReplayFrames& replay){
    const Str cut=shop?L"C07":L"C04c";
    const int count=shop?180:120;
    const auto id=cut+L" "+tier;
    SceneRouter router;
    router.open(root/L"ocr_gpu");
    ScanState state;
    Blocks visible;
    int missing=0,held=0,stale=0,filtered=0,headingErrors=0;
    ShopReplay grid;
    Str log;
    bool allFull=true;
    auto unlock=[](const Block& b){return b.ja.contains(L"解放") || b.ja.contains(L"されました");};
    std::vector<Path> files;
    if(shop)files.push_back(suite.dir/L"4269.png");
    for(int i=0;i<count;++i)files.push_back(suite.dir/(L"v6-"+cut)/(std::to_wstring(i)+L".png"));
    replay.sequence(std::move(files));
    for(int i=shop?-1:0;i<count;++i){
        auto owner=replay.next();
        const auto& frame=*owner;
        auto v=frame.rect();
        auto now=Clock::time_point{}+10s+std::chrono::milliseconds(i<0?-1000:i*1000/30);
        auto hash=frame.hash(v,false);
        auto scene=router.classify(frame,v);
        bool switched=state.selectRoute(scene,router.provisional(),false);
        allFull&=state.route==ScanRoute::Full;
        bool skip=false;
        bool panel=state.anchors.observePanel(frame,frame.speechPanel(v));
        bool visual=state.observeUi(frame,v,hash,now,panel,skip);
        bool changed=false;
        bool hard=switched || (state.anchors.showingUi && state.discontinuity(frame,hash,false));
        bool modal=state.anchors.showingUi && state.anchors.ui.newModal(frame);
        if(!hard && state.anchors.showingUi){
            if(auto kept=state.anchors.ui.retireChanged()){
                visible=*kept;
                changed=true;
                state.anchors.showingUi=!visible.empty();
            }
        }
        bool first=!state.initialized;
        if((first || hard || visual || modal) && state.scheduleRefresh(now,hard,modal || state.anchors.front.toast)){
            visible.clear();
            changed=true;
            state.anchors.showingUi=false;
            state.anchors.ui={};
        }
        state.anchors.screen=hash;
        state.initialized=true;
        // Include the production demo refreshes as well as timer-driven scans.
        bool recorded=shop?(i==46 || i==73 || i==100 || i==127):i==82;
        if(first || state.uiDue(now) || recorded){
            changed=true;
            state.scheduler.automatic.pending=false;
            state.scheduler.automatic.lastStarted=now;
            auto rows=engine.scan(frame,v,suite.cfg,true).value();
            bool fragment=std::ranges::any_of(rows,unlock);
            state.filterFadingNotice(rows,v,now);
            if(state.anchors.showingUi)state.anchors.ui.stabilizeExchangeHeading(frame,v,rows);
            filtered+=fragment && !std::ranges::any_of(rows,unlock);
            log+=L"\nscan "+std::to_wstring(i);
            for(auto& b:rows){
                log+=L" | "+b.ja;
                b.ko=glossaryLabel(b.ja);
                if(shop)for(auto& cell:shopCells)if(b.ja==cell.count)b.ko=cell.korean;
                if(unlock(b))b.ko=L"배틀과 스토리가 해금되었습니다.";
            }
            if(rows.empty()){
                if(state.clearAfterScan(true,now))visible.clear();
            }else{
                UiAttempt attempt;
                attempt.candidate.begin(frame,hash,rows);
                attempt.commit(state);
                state.anchors.ui.published(rows);
                visible=rows;
            }
        }
        if(i<0)continue;
        if(shop){
            grid.check(frame,visible,suite.cfg,i,changed,log);
            headingErrors+=std::ranges::count(visible,L"ボクとあの子の火星ぶらり旅イベント交換所",&Block::ja)!=1;
            bool present=std::ranges::any_of(visible,[&](const Block& b){
                return b.ko==L"인핸스 글로우" && inside(b.box,hudBox(v,1620,1400,2330,1572));
            });
            if(!present){++missing;log+=L" missing@"+std::to_wstring(i);}
        }else{
            bool shown=std::ranges::any_of(visible,unlock);
            held+=shown && state.anchors.front.toast;
            stale+=shown && i>=96;
        }
    }
    saveFile(suite.scratch/(L"replay-"+id+L".txt"),log);
    suite.test(allFull,L"V6 continuous automatic menu route "+id);
    if(shop){
        suite.test(!missing,L"V6 lower-left product "+id+L" dropouts "+std::to_wstring(missing)+L"/180");
        suite.test(!headingErrors,L"V6 stable Exchange heading "+id+L" invalid "+std::to_wstring(headingErrors)+L"/180");
        suite.test(grid.publications>=5 && !grid.badFrames,L"V6 all 12 shop labels and rendered bounds "+id+
                   L" invalid "+std::to_wstring(grid.badFrames)+L"/180");
    }
    else suite.test(held>30 && filtered && !stale && contains6(visible,L"イベント"),
                    L"V6 unlock "+id+L" stale "+std::to_wstring(stale)+L"/24, filtered "+std::to_wstring(filtered));
}
}
