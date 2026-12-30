#include "video6.h"

namespace md {
namespace {
struct StoryCut {
    Str id;
    int length, handoff, fade;
    Str first, second, heading;
};

// Drive the worker's actual timers and publication decisions on the source
// clock. Keep one OCR engine across cuts, as in the live QA replay.
void playStoryCut(TestSuite& suite,TimedOcr& engine,const Str& tier,const StoryCut& cut,ReplayFrames& replay){
    SceneRouter router;
    router.open(root/L"ocr_gpu");
    ScanState state;
    auto& display=state.dialogue.display;
    int first=0,second=0,headings=0,badBody=0,badTitle=0,partialPreroll=0;
    bool routed=true,seenFade=false;
    Str log;
    auto start=Clock::time_point{}+10s;
    auto tick=[&](const Frame& f,int i,Clock::time_point now){
        auto v=f.rect();
        if(!state.initialized)engine.clearTitle();
        auto scene=router.classify(f,v);
        bool switched=state.selectRoute(scene,router.provisional(),false);
        if(state.route!=ScanRoute::Dialogue){
            routed&=i<0;
            state.reset();
            engine.clearTitle();
            return;
        }
        auto layout=storyLayout(suite.cfg,f,v);
        bool cinema=layout.cinematic && f.cinema(v);
        if(state.dialogue.expireStoryLayout(layout.subtitles,cinema,now))engine.clearTitle();
        bool retired=state.dialogue.retireLine(f,now);
        if((retired && display.layer.empty()) || (!retired && display.retireTitle(f,now)))engine.clearTitle();
        state.dialogue.observeStory(storyHashes(f,v,layout),now,!state.initialized || switched || retired);
        state.initialized=true;
        if(router.provisional() && !state.dialogue.pendingLower()){
            state.dialogue.dirtyStory(now);
        }
        if(auto pass=state.dialogue.storyPass(f,v,layout,cinema,now)){
            auto rows=engine.scan(f,v,layout,false,false,*pass).value();
            if(i<0 && cut.id==L"C03a")for(const auto& row:rows)
                partialPreroll+=row.kind==BlockKind::Dialogue && row.ja!=cut.first;
            display.preserveTitle(f,rows,now);
            log+=L"\nscan "+std::to_wstring(i);
            for(auto& b:rows)log+=L" | "+b.ja;
            bool centered=std::ranges::any_of(rows,[&](const Block& b){
                return b.kind==BlockKind::Dialogue && b.narration;
            });
            bool unmarked=!centered && !cinema && !layout.subtitles && !f.hasAdvanceDiamond(v,cinema);
            if(!state.dialogue.holdIncomplete(rows,unmarked,now) && state.dialogue.acceptStoryRead(rows,centered,*pass,now)){
                auto next=StoryDisplay::identity(rows);
                auto action=display.inspect(next);
                if(action==StoryDisplay::Action::clear){
                    display.commit({},now);
                    engine.clearTitle();
                }else if(action==StoryDisplay::Action::replace || display.moved(rows)){
                    display.commit(std::move(next),now);
                    display.setLayer(rows,layout.subtitles,cinema);
                    display.rememberInk(f,v);
                }
            }
        }
    };
    // One source frame may be observed more than once. Use the same
    // 25 ms poll and intervening worker deadlines as the QA driver.
    constexpr int preroll=36;
    auto nextTick=start;
    std::vector<Path> files;
    for(int i=0;i<cut.length+preroll;++i)
        files.push_back(suite.dir/(L"v6-"+cut.id)/(std::to_wstring(i)+L".png"));
    replay.sequence(std::move(files));
    for(int i=-preroll;i<cut.length;++i){
        auto owner=replay.next();
        const auto& f=*owner;
        require(f.w==3840 && f.h==2160,"Expected native story replay");
        auto layout=storyLayout(suite.cfg,f,f.rect());
        while((nextTick-start)*30<std::chrono::seconds(i+preroll+1)){
            auto now=nextTick;
            tick(f,i,now);
            nextTick=std::min(now+std::chrono::milliseconds(suite.cfg.pollMs(true)),state.dialogue.nextStoryWake(now,layout));
            require(nextTick>now,"Story clock must advance");
            if(i<0)continue;
            int bodies=0,titles=0;
            for(auto& b:display.layer){
                if(b.kind==BlockKind::Dialogue){
                    ++bodies;
                    auto text=b.ja;
                    // 5S retains the full-width gap after 見て！ while v6M does not.
                    std::erase(text,L'　');
                    if(i<cut.handoff && text==cut.first)++first;
                    else if(i>=cut.handoff && !cut.second.empty() && text==cut.second)++second;
                    else ++badBody;
                }
                if(b.kind==BlockKind::EpisodeTitle){
                    ++titles;
                    auto text=b.ja;
                    std::erase(text,L' ');
                    if(seenFade || i>=cut.fade || text!=cut.heading)++badTitle;
                    ++headings;
                }
            }
            if(headings && !titles)seenFade=true;
            if(bodies>1)++badBody;
            if(titles>1)++badTitle;
            // Both speakers share the same heading during the silent gap.
            if(!titles && i>=30 && i<cut.fade-2)++badTitle;
            if((badBody==1 || badTitle==1) && !log.contains(L" !"))log+=L" !"+std::to_wstring(i);
        }
    }
    auto label=cut.id+L" "+tier;
    saveFile(suite.scratch/(L"publication-"+label+L".txt"),log);
    if(cut.id==L"C03a")suite.test(!partialPreroll,L"V6 C03a preroll partial scans "+std::to_wstring(partialPreroll)+L" "+tier);
    suite.test(routed && first>=20 && (cut.second.empty() || second>=20) && !badBody,
               L"V6 complete published bodies "+label+L" invalid "+std::to_wstring(badBody));
    suite.test(!badTitle && (cut.heading.empty()?headings==0:headings>=80 && seenFade),
               L"V6 continuous titles with no recapture "+label+L" invalid "+std::to_wstring(badTitle));
}
}

void TestSuite::replayStory6(TimedOcr& engine,const Str& tier,ReplayFrames& replay){
    if(!fs::exists(dir/L"v6-C03b/125.png")){
        recordSkip(L"V6 story publication replay / tools/extract_v6_fixtures.ps1");
        return;
    }
    engine.clearTitle();
    playStoryCut(*this,engine,tier,{L"C02",180,76,121,
        L"でもさ、せっかくなんだし\n願い事は、何か考えておきなさい",
        L"せっかく…、ですかね\nやっぱり",L"もう何も恐くないEpisode11"},replay);
    playStoryCut(*this,engine,tier,{L"C03a",150,51,115,
        L"じゃじゃじゃじゃぁぁぁぁん！",L"見て！かっこいいでしょっ！\nにひひっ！",
        L"ボクとあの子の火星ぶらり旅Episode2"},replay);
    playStoryCut(*this,engine,tier,{L"C03b",90,60,0,
        L"名づけて…\n擬像遷移！どど～ん！",L"",L""},replay);

    // Exercise the cache itself, without a worker reset at the source jump.
    auto frame=[&](const Str& cut,int i){
        return *replay.get(dir/(L"v6-"+cut)/(std::to_wstring(i+36)+L".png"));
    };
    auto scan=[&](const Frame& f){
        return engine.scan(f,f.rect(),storyLayout(cfg,f,f.rect()),false).value();
    };
    auto absent=[](const Blocks& rows){return std::ranges::find(rows,BlockKind::EpisodeTitle,&Block::kind)==rows.end();};
    auto live=frame(L"C02",30),tail=frame(L"C02",122);
    auto shown=scan(live);
    auto now=Clock::time_point{}+10s;
    StoryDisplay display;
    display.layer=shown;
    display.rememberInk(live,live.rect());
    bool retired=display.retireTitle(frame(L"C02",121),now);
    Blocks old=shown,restored=shown;
    display.preserveTitle(tail,old,now+35ms);
    display.preserveTitle(live,restored,now+100ms);
    test(!absent(shown) && retired && absent(old) && !absent(restored) && absent(scan(tail)),
         L"V6 block fading Episode11 and accept restored ink "+tier);
    auto before=scan(frame(L"C03a",30));
    auto fragment=scan(frame(L"C03a",117));
    auto jump=scan(frame(L"C03b",1));
    test(!absent(before) && absent(fragment) && absent(jump),L"V6 shared OCR cache rejects ceiling fragments "+tier);
    engine.clearTitle();
}
}
