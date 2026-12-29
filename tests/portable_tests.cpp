#include "portable/mobile_engine.h"
#include "erase.h"
#include "japanese_char.h"
#include "scan_state.h"
#include "ui_ocr.h"
#include "translation_plan.h"
#include <cstdio>
#include <thread>

namespace {
using namespace md;
int passed=0;
void check(bool value,const char* label){
    require(value,label);
    ++passed;
}
void rejects(auto fn,const char* label){
    try{fn();}catch(const std::runtime_error&){++passed;return;}
    throw std::runtime_error(label);
}

void unicode(){
    for(std::string s:{"ASCII","日本語 한국어","𠮷野 🚀","\x7f\xc2\x80\xdf\xbf\xe0\xa0\x80\xf4\x8f\xbf\xbf"})
        check(strToUtf8(utf8ToStr(s))==s,"UTF-8 round trip");
    for(auto s:{"\x80","\xc1\xbf","\xc2","\xe0\x80\x80","\xed\xa0\x80","\xed\xbf\xbf",
                "\xf0\x8f\xbf\xbf","\xf4\x90\x80\x80","\xf5\x80\x80\x80","\xf0\x9f\x92","\xe1\x81Z"})
        rejects([&]{utf8ToStr(s);},"malformed UTF-8");
    rejects([]{utf8ToStr(std::string_view("a\0b",3));},"embedded NUL");
    for(Str s:{Str(1,wchar_t(0xd800)),Str(1,wchar_t(0xdc00)),Str(L"x\0y",3),Str(2,wchar_t(0xd800))}){
        rejects([&]{strToUtf8(s);},"invalid native text");
        check(!validTranslationText(s),"invalid cache text");
    }
    check(japanese(L"𠮷") && scalarCount(L"𠮷野")==2,"supplementary CJK");
    check(hasRubyBase(L"𠮷",{0,20,60,32},{0,5,60,14}),"supplementary ruby base");
    Blocks rows{{1,{0,5,60,14},L"よし",{}},{1,{0,20,60,32},L"𠮷",{}}};
    removeRuby(rows);
    check(rows.size()==1 && rows.front().ruby.size()==1,"ruby erasure");
    GlossaryMatcher glossary(L"まどか => first\n鹿目まどか => full\nまどか => second\n𠮷野 => 길야\n");
    auto terms=glossary.translationTerms(L"鹿目まどかと𠮷野");
    check(terms.size()==2 && terms[0].second==L"full" && terms[1].second==L"길야","longest coverage");
    check(glossary.translationTerms(L"鹿目まどかとまどか").at(0).second==L"first","duplicate and uncovered alias");
    check(glossary.normalize(L"クェスト",true)==L"クエスト","kana correction");
    Str title=L"𠮷 Episode11";
    repairEpisode(title);
    check(title==L"𠮷Episode11","scalar boundary before episode marker");
    Cache cache(2);
    cache.set(L"𠮷",L"길");cache.set(L"b",L"2");
    check(cache.get(L"𠮷")==L"길","cache supplementary");
    cache.set(L"c",L"3");cache.set(L"d",Str(1,wchar_t(0xdb00)));cache.set(L"e",L"  ");
    check(cache.size()==2 && cache.get(L"b").empty() && cache.get(L"c")==L"3","LRU and validation");
    cache.clear();
    check(cache.size()==0,"in-memory clear");
}
void images(){
    check(viewport(2560,1080)==Rect{320,0,1920,1080},"desktop viewport");
    check(viewport(1920,1200)==Rect{0,60,1920,1080},"desktop letterbox");
    check(viewport(2400,1080,{},20./9)==Rect{0,0,2400,1080},"20:9");
    check(viewport(2400,1080,{90,0,30,0},19./9)==Rect{90,0,2280,1080},"19:9 insets");
    rejects([]{viewport(400,300,{INT_MAX,0,1,0});},"inset overflow");
    std::array<uint8_t,26> bytes{1,2,3,255,0,0,10,20,30,128,0,0,0,0,0,0,
                                 9,8,7,0,0,0,50,60,70,255};
    FrameView src{bytes,2,2,16,6};
    auto pixels=src.copy();
    check(pixels.data==std::vector<uint32_t>{0xff010203,0x80050a0f,0,0xff323c46},"padded RGBA");
    src.format=PixelFormat::BGRA8888;
    check(src.copy(Rect{1,0,1,1}).data[0]==0x800f0a05,"BGRA crop");
    src.format=PixelFormat::PBGRA8888;
    check(src.copy().data[1]==0x801e140a,"PBGRA unchanged");
    rejects([&]{src.copy(Rect{1,1,2,1});},"crop bounds");
    rejects([&]{FrameView{bytes,2,2,16,3}.copy();},"pixel stride");
    rejects([&]{FrameView{bytes,2,2,7}.copy();},"row stride");
    rejects([&]{FrameView{bytes,2,2,SIZE_MAX}.copy();},"row overflow");
    rejects([&]{FrameView{bytes,2,2,17,6}.copy();},"missing last pixel");
    uint32_t top[10]{},bottom[10]{};
    std::fill_n(bottom,10,0xff010307u);
    uint32_t reduced[5]{};
    halfRow(top,bottom,reduced);
    check(std::ranges::all_of(reduced,[](auto p){return p==0x80010204u;}),"SIMD and tail rounding");
    Frame f(960,540),dst(960,540);
    std::ranges::fill(f.data,0xff444444u);
    Blocks blocks{{3,{200,200,140,25},L"クエスト",L"퀘스트"}};
    CaptionInk ink;
    check(eraseBlock(dst,f,blocks[0],blocks,Config{},makeEraseEnv(f,f.rect()),ink) &&
          dst.data[210*960+240]!=0,"portable erase");
}
struct BrokenModel final:SceneModel {
    std::pair<int,int> inputSize()const override{return {224,128};}
    Prediction predict(const Frame&,Rect) override{throw std::runtime_error("Non-finite logits");}
};
void routing(){
    SceneRouter router(std::make_unique<BrokenModel>());
    Frame frame(320,180);
    check(router.inputSize()==std::pair{224,128},"model interface");
    check(!router.infer(frame,frame.rect()) && router.diagnostic.contains(L"Non-finite") &&
          router.inputSize()==std::pair{0,0},"model fallback reason");
    check(router.classify(frame,frame.rect())==SceneKind::Transition,"HUD fallback");
    bool same=true;
    for(int n=1;n<=16384;++n){
        auto oldWidth=std::min(16384,int(std::round(n*16./9)));
        auto oldHeight=std::min(16384,int(std::round(n*9./16)));
        same&=viewport(16384,n).w==oldWidth && viewport(n,16384).h==oldHeight;
    }
    check(same,"desktop rounding across all supported dimensions");
    GlossaryScope outer(std::make_shared<const GlossaryMatcher>(L"魔法 => outer"));
    {
        GlossaryScope inner(std::make_shared<const GlossaryMatcher>(L"魔法 => inner"));
        check(glossaryLabel(L"魔法")==L"inner","nested snapshot");
    }
    check(glossaryLabel(L"魔法")==L"outer","restored snapshot");
}
void endpoints(){
    using enum TranslateProvider;
    for(auto url:{"http://100.64.0.0","http://100.127.255.255","http://[::1]","http://[fd00::1]",
                  "http://172.31.0.1:18082","http://192.168.1.2","http://10.0.0.1"})
        check(MobileEngine::validateEndpoint(RemotePlamo,url).privateHost,"private origin");
    for(auto url:{"http://100.63.255.255","http://100.128.0.0","http://example.com","http://127.1",
                  "https://user@host","https://host:65536","https://host:0","https://host/../v1",
                  "https://host/v1?key","https://host/%2f","https://[::1]tail","ftp://localhost"})
        rejects([&]{MobileEngine::validateEndpoint(OpenAiCompat,url);},"unsafe endpoint");
    for(auto provider:{AzureTranslator,GoogleTranslate,DeepL})
        rejects([&]{MobileEngine::validateEndpoint(provider,"https://host");},"pinned provider");
    rejects([]{MobileEngine::validateEndpoint(AzureTranslator,"https://api.cognitive.microsofttranslator.com","bad\r");},"region");
    check(MobileEngine::validateEndpoint(AzureTranslator,"https://api.cognitive.microsofttranslator.com","eastus").secure,"Azure");
    check(MobileEngine::validateEndpoint(GoogleTranslate,"https://translation.googleapis.com").port==443,"Google");
    check(MobileEngine::validateEndpoint(DeepL,"https://api-free.deepl.com").secure,"DeepL");
    check(MobileEngine::validateEndpoint(OpenAiCompat,"https://openrouter.ai/api/v1").openRouter,"OpenRouter");
    check(!MobileEngine::validateEndpoint(OpenAiCompat,"https://openrouter.ai.example/api/v1").openRouter,"lookalike");
}
struct Capture {
    std::vector<uint8_t> data=std::vector<uint8_t>(960*540*4,64);
    FrameView view{data,960,540,960*4};
    Clock::time_point t=Clock::now();
    Capture(){
        for(size_t i=3;i<data.size();i+=4)data[i]=255;
    }
    void change(){
        for(int y=437;y<473;++y)for(int x=200;x<700;x+=2)
            std::fill_n(&data[(960*y+x)*4],3,uint8_t(255));
    }
};
void scalarRules(){
    Frame frame(960,540);
    const auto view=frame.rect();
    const Str three=L"𠮷野へ";
    Block shortLine{1,{390,445,180,22},three,{}};
    check(!subtitleCandidate(frame,view,shortLine),"three-scalar subtitle requires ink");
    check(speakerCaption(frame,view,{360,400,240,20},three).w==66,"speaker width counts scalars");
    StoryTracker tracker;
    shortLine.ja=L"本文\n"+three;
    check(tracker.holdIncomplete({shortLine},true,Clock::time_point{}+5s),"short supplemental-plane tail");
    Cache cache;
    Blocks inputs{{3,{},three,{}},{3,{},L"魔法少女",{}}},visible;
    auto tasks=planLabels(inputs,cache,{},visible);
    check(tasks.size()==2 && tasks[0].text==L"魔法少女","scalar length ordering");
    Str text=Str(139,L'a')+L"𠮷野へ";
    auto prefix=scalarPrefix(text,140);
    check(validTranslationText(prefix) && scalarCount(prefix)==140 && prefix.ends_with(L"𠮷"),
          "diagnostic truncation preserves supplementary scalar");
    struct Failure final:SceneModel{
        std::pair<int,int> inputSize()const override{return {1,1};}
        Prediction predict(const Frame&,Rect)override{
            throw std::runtime_error(std::string(139,'a')+"𠮷野へ");
        }
    };
    SceneRouter router(std::make_unique<Failure>());
    check(!router.infer(frame,view) && router.diagnostic.ends_with(L"𠮷") &&
          validTranslationText(router.diagnostic),"scene failure diagnostic");
    Block inset{3,{100,555,100,18},L"Enter次",{}};
    normalizeLabel(inset,{0,100,960,540});
    check(inset.ja==L"次" && inset.box.w==18,"inset does not create a footer");
    Block footer{3,{100,615,100,18},L"Enter次",{}};
    normalizeLabel(footer,{0,100,960,540});
    check(footer.ja==L"次へ" && footer.box.w==28,"footer relative to safe area");
    Block huge{3,{20,100,120,16384},L"Enter"+Str(150000,L'日'),{}};
    normalizeLabel(huge,view);
    check(huge.box.w==120,"glyph width saturates before narrowing");
}
void budgets(){
    constexpr auto limit=12*sizeof(wchar_t);
    Cache cache(10,limit);
    cache.set(L"a",L"a");cache.set(L"b",L"b");
    check(cache.size()==2 && cache.bytes()==limit && cache.get(L"a")==L"a","exact cache budget");
    cache.set(L"c",L"c");
    check(cache.get(L"b").empty() && cache.size()==2 && cache.bytes()==limit,"byte-cap LRU eviction");
    cache.set(L"a",L"1234567");
    check(cache.size()==1 && cache.bytes()==limit && cache.get(L"c").empty(),"cache growth evicts oldest");
    cache.set(L"a",L"12345678");
    check(cache.get(L"a")==L"1234567","oversize update keeps previous value");
    cache.set(L"a",L"z");
    check(cache.bytes()==limit/2,"cache replacement releases bytes");
    cache.clear();
    check(cache.bytes()==0,"cache clear releases bytes");
    Capture f;
    MobileEngine engine({DisplayMode::InPlace});
    rejects([&]{engine.loadGlossary(std::string(MobileLimits::glossary+1,'\n'));},"glossary total");
    rejects([&]{engine.loadGlossary(std::string(MobileLimits::glossaryLine+1,'a'));},"glossary line");
    engine.ingestFrame(f.view,f.t);
    auto id=engine.ingestFrame(f.view,f.t+150ms).ticket;
    std::array<MobileBox,1> huge{{{std::string(MobileLimits::ocrBox+1,'a'),{200,180,140,22}}}};
    rejects([&]{engine.ingestOcr(id,huge);},"OCR string budget");
    huge[0].text.pop_back();
    std::vector<MobileBox> many(MobileLimits::ocrBatch/MobileLimits::ocrBox+1,huge[0]);
    rejects([&]{engine.ingestOcr(id,many);},"OCR aggregate budget");
    std::vector<MobileBox> boxes;
    for(int i=0;i<33;++i)
        boxes.push_back({"魔法少女"+std::to_string(i),{80.+(i%6)*134,90.+(i/6)*60,105.,18.}});
    auto requests=engine.ingestOcr(id,boxes).requests;
    check(requests.size()==33,"valid OCR retry after budget rejection");
    std::vector<std::string> answers(requests.size(),"OK");
    answers[0].assign(MobileLimits::reply+1,'a');
    rejects([&]{engine.complete(id,answers);},"reply string budget");
    answers.assign(answers.size(),std::string(MobileLimits::reply,'a'));
    rejects([&]{engine.complete(id,answers);},"reply aggregate budget");
    answers.assign(answers.size(),"OK");
    check(engine.complete(id,answers).captions.size()==requests.size(),"valid reply retry after budget rejection");
}
void smallLabelChanges(){
    for(int stage=0;stage<3;++stage){
        Capture f;
        for(int y=200;y<224;++y)for(int x=400;x<496;++x)
            if((x/3+y/3)%2)std::fill_n(&f.data[(y*960+x)*4],3,uint8_t(255));
        MobileEngine engine({DisplayMode::InPlace});
        std::array<MobileBox,1> label{{{"魔法少女",{400,200,96,24}}}};
        engine.ingestFrame(f.view,f.t);
        auto id=engine.ingestFrame(f.view,f.t+150ms).ticket;
        if(stage>0)check(engine.ingestOcr(id,label).requests.size()==1,"label request");
        if(stage==2)check(engine.complete(id,std::array{std::string("마법소녀")}).replace,"label visible");
        check(!engine.ingestFrame(f.view,f.t+200ms).clear,"unchanged small label retained");
        Capture blank;
        auto a=f.view.copy().hash({0,0,960,540},false),b=blank.view.copy().hash({0,0,960,540},false);
        check(!Frame::changed(a,b,false) && !Frame::interiorChanged(a,b),"subthreshold label-only change");
        auto changed=engine.ingestFrame(blank.view,f.t+300ms);
        if(stage==0)rejects([&]{engine.ingestOcr(id,label);},"late OCR detects label replacement");
        else check(changed.clear,"old label invalidated");
        if(stage==1)rejects([&]{engine.complete(id,std::array{std::string("late")});},"stale label translation");
        check(engine.ingestFrame(blank.view,f.t+1200ms).needsOcr(),"small label schedules new OCR");
    }
}
void centeredRace(){
    Capture f;
    MobileEngine engine;
    engine.ingestFrame(f.view,f.t);
    auto id=engine.ingestFrame(f.view,f.t+250ms).ticket;
    std::array<MobileBox,2> fragments{{{"遠い",{310,245,160,24}},{"記憶",{490,245,160,24}}}};
    for(int y=240;y<280;++y)for(int x=310;x<650;x+=2)
        std::fill_n(&f.data[(y*960+x)*4],3,uint8_t(255));
    check(!engine.ingestFrame(f.view,f.t+300ms).needsOcr(),"center changes in flight");
    rejects([&]{engine.ingestOcr(id,fragments);},"obsolete centered OCR");
    check(!engine.ingestFrame(f.view,f.t+350ms).needsOcr(),"new center still settling");
    auto fresh=engine.ingestFrame(f.view,f.t+550ms);
    check(fresh.ticket && fresh.ticket!=id,"newer center remains pending");
    auto result=engine.ingestOcr(fresh.ticket,fragments);
    check(result.requests.size()==1 && result.requests[0].input=="遠い記憶","off-center narration fragments joined");
}
void lowerAfterNarration(){
    Capture f;
    MobileEngine engine;
    engine.ingestFrame(f.view,f.t);
    auto id=engine.ingestFrame(f.view,f.t+250ms).ticket;
    std::array<MobileBox,1> center{{{"遠い記憶",{350,245,260,24}}}};
    check(engine.ingestOcr(id,center).requests.size()==1,"initial narration request");
    auto shown=engine.complete(id,std::array{std::string("먼 기억")});
    check(shown.replace && shown.captions.size()==1,"narration published");

    f.change();
    engine.ingestFrame(f.view,f.t+500ms);
    id=engine.ingestFrame(f.view,f.t+800ms).ticket;
    std::array<MobileBox,1> lower{{{"また明日。",{230,442,300,24}}}};
    auto pending=engine.ingestOcr(id,lower);
    check(pending.requests.size()==1 && pending.requests[0].input=="また明日。","accepted lower dialogue");
    auto frame=f.view.copy();
    auto before=storyHashes(frame,frame.view(),Config{});
    for(int y=240;y<280;++y)for(int x=310;x<650;x+=2)
        std::fill_n(&f.data[(y*960+x)*4],3,uint8_t(255));
    auto after=storyHashes(f.view.copy(),frame.view(),Config{});
    check(different(before,after,true,true) && !different(before,after,true,false),"only center ink changed");
    auto tick=engine.ingestFrame(f.view,f.t+900ms);
    check(!tick.clear && !tick.needsOcr(),"center motion preserves pending lower dialogue");
    auto done=engine.complete(id,std::array{std::string("내일 봐.")});
    check(done.replace && done.captions.size()==1 && done.captions[0].text.target=="내일 봐.",
          "lower translation completes after centered publication");
}
void insetProbes(){
    Frame frame(960,540);
    std::ranges::fill(frame.data,0xff404040u);
    const Rect v{60,30,840,480};
    frame.content=v;
    Blocks rows{{3,{v.x,210,96,24},L"魔法少女",{}},
                {3,{v.right()-96,270,96,24},L"クエスト",{}},
                {3,{350,v.bottom()-24,96,24},L"お知らせ",{}}};
    UiSnapshot snapshot;
    const auto hash=frame.hash(v,false);
    snapshot.begin(frame,hash,rows);
    auto patterns=[&](Rect r){
        for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
            if((x/2+y/2)%2)frame.data[size_t(y)*frame.w+x]=0xffffffffu;
    };
    patterns({0,210,v.x,24});
    patterns({v.right(),270,60,24});
    patterns({350,v.bottom(),96,30});
    check(frame.hash(v,false)==hash && frame.strokeCount({v.right(),270,24,24})>=45,
          "text-scale motion confined to safe insets");
    for(int i=0;i<3;++i)
        check(!snapshot.stale(frame,hash,UiPhase::displayed),"excluded strips cannot invalidate labels");
    patterns({v.x+96,210,48,24});
    check(!snapshot.grew(frame) && snapshot.grew(frame),"in-viewport neighbor growth still detected");
}
void splitRuby(){
    Frame frame(960,540);
    std::ranges::fill(frame.data,0xff303030u);
    const Rect condition{552,410,23,8},party{601,411,41,8};
    Blocks rows{{3,{550,420,185,18},L"条件パーティ12345",{}}};
    rows[0].ruby={party,condition};
    splitResultLabels(frame,frame.rect(),rows);
    check(rows.size()==2 && rows[0].ruby==std::vector{condition} && rows[1].ruby==std::vector{party},
          "requirement readings split across the sword gap");

    const Rect title{580,160,170,24},name{580,194,120,24};
    for(int y=title.y+4;y<title.bottom()-4;++y)
        for(int x=title.x+6;x<title.right()-6;x+=3)frame.data[size_t(y)*frame.w+x]=0xffffdd70u;
    const Rect first{589,149,45,9},second{630,185,55,8},more{656,150,47,8};
    rows={{3,united(title,name),L"魔法少女\n鹿目まどか",{},{title,name}}};
    rows[0].ruby={second,first,more};
    splitResultLabels(frame,frame.rect(),rows);
    check(rows.size()==2 && rows[0].ruby==std::vector{first,more} && rows[1].ruby==std::vector{second},
          "roster readings follow the nearest baseline without loss or duplication");
}
void bannerParagraph(){
    Frame frame(1920,1080);
    std::ranges::fill(frame.data,0xff404040u);
    for(int x:{86,108})for(int y:{929,949,969})frame.data[size_t(y)*frame.w+x]=0xffffffffu;
    for(int y=1030;y<1060;++y)std::fill_n(frame.data.begin()+y*frame.w+1080,24,0xffffffffu);
    check(gachaMenu(frame,frame.rect()),"banner HUD fixture");
    Blocks rows{{3,{1100,295,280,26},L"魔法少女",{}},
                {3,{1100,330,210,26},L"𠮷野へ",{}},
                {3,{1100,365,280,26},L"明日の世界",{}}};
    arrangeUi(frame,frame.rect(),rows);
    check(rows.size()==1 && rows[0].ja==L"魔法少女𠮷野へ\n明日の世界" && rows[0].lines.size()==3,
          "three-scalar banner continuation and longer paragraph break");
}
void resizeHistory(){
    Capture f;
    MobileEngine engine;
    engine.ingestFrame(f.view,f.t);
    auto id=engine.ingestFrame(f.view,f.t+250ms).ticket;
    std::array<MobileBox,1> lines{{{"魔法少女です。",{230,442,300,24}}}};
    engine.ingestOcr(id,lines);
    engine.complete(id,std::array{std::string("마법소녀예요.")});
    std::vector<uint8_t> black(640*360*4);
    FrameView resized{black,640,360,640*4};
    auto cut=engine.ingestFrame(resized,f.t+300ms);
    check(cut.scene==SceneKind::Transition && cut.clear,"resize then transition clears captions");
    check(!engine.ingestFrame(resized,f.t+400ms).clear,"clear consumed once");
    engine.configure({});
    engine.ingestFrame(f.view,f.t+500ms);
    id=engine.ingestFrame(f.view,f.t+800ms).ticket;
    lines[0].text="次の台詞。";
    auto next=engine.ingestOcr(id,lines);
    check(next.requests.size()==1 && next.requests[0].context.size()==1,"capture reset keeps context");
    engine.resetHistory();
    rejects([&]{engine.complete(id,{});},"explicit history reset cancels ticket");
    engine.ingestFrame(f.view,f.t+1s);
    id=engine.ingestFrame(f.view,f.t+1300ms).ticket;
    check(engine.ingestOcr(id,lines).requests.at(0).context.empty(),"explicit context reset");
}
void uiGeometry(){
    Capture f;
    MobileEngine engine({DisplayMode::InPlace});
    engine.ingestFrame(f.view,f.t);
    auto id=engine.ingestFrame(f.view,f.t+150ms).ticket;
    std::array<MobileBox,1> combined{{{"条件パーティ12345",{550,420,185,18}}}};
    auto out=engine.ingestOcr(id,combined);
    check(out.captions.size()==2 && out.captions[0].text.source=="条件" && out.captions[1].text.source=="パーティ" &&
          out.captions[0].erase.right()<out.captions[1].erase.x && out.captions[1].erase.right()<700,
          "split requirement preserves sword and numeric value");
    engine.configure({DisplayMode::InPlace});
    engine.ingestFrame(f.view,f.t+1s);
    id=engine.ingestFrame(f.view,f.t+1150ms).ticket;
    std::array<MobileBox,4> rows{{{"まほう",{325,157,60,10}},{"魔法少女",{300,170,150,26}},
                                  {"しょうじょ",{315,197,70,8}},{"少女時代",{300,208,150,26}}}};
    auto batch=engine.ingestOcr(id,rows);
    check(batch.requests.size()==1,"ruby grouping produces one paragraph");
    out=engine.complete(id,std::array{std::string("번역")});
    check(out.captions.size()==1 && out.captions.front().ruby.size()==2,"grouping retains both readings");
    auto& caption=out.captions.front();
    for(Rect r:caption.ruby)
        check(united(caption.erase,r)==caption.erase,"dirty bounds enclose detached UI ruby");
}
void story(){
    Capture f;
    MobileEngine engine;
    engine.loadGlossary("鹿目まどか => 마도카\n魔法 => 마법");
    rejects([&]{engine.loadGlossary(std::string_view("a\0b",3));},"invalid glossary");
    check(!engine.ingestFrame(f.view,f.t).needsOcr(),"initial story debounce");
    auto id=engine.ingestFrame(f.view,f.t+250ms).ticket;
    check(id!=0 && !engine.ingestFrame(f.view,f.t+300ms).needsOcr(),"stable and in flight");
    std::array<MobileBox,2> boxes{{{"鹿目まどか",{411,399,138,22}},{"魔法少女です。",{.28,.82,.44,.05},.99f,true}}};
    auto batch=engine.ingestOcr(id,boxes);
    check(batch.requests.size()==1 && batch.requests[0].input=="鹿目まどか：魔法少女です。" &&
          batch.requests[0].dialogue && batch.requests[0].terms.size()==2,"speaker and prompt");
    rejects([&]{engine.complete(id,{});},"incomplete reply");
    rejects([&]{engine.complete(id,std::array{std::string("\xff")});},"invalid reply");
    auto result=engine.complete(id,std::array{std::string("마도카：마법소녀예요.")});
    check(result.replace && result.captions.size()==2 && result.captions[1].text.target=="마법소녀예요." &&
          !result.captions[1].erase.w && result.captions[1].placement.bottom()<425,"subtitle and speaker stripping");
    check(!engine.ingestFrame(f.view,f.t+500ms).needsOcr(),"story deduplication");
    f.change();
    check(!engine.ingestFrame(f.view,f.t+600ms).needsOcr(),"changed frame debounce");
    id=engine.ingestFrame(f.view,f.t+900ms).ticket;
    check(id!=0,"changed story ready");
    boxes[1].text="また明日。";
    batch=engine.ingestOcr(id,boxes);
    check(batch.requests.size()==1 && batch.requests[0].context.size()==1,"story history");
    engine.cancel(id);
    rejects([&]{engine.complete(id,{});},"stale translation");
    engine.ingestFrame(f.view,f.t+1s);
    id=engine.ingestFrame(f.view,f.t+1300ms).ticket;
    MobileBox centered{"遠い記憶",{350,250,260,28}};
    auto narrationBatch=engine.ingestOcr(id,std::span(&centered,1));
    check(narrationBatch.requests.size()==1 && narrationBatch.requests[0].input==centered.text,"narration");
}
void cancellation(){
    Capture f;
    MobileEngine engine;
    engine.ingestFrame(f.view,f.t);
    auto id=engine.ingestFrame(f.view,f.t+250ms).ticket;
    std::array<MobileBox,1> boxes{{{"「魔法少女",{250,443,280,25}}}};
    auto incomplete=engine.ingestOcr(id,boxes);
    check(!incomplete.replace && incomplete.requests.empty(),"incomplete quote held");
    check(!engine.ingestFrame(f.view,f.t+300ms).needsOcr(),"quote retry interval");
    auto retry=engine.ingestFrame(f.view,f.t+550ms);
    check(retry.needsOcr() && retry.ticket!=id,"quote retry");
    boxes[0].text="「魔法少女」";
    auto request=engine.ingestOcr(retry.ticket,boxes);
    check(request.requests.size()==1,"completed quote");
    f.change();
    check(engine.ingestFrame(f.view,f.t+650ms).clear,"clear on next line");
    rejects([&]{engine.complete(retry.ticket,std::array{std::string("마법소녀")});},"late server response");
    auto next=engine.ingestFrame(f.view,f.t+950ms);
    check(next.needsOcr() && engine.ingestOcr(next.ticket,boxes).requests.size()==1,"discarded reply never cached");
}
void overlay(){
    Capture f;
    MobileOptions options{DisplayMode::InPlace,{20,10,20,10}};
    MobileEngine engine(options);
    engine.loadGlossary("クエスト => 퀘스트");
    auto start=engine.ingestFrame(f.view,f.t);
    check(!start.needsOcr() && start.viewport==Rect{20,10,920,520},"overlay insets");
    auto id=engine.ingestFrame(f.view,f.t+150ms).ticket;
    check(id!=0,"stable overlay");
    MobileBox invalid{"無効",{0,0,NAN,22}};
    rejects([&]{engine.ingestOcr(id,std::span(&invalid,1));},"invalid coordinates");
    std::array<MobileBox,4> boxes{{{"クエスト",{160,180,130,28}},{"魔法少女",{470,180,140,28}},
                                  {"魔法少女",{470,310,140,28}},{"低信頼",{200,320,120,28},.1f}}};
    auto batch=engine.ingestOcr(id,boxes);
    check(batch.requests.size()==1 && batch.requests[0].input=="魔法少女","UI dedup and confidence");
    auto done=engine.complete(id,std::array{std::string("마법\"소녀\n")});
    check(done.captions.size()==3 && done.captions[0].text.target=="퀘스트" &&
          done.captions[1].erase.w>=140 && done.captions[1].placement.w==140,"in-place geometry");
    check(done.json().contains("마법\\\"소녀"),"JSON escaping");
    engine.configure(options);
    engine.ingestFrame(f.view,f.t+1s);
    id=engine.ingestFrame(f.view,f.t+1200ms).ticket;
    auto cached=engine.ingestOcr(id,boxes);
    check(cached.requests.empty() && cached.replace && cached.captions.size()==3,"cache hit");
    engine.loadGlossary("魔法少女 => 다른 번역");
    rejects([&]{engine.ingestOcr(id,boxes);},"obsolete ticket");
    engine.ingestFrame(f.view,f.t+2s);
    id=engine.ingestFrame(f.view,f.t+2200ms).ticket;
    std::atomic_int accepted{};
    auto race=[&]{
        try{
            auto out=engine.ingestOcr(id,std::span(boxes).subspan(1,1));
            if(out.captions.size()==1 && out.captions[0].text.target=="다른 번역")++accepted;
        }catch(const std::runtime_error&){}
    };
    std::thread a(race),b(race);a.join();b.join();
    check(accepted==1,"one consumer per ticket");
}
}
int main(){
    try{
        unicode();images();routing();endpoints();story();cancellation();overlay();
        scalarRules();budgets();smallLabelChanges();centeredRace();resizeHistory();uiGeometry();
        lowerAfterNarration();insetProbes();splitRuby();bannerParagraph();
        std::printf("madodra_portable_tests (wchar_t=%zu): %d passed, 0 failed, 0 skipped\n",sizeof(wchar_t),passed);
        return 0;
    }catch(const std::exception& e){
        std::fprintf(stderr,"FAIL after %d checks: %s\n",passed,e.what());
        return 1;
    }
}
