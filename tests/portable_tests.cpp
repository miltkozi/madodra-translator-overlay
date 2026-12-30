#include "portable/mobile_engine.h"
#include "erase.h"
#include "japanese_char.h"
#include "scan_state.h"
#include "ui_ocr.h"
#include "translation_plan.h"
#include <cstdio>
#include <thread>
#include <fstream>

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
void autoRoute(){
    Capture story,menu;
    auto paint=[](Capture& f,Rect r,uint8_t level){
        for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
            std::fill_n(f.data.data()+size_t(y*960+x)*4,3,level);
    };
    for(int x:{645,902,1137,1360})paint(story,{x/2,515,13,16},245);
    // Scaled S23 streaming-settings panel. The close icon is outside the viewport.
    paint(menu,{0,0,960,540},20);
    paint(menu,{131,61,698,418},44);
    paint(menu,{260,408,205,45},176);
    paint(menu,{495,408,205,45},190);
    check(SceneRouter::anchors(menu.view.copy(),{0,0,960,540})==SceneKind::MenuPopup,"paired modal anchors");
    MobileEngine only;
    auto t=story.t;
    only.ingestFrame(menu.view,t);
    check(!only.ingestFrame(menu.view,t+1500ms).needsOcr(),"story ignores modal footer");

    MobileEngine engine({DisplayMode::AutoRoute});
    engine.loadGlossary("鹿目まどか => 마도카");
    auto first=engine.ingestFrame(story.view,t);
    check(first.scene==SceneKind::Story && !first.ui && !first.ticket,"auto story route");
    auto spoken=engine.ingestFrame(story.view,t+300ms);
    const MobileBox lines[]={{"鹿目まどか",{411,399,138,22}},{"魔法少女です。",{269,443,422,27}}};
    auto req=engine.ingestOcr(spoken.ticket,lines);
    check(req.requests.size()==1 && req.requests.front().dialogue &&
          req.requests.front().input=="鹿目まどか：魔法少女です。","auto speaker dialogue");
    engine.complete(spoken.ticket,std::array{std::string("마도카：마법소녀예요.")});
    auto popup=engine.ingestFrame(menu.view,t+500ms);
    check(popup.scene==SceneKind::MenuPopup && popup.ui && popup.clear && !popup.ticket,"auto enters UI");
    auto ui=engine.ingestFrame(menu.view,t+900ms);
    const MobileBox modalRows[]={{"動画配信 設定",{426,82,108,14}},{"全楽曲",{415,290,55,16}},
                              {"キャンセル",{314,422,97,16}}};
    req=engine.ingestOcr(ui.ticket,modalRows);
    check(req.requests.size()>=2 &&
          std::ranges::all_of(req.requests,[](auto& q){return !q.dialogue && q.context.empty();}) &&
          std::ranges::any_of(req.requests,[](auto& q){return q.input=="キャンセル";}),"auto modal uses UI labels only");
    engine.complete(ui.ticket,std::vector<std::string>(req.requests.size(),"번역"));
    for(int i=1;i<=6;++i){
        auto stable=engine.ingestFrame(menu.view,t+900ms+i*300ms);
        check(!stable.clear && !stable.ticket,"no repeat OCR on stationary menu");
    }
    auto back=engine.ingestFrame(story.view,t+3s);
    check(back.clear && !back.ui && !back.ticket,"auto returns to story");
    auto next=engine.ingestFrame(story.view,t+3300ms);
    const MobileBox center[]={{"遠い記憶",{350,250,260,28}}};
    auto narration=engine.ingestOcr(next.ticket,center);
    check(narration.requests.size()==1 && narration.requests[0].dialogue &&
          narration.requests[0].context.size()==1,"auto narration retains dialogue history");
    auto cut=engine.ingestFrame(menu.view,t+3500ms);
    check(cut.clear && cut.ui,"switch cancels narration");
    rejects([&]{engine.complete(next.ticket,{});},"stale reply after route switch");
    auto pending=engine.ingestFrame(menu.view,t+3900ms);
    paint(menu,{0,0,960,540},0);
    auto paused=engine.ingestFrame(menu.view,t+4s);
    check(paused.scene==SceneKind::Transition && paused.clear && !paused.ticket,"auto pauses on transition");
    rejects([&]{engine.ingestOcr(pending.ticket,modalRows);},"stale UI after transition");
    check(!engine.ingestFrame(menu.view,t+5s).needsOcr(),"no OCR during transition");
}
// Optional replay of 1158x540 RGBA frames 008,016,038. The default run
// synthesizes the same geometry without bundling gameplay assets.
void gameplay(const char* raw){
    std::vector<uint8_t> data(1158*540*4);
    for(size_t i=3;i<data.size();i+=4)data[i]=255;
    FrameView frame{data,1158,540,1158*4};
    auto paint=[&](Rect r,uint8_t level){
        for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
            std::fill_n(data.data()+size_t(y*1158+x)*4,3,level);
    };
    auto t=Clock::now();
    MobileOptions opts{DisplayMode::AutoRoute,{47,0,47,0},16./9};
    std::ifstream in;
    auto read=[&]{
        check(bool(in.read(reinterpret_cast<char*>(data.data()),std::streamsize(data.size()))),"short gameplay replay");
    };
    if(raw){
        in.open(raw,std::ios::binary);
        read();
        MobileEngine modal(opts);
        check(modal.ingestFrame(frame,t).ui,"008 update stays UI");
        read();
    }else{
        paint({0,72,1158,396},90);
        for(int x=370;x<780;x+=8)paint({x,495,4,18},198);
    }
    MobileEngine movie(opts);
    movie.loadGlossary("ほむら => 호무라");
    auto start=movie.ingestFrame(frame,t);
    check(start.scene==SceneKind::Story && !start.ui,"016 opening routed as story");
    paint({0,110,1158,320},172);
    auto line=movie.ingestFrame(frame,t+180ms);
    check(line.ticket && line.ocrRegion.y>=469 && line.ocrRegion.bottom()>=514,"016 bottom OCR crop");
    const MobileBox subtitle[]={{"きっと、ほむらちゃんはひとりで戦ってて…！",{370,495,411,18}}};
    auto req=movie.ingestOcr(line.ticket,subtitle);
    check(req.requests.size()==1 && req.requests[0].dialogue && req.requests[0].input==subtitle[0].text &&
          !req.requests[0].terms.empty(),"016 cinema dialogue and glossary");
    paint({0,110,1158,320},40);
    auto moving=movie.ingestFrame(frame,t+340ms);
    check(!moving.clear && !moving.ticket,"moving picture preserves pending line");
    auto translated=movie.complete(line.ticket,std::array{std::string("분명 호무라가 혼자 싸우고 있어…!")});
    check(translated.captions.size()==1 && translated.captions.front().placement.y>=469,"016 in-place subtitle");
    paint({0,480,1158,60},0);
    for(int x=520;x<632;x+=7)paint({x,495,4,18},200);
    check(movie.ingestFrame(frame,t+520ms).clear,"new letterbox text clears old line");
    auto next=movie.ingestFrame(frame,t+720ms);
    const MobileBox second[]={{"急がないと…",{520,495,112,18}}};
    auto follow=movie.ingestOcr(next.ticket,second);
    check(follow.requests.size()==1 && follow.requests[0].context.size()==1,"cinema context retained");
    if(raw)read();
    else{
        paint({0,0,1158,540},118);
        for(int y=415;y<515;y+=20)paint({0,y,1158,6},248);
        paint({0,515,1158,25},245);
    }
    MobileEngine stairs(opts);
    check(guideLayout(frame.copy(),{99,0,960,540})!=GuideLayout::Home,"038 stairs are not keycaps");
    stairs.ingestFrame(frame,t);
    auto still=stairs.ingestFrame(frame,t+500ms);
    check(still.ui && still.ticket,"038 stable UI ticket");
    auto empty=stairs.ingestOcr(still.ticket,{});
    check(empty.captions.empty() && empty.requests.empty(),"038 no phantom Home slots");
    if(raw)std::puts("008 UI, 016 Story subtitle + context, 038 zero labels");
    MobileEngine walking(opts);
    for(int i=0;i<12;++i){
        paint({0,0,1158,540},i%2?60:164);
        check(!walking.ingestFrame(frame,t+i*250ms).ticket,"walking suppresses UI OCR beyond starvation cap");
    }
    check(!walking.ingestFrame(frame,t+3149ms).ticket && walking.ingestFrame(frame,t+3150ms).ticket,
          "UI resumes after 400ms stable");
    for(int row:{20,30}){
        MobileEngine scrolling(opts);
        const auto interval=row==30?200ms:250ms;
        for(int i=0;i<12;++i){
            for(int y=150;y<390;y+=row)paint({360,y,440,row},(i+y/row)%2?60:164);
            auto tick=scrolling.ingestFrame(frame,t+i*interval);
            check(tick.ui && !tick.ticket,"central list scroll with stationary margins");
        }
        const auto stopped=t+11*interval;
        check(!scrolling.ingestFrame(frame,stopped+399ms).ticket && scrolling.ingestFrame(frame,stopped+400ms).ticket,
              "localized scrolling needs a full settle window");
    }
    MobileEngine exchange(opts);
    paint({0,0,1158,540},64);
    // An animated portrait changes 12 x 6 hash cells on the left. The
    // labels and product grid on the right remain in exactly the same place.
    for(int x=700;x<910;x+=10)paint({x,220,4,20},225);
    for(int i=0;i<=2;++i){
        paint({179,135,120,135},i%2?210:75);
        auto tick=exchange.ingestFrame(frame,t+i*200ms);
        check(tick.ui && tick.needsOcr()==(i==2),"animated menu settles after 400ms");
    }
}
void movieRegressions(){
    Capture c;
    auto paint=[&](Rect r,uint8_t level){
        for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
            std::fill_n(c.data.data()+size_t(y*960+x)*4,3,level);
    };
    Rect v{0,0,960,540};
    {
        // Two upper seam hits and otherwise black BI_RGB pixels used to
        // activate the mobile exception on ordinary desktop captures.
        Frame desktop(v.w,v.h);
        for(int y=130;y<468;++y)std::fill_n(desktop.data.data()+y*v.w,v.w,0x00606060u);
        for(int x:{12,36})desktop.data[82*v.w+x]=0x00606060u;
        check(!letterboxMovie(desktop,v),"zero high byte is not a desktop mask");
        for(auto& pixel:desktop.data)pixel|=0xff000000u;
        check(!letterboxMovie(desktop,v),"opaque desktop black matches BI_RGB behavior");
        desktop.hybridSubtitleMask={80,54,800,75};
        check(letterboxMovie(desktop,v),"explicit mask admits supplemental picture evidence");
        std::fill_n(desktop.data.data()+130*v.w,180*v.w,0xff000000u);
        check(!letterboxMovie(desktop,v),"declared mask alone cannot establish a movie");
        rejects([&]{MobileEngine live({DisplayMode::AutoRoute,{},0,4,desktop.hybridSubtitleMask});},
                "live and hybrid capture metadata cannot mix");
        MobileEngine badMask({DisplayMode::StorySubtitle,{},0,4,{900,0,100,50}});
        rejects([&]{badMask.ingestFrame(c.view);},"hybrid rectangle outside source");
    }
    for(bool home:{true,false}){
        paint(v,0);
        paint({0,72,960,396},90);
        auto cap=[&](int x){paint({x/2,515,13,16},245);};
        if(home){for(int x:{395,650,842,1059,1687})cap(x);}
        else{for(int x:{957,1237,1400,1611,1745,420})cap(x);}
        auto f=c.view.copy();
        check(letterboxMovie(f,v) && SceneRouter::anchors(f,v)==(home?SceneKind::MenuPopup:SceneKind::BattleCommand),
              "confirmed HUD wins over movie seams");
    }
    paint(v,0);
    const auto empty=c.view.copy().narrationHash(v);
    for(int x=400;x<560;x+=4)paint({x,495,2,18},130);
    auto fade=c.view.copy();
    check(!transition(fade,v) && SceneRouter::anchors(fade,v)==SceneKind::Story,
          "desktop transition and story agree during subtitle fade");
    check(fade.narrationHash(v)==empty && fade.hash(v,true,true,true,false,true)!=empty,
          "neutral letterbox strokes do not enter narration");
    MobileEngine engine({DisplayMode::AutoRoute});
    paint(v,95);
    for(int i=0;i<2;++i){
        auto now=c.t+i*1s;
        paint({340,468,280,40},32);
        int width=i?224:120;
        for(int x=480-width/2;x<480+width/2;x+=5)paint({x,479,2,18},i?135:116);
        auto change=engine.ingestFrame(c.view,now);
        check(change.subtitlePill && change.clear && !change.ticket,"dim pill replaces prior subtitle");
        auto due=engine.ingestFrame(c.view,now+160ms);
        const MobileBox line[]={{i?"次の字幕です":"はっ…",{480.-width/2,479,double(width),18}}};
        check(due.ticket && engine.ingestOcr(due.ticket,line).requests.size()==1,"dim subtitle settled once");
        auto result=engine.complete(due.ticket,std::array{std::string("번역")});
        check(result.captions.size()==1 && result.captions[0].placement==result.captions[0].erase,
              "dim movie replacement rectangle");
        paint({0,0,960,468},255);
        auto flash=c.view.copy();
        check(flash.whiteout(v) && mobileSubtitlePill(flash,v).w && !transition(flash,v),
              "measured dark pill survives whiteout");
        auto held=engine.ingestFrame(c.view,now+320ms);
        check(held.scene==SceneKind::Story && held.subtitlePill && !held.clear && !held.ticket,
              "bright flash preserves translated dim reaction");
        paint({0,0,960,468},95);
    }
}
// --opening takes f_010..017 concatenated as RGBA at each capture size.
// The recorded f_015 is the left edge of the next sentence ("きっと").
// Exercise the additional short reaction separately on synthetic ink.
void opening(int h,const char* raw=nullptr){
    const int w=h==720?1544:1158,side=h==720?63:47;
    MobileOptions options{DisplayMode::AutoRoute,{side,0,side,0},16./9};
    MobileEngine engine(options);
    const Rect v=viewport(w,h,options.insets,options.aspect);
    const auto band=letterboxBand.pixels(v);
    std::vector<uint8_t> rgba(size_t(w)*h*4);
    FrameView frame{rgba,w,h,size_t(w)*4};
    std::ifstream in;
    if(raw)in.open(raw,std::ios::binary);
    const char* text[]{"はっ、はっ、はっ…","急がないと…",raw?"きっと":"ずっと…",
                       "きっと、ほむらちゃんはひとりで戦ってる…！"};
    const Rect boxes[]{{492,496,175,16},{520,495,117,18},raw?Rect{371,495,55,17}:Rect{542,495,74,17},
                       {371,495,409,18}};
    auto scale=[&](int n){return scaledInt(n,h,540);};
    auto now=Clock::now();
    Signature before{};
    for(int i=10;i<=17;++i){
        const bool spoken=i>=13 && i<=16;
        auto rect=spoken?boxes[i-13]:Rect{};
        Rect r{scale(rect.x),scale(rect.y),scale(rect.w),scale(rect.h)};
        if(raw){
            check(bool(in.read(reinterpret_cast<char*>(rgba.data()),std::streamsize(rgba.size()))),"short opening replay");
        }else{
            for(int y=0;y<h;++y)for(int x=0;x<w;++x){
                auto p=rgba.data()+size_t(y*w+x)*4;
                p[0]=p[1]=p[2]=i>10 && y>=scale(72) && y<scale(468)?uint8_t(i*10):0;
                p[3]=255;
                if(x>=r.x && x<r.right() && y>=r.y && y<r.bottom() && (x-r.x)%5<2){
                    // Low saturation, below the normal outlined dialogue threshold.
                    p[0]=160;p[1]=130;p[2]=145;
                }
            }
        }
        auto f=frame.copy();
        check(letterboxMovie(f,v)==(i!=10),"opening fade and gutters");
        auto sig=storyHashes(f,v,storyLayout({},f,v));
        if(i>=13)check(different(before,sig,true,false),"opening subtitle ink change");
        before=sig;
        if(i==16){
            // The 100 ms subtitle cap has already elapsed at the next
            // mobile poll. A growing sentence must still wait to settle.
            auto partial=rgba;
            for(int y=r.y;y<r.bottom();++y)
                std::fill_n(partial.data()+size_t(y*w+r.x+r.w/2)*4,size_t(r.w/2)*4,uint8_t{0});
            auto first=engine.ingestFrame({partial,w,h,size_t(w)*4},now-160ms);
            check(first.clear && !first.ticket && first.ocrRegion==band,"movie growth begins");
        }
        auto start=engine.ingestFrame(frame,now);
        check(start.viewport==v && !start.ui && !start.ticket &&
              start.scene==(i==10?SceneKind::Transition:SceneKind::Story),"opening route before settle");
        auto due=engine.ingestFrame(frame,now+160ms);
        check(due.needsOcr()==spoken && (!spoken || due.ocrRegion==band),"one settled ticket for visible ink");
        if(spoken){
            const auto* line=text[i-13];
            Block candidate{1,r,utf8ToStr(line),{},{r}};
            check(subtitleCandidate(f,v,candidate),"pink subtitle candidate");
            if(i==15){
                candidate.ja=L"はっ…";
                check(subtitleCandidate(f,v,candidate),"three-scalar reaction on black");
                auto hybridReplay=[&](int width,int inset){
                    // Center the original picture without resampling it. The
                    // subtitle mask uses the physical left inset, while the
                    // game viewport uses symmetric insets on wide displays.
                    const int dx=(width-w)/2;
                    std::vector<uint8_t> masked(size_t(width)*h*4);
                    for(int y=0;y<h;++y)
                        std::copy_n(rgba.data()+size_t(y*w)*4,w*4,masked.data()+size_t(y*width+dx)*4);
                    Rect mask{inset+(width-inset)/12,h/10,(width-inset)*5/6,h*14/100};
                    for(int y=mask.y;y<mask.bottom();++y)
                        std::fill_n(masked.data()+size_t(y*width+mask.x)*4,size_t(mask.w)*4,uint8_t{0});
                    FrameView hybrid{masked,width,h,size_t(width)*4};
                    MobileEngine fallback({DisplayMode::StorySubtitle,{inset,0,inset,0},16./9,4,mask});
                    auto routed=fallback.ingestFrame(hybrid,now);
                    Rect expected=band;
                    expected.x+=dx;
                    check(routed.scene==SceneKind::Story && routed.ocrRegion==expected && !routed.ui,
                          "hybrid masked opening 015 keeps movie crop");
                    auto ticket=fallback.ingestFrame(hybrid,now+160ms).ticket;
                    const MobileBox reaction[]={{line,{double(r.x+dx),double(r.y),double(r.w),double(r.h)}}};
                    check(ticket && fallback.ingestOcr(ticket,reaction).requests.size()==1,
                          "hybrid masked opening 015 recognizes the partial subtitle");
                };
                hybridReplay(w,side);
                if(h==720){
                    hybridReplay(1544,0);
                    hybridReplay(1600,63);
                }
            }
            auto submit=[&](std::string value,Rect box,float confidence){
                MobileEngine probe(options);
                probe.ingestFrame(frame,now);
                auto id=probe.ingestFrame(frame,now+160ms).ticket;
                const MobileBox detection[]{{
                    std::move(value),{double(box.x),double(box.y),double(box.w),double(box.h)},confidence}};
                return probe.ingestOcr(id,detection);
            };
            auto tight=r;
            tight.h=h/60-1;
            tight.y+=(r.h-tight.h)/2;
            check(submit(line,r,.25f).requests.size()==1,"ML Kit weak letterbox ink");
            check(submit(line,tight,.48f).requests.size()==1,"ML Kit tight letterbox ink");
            check(submit(line,{r.x,band.y,r.w,band.h},.91f).requests.size()==1,"ML Kit padded letterbox ink");
            check(submit("noise",r,.96f).requests.empty(),"Latin movie noise");
            check(submit(line,{r.x,band.y,r.w,h/60},.4f).requests.empty(),"weak line outside strokes");
            check(submit(line,{r.x,r.y,r.w,2},.38f).requests.empty(),"degenerate movie box");
            if(i==15)check(submit("はっ…",r,.35f).requests.size()==1,"weak short reaction with ink");
            auto held=engine.ingestFrame(frame,now+320ms);
            check(!held.ticket && !held.clear,"retain slow OCR");
            const MobileBox rows[]={{line,{double(r.x),double(r.y),double(r.w),double(r.h)}}};
            auto batch=engine.ingestOcr(due.ticket,rows);
            check(batch.requests.size()==1 && batch.requests.front().input==line &&
                  batch.requests.front().dialogue,"opening selectStory and translation");
            auto waiting=engine.ingestFrame(frame,now+480ms);
            check(!waiting.clear && !waiting.ticket,"retain pending movie translation");
            auto done=engine.complete(due.ticket,std::array{std::string("번역")});
            check(done.replace && done.captions.size()==1 && done.captions.front().lines==std::vector{r} &&
                  done.captions.front().placement==r && done.captions.front().erase==r,"opening in-place lines");
        }
        check(!engine.ingestFrame(frame,now+640ms).ticket,"no duplicate movie OCR");
        now+=2s;
    }
}
// --play2 accepts all 90 extracted frames, including the already translated
// f_064. The default run recreates the measured line widths without assets.
void fullHeightMovie(int h,const char* raw=nullptr){
    const int w=h==720?1544:1158,side=h==720?63:47;
    MobileOptions options{DisplayMode::AutoRoute,{side,0,side,0},16./9};
    const Rect v=viewport(w,h,options.insets,options.aspect);
    std::vector<uint8_t> rgba(size_t(w)*h*4,255);
    FrameView frame{rgba,w,h,size_t(w)*4};
    std::ifstream in;
    if(raw)in.open(raw,std::ios::binary);
    auto paint=[&](Rect r,uint8_t level){
        for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
            std::fill_n(rgba.data()+size_t(y*w+x)*4,3,level);
    };
    const int widths[]{75,96,232,248,191,183,175,310,310,272,192};
    const char* text[]{"ひどい…","仕方ないよ","彼女１人では荷が重すぎた","でも、彼女も覚悟の上だろう",
        "그 욕심… 너무해!","こんなのってないよ！","諦めたらそれまでだ","でも、キミなら運命を変えられる…",
        "でも、キミなら運命を変えられる…","避けようのない滅びも、嘆きも","全てキミが覆せばいい"};
    auto scale=[&](int n){return scaledInt(n,h,540);};
    const auto now=Clock::now();
    for(int i=1;i<=90;++i){
        const int index=i>=16 && i<=19?i-16:i>=64 && i<=70?i-60:-1;
        if(raw){
            check(bool(in.read(reinterpret_cast<char*>(rgba.data()),std::streamsize(rgba.size()))),"short play2 replay");
        }else{
            if(index<0 && i!=30 && i!=53 && i!=85)continue;
            paint({0,0,w,h},i==30?255:32);
            if(index>=0){
                const int width=scale(widths[index]),x0=(w-width)/2;
                paint({0,0,w,h},95);
                paint({x0-scale(15),scale(469),width+scale(30),scale(39)},32);
                for(int x=x0;x<x0+width;x+=scale(5))
                    paint({x,scale(479),scale(2),scale(18)},i==16 || i==65?186:245);
            }else if(i==53){
                paint({0,0,w,h},0);
                paint({w/2,scale(440),scale(5),scale(100)},255);
            }else if(i==85){
                paint({w/2-scale(100),scale(479),scale(200),scale(18)},235);
            }
        }
        auto f=frame.copy();
        const auto pill=mobileSubtitlePill(f,v);
        MobileEngine engine(options);
        const auto first=engine.ingestFrame(frame,now);
        if(index<0){
            check(!pill.w && !first.ocrRegion.w,"play2 battle, flash and download have no movie crop");
            continue;
        }
        check(pill.w && first.scene==SceneKind::Story && first.subtitlePill && !first.ui &&
              first.ocrRegion==pill && !first.ticket && !letterboxMovie(f,v),"play2 full-height movie route");
        check(pill.y<=scale(478) && pill.bottom()>=scale(497) && pill.w<scale(widths[index]+40),
              "play2 crop encloses glyphs without flanking video");
        paint({0,0,w,scale(440)},177);
        auto due=engine.ingestFrame(frame,now+160ms);
        check(due.ticket && !due.clear && due.subtitlePill,"play2 one settled ticket");
        const int pad=h/60;
        const MobileBox line[]={{text[index],{double(pill.x+pad),double(scale(479)),
            double(pill.w-2*pad),double(scale(18))},.38f}};
        auto batch=engine.ingestOcr(due.ticket,line);
        if(i==64){
            check(batch.requests.empty(),"play2 baked-in Korean is not Japanese");
            continue;
        }
        check(batch.requests.size()==1 && batch.requests[0].dialogue,"play2 weak Japanese on measured ink");
        paint({v.x,pill.y,v.w/4,pill.h},249);
        paint({v.right()-v.w/4,pill.y,v.w/4,pill.h},249);
        auto pending=engine.ingestFrame(frame,now+480ms);
        check(!pending.ticket && !pending.clear,"play2 flank motion preserves translation");
        auto done=engine.complete(due.ticket,std::array{std::string("번역")});
        check(done.replace && done.captions.size()==1 && inside(done.captions[0].placement,pill),
              "play2 publication covers movie line");
        check(!engine.ingestFrame(frame,now+640ms).clear,"play2 steady caption");
        paint({0,0,w,h},95);
        auto gap=engine.ingestFrame(frame,now+800ms);
        check(gap.clear && !gap.ui && !gap.ticket && gap.scene==SceneKind::Story,"play2 line disappears");
        gap=engine.ingestFrame(frame,now+1760ms);
        check(!gap.clear && !gap.ui && !gap.ticket,"play2 blank beat suppresses UI");
        check(engine.ingestFrame(frame,now+2200ms).ui,"play2 hold expires");
    }
}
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
    {
        Capture f;
        MobileEngine engine({DisplayMode::AutoRoute});
        engine.ingestFrame(f.view,f.t);
        auto id=engine.ingestFrame(f.view,f.t+400ms).ticket;
        check(id && engine.ingestOcr(id,{}).replace,"stationary UI baseline published");
        // One previously empty menu tile gains a small, stationary hover card.
        for(int y=164;y<274;++y)for(int x=172;x<325;++x)
            if(((x-172)/13+(y-164)/9)%2)std::fill_n(&f.data[(y*960+x)*4],3,uint8_t(210));
        check(!engine.ingestFrame(f.view,f.t+700ms).clear,"single popup observation pending");
        check(engine.ingestFrame(f.view,f.t+1s).clear,"retained popup observation confirms arrival");
        check(engine.ingestFrame(f.view,f.t+1400ms).needsOcr(),"popup ticket after settle");
    }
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
int main(int argc,char** argv){
    try{
        const std::string_view option=argc>1?argv[1]:"";
        const bool pair=option=="--opening" || option=="--play2";
        auto file=[](std::string_view arg){return !arg.empty() && !arg.starts_with("-");};
        if(!(argc==1 || (argc==2 && file(option)) ||
             (argc==4 && pair && file(argv[2]) && file(argv[3])))){
            std::fprintf(stderr,"Usage: madodra_portable_tests [gameplay.rgba | "
                                "--opening 540.rgba 720.rgba | --play2 540.rgba 720.rgba]\n");
            return 2;
        }
        unicode();images();routing();endpoints();story();cancellation();overlay();autoRoute();
        gameplay(nullptr);movieRegressions();
        if(argc==2)gameplay(argv[1]);
        opening(540);opening(720);
        fullHeightMovie(540);fullHeightMovie(720);
        if(option=="--play2"){
            fullHeightMovie(540,argv[2]);fullHeightMovie(720,argv[3]);
        }
        if(option=="--opening"){
            opening(540,argv[2]);opening(720,argv[3]);
        }
        scalarRules();budgets();smallLabelChanges();centeredRace();resizeHistory();uiGeometry();
        lowerAfterNarration();insetProbes();splitRuby();bannerParagraph();
        std::printf("madodra_portable_tests (wchar_t=%zu): %d passed, 0 failed, 0 skipped\n",sizeof(wchar_t),passed);
        return 0;
    }catch(const std::exception& e){
        std::fprintf(stderr,"FAIL after %d checks: %s\n",passed,e.what());
        return 1;
    }
}
