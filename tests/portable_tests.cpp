#include "portable/mobile_engine.h"
#include "portable/protocol_json.h"
#include "portable/simd.h"
#include "frame_observations.h"
#include "erase.h"
#include "japanese_char.h"
#include "scan_state.h"
#include "scan_samples.h"
#include "ui_ocr.h"
#include "ui_text_detail.h"
#include "translation_plan.h"
#include <cstdio>
#include <cstdlib>
#include <new>
#include <thread>
#include <fstream>
#include <sstream>
#include "reviewedGlossary.h"
#include "glossaryCases.h"

// Fault injection is local to this test executable and the calling thread.
// Run the public commit API with each successive allocation failing once.
namespace { thread_local int failAllocationAfter=-1; }
void* operator new(std::size_t size){
    if(failAllocationAfter>=0 && failAllocationAfter--==0)throw std::bad_alloc();
    if(void* p=std::malloc(size?size:1))return p;
    throw std::bad_alloc();
}
void operator delete(void* p)noexcept{std::free(p);}
#ifdef __cpp_sized_deallocation
void operator delete(void* p,std::size_t)noexcept{std::free(p);}
#endif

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
void rejectsStale(auto fn,const char* label){
    try{fn();}catch(const StaleCapture&){++passed;return;}
    throw std::runtime_error(label);
}

void translationProtocol(){
    using enum TranslateProvider;
    using namespace protocol;
    GlossaryMatcher glossary(L"昨日 => 어제\n魔法 => 마법\n今日 => 오늘");
    History history{{L"昨日",L"어제 魔法"}};
    const auto storyTask=snapshot(L"今日",history,false,&glossary);
    const auto uiTask=snapshot(L"今日",history,true,&glossary);
    history.clear();
    check(storyTask.terms.size()==3 && storyTask.context.size()==1 && uiTask.context.empty() &&
          uiTask.terms.size()==1,"immutable terms cover current, source and target only in dialogue");
    auto ep=parseEndpoint(RemotePlamo,localUrl);
    auto payload=[&](TranslateProvider p,const TranslationTask& task){
        return readJson(translation(p,ep,p==OpenAiCompat?L"model":L"",task).body);
    };
    auto open=payload(OpenAiCompat,storyTask);
    auto& messages=open[L"messages"].items;
    check(messages.size()==4 && messages[1][L"content"].string()==L"昨日" &&
        messages[2][L"content"].string()==L"어제 魔法" && messages[3][L"content"].string()==L"今日","paired history");
    auto& system=messages.front()[L"content"].string();
    check(system.contains(L"Magia Exedra") && system.contains(L"without explanations, notes or quotation marks.") &&
        system.ends_with(L"\nGlossary:\n昨日 => 어제\n魔法 => 마법\n今日 => 오늘"),"canonical OpenAI prompt");
    for(auto p:{OpenAiCompat,RemotePlamo,Local,PfnPlamo}){
        auto ui=payload(p,uiTask),story=payload(p,storyTask);
        check(ui[L"messages"].items.size()==size_t(p==OpenAiCompat?2:1),"UI excludes history");
        if(p==OpenAiCompat)continue;
        check(story[L"chat_template_kwargs"][L"glossary"].items.size()==3 &&
            !story.has(L"max_tokens"),"PLaMo story template");
        if(p==PfnPlamo)check(!ui.has(L"max_tokens") && !ui.has(L"stream") && !ui.has(L"stop"),"PFN options");
        else check(ui[L"model"].string()==L"plamo-3-translate" && ui[L"stop"].items.size()==2,"PLaMo defaults");
    }
    auto tokens=[&](TranslateProvider p,const Str& input,bool ui){
        return payload(p,snapshot(input,{},ui,nullptr))[L"max_tokens"].number();
    };
    for(auto ui:{false,true}){
        check(tokens(OpenAiCompat,L"a",ui)==64 && tokens(OpenAiCompat,L"1234567890𠮷",ui)==68 &&
            tokens(OpenAiCompat,Str(2000,L'a'),ui)==(ui?512:4096),"OpenAI UTF-16 budget");
    }
    check(tokens(RemotePlamo,L"a",true)==24 && tokens(RemotePlamo,L"123𠮷",true)==27 &&
        tokens(RemotePlamo,Str(200,L'あ'),true)==256,"remote UTF-16 budget");
    check(payload(DeepL,storyTask)[L"context"].string()==L"昨日" && !payload(DeepL,uiTask).has(L"context"),"DeepL context");
    check(payload(AzureTranslator,uiTask).single()[L"Text"].string()==L"今日" &&
        payload(GoogleTranslate,uiTask)[L"q"].single().string()==L"今日","cloud payloads");
    for(auto p:{GoogleTranslate,AzureTranslator}){
        try{payload(p,snapshot(Str(50000,L'あ')+L"𠮷",{},true,nullptr));check(false,"oversize input");}
        catch(const TranslationFailure& e){check(e.kind==FailureKind::Input,"input limit classification");}
    }
    for(auto p:{PfnPlamo,AzureTranslator,RemotePlamo,OpenAiCompat,DeepL,GoogleTranslate}){
        auto spec=probe(p,ep,{});
        check(spec.route==ep.testRoute && spec.method()==(p==PfnPlamo || p==AzureTranslator?"POST":"GET"),"probe metadata");
        if(p==PfnPlamo)check(readJson(spec.body)[L"max_tokens"].number()==32 &&
            spec.contentType=="application/json","paid PFN probe");
        if(p==AzureTranslator)check(readJson(spec.body).single()[L"Text"].string()==L"あ","Azure probe");
        check(spec.fallbackOn404==(p==RemotePlamo),"only remote health falls back");
    }
    check(probe(RemotePlamo,ep,{},true).route==ep.modelsRoute,"models fallback");
    auto chat=[](std::string content,std::string suffix=""){
        return "{\"choices\":[{\"message\":{\"content\":"+content+"}"+suffix+"}]}";
    };
    const std::string good=chat(R"("  \ud842\udfb7 번역\n")",R"(,"finish_reason":"stop")");
    for(auto p:{OpenAiCompat,RemotePlamo,PfnPlamo,Local}){
        check(parse(p,good).text==L"𠮷 번역","escaped supplementary response");
        for(auto invalid:{"null","true","0","[]","{}",R"("")",R"("　")",R"("\u00a0")",R"("\u2003")",
            R"("\t\u0085\u1680\u2000\u200a\u2028\u2029\u202f\u205f\ufeff")",
            R"("\u0000")",R"("\ud800")",R"("\udc00")"})
            rejects([&]{parse(p,chat(invalid,R"(,"finish_reason":"stop")"));},"invalid content with valid finish");
        for(auto reason:{"false","null","1",R"("length")",R"("content_filter")"})
            rejects([&]{parse(p,chat("\"ok\"",std::string(",\"finish_reason\":")+reason));},"invalid finish");
        for(auto suffix:{"",R"(,"finish_reason":"")"}){
            if(p==OpenAiCompat)check(parse(p,chat("\"ok\"",suffix)).text==L"ok","compatible optional finish");
            else rejects([&]{parse(p,chat("\"ok\"",suffix));},"PLaMo requires stop");
        }
    }
    for(auto data:{good+"x",good+'\0',good+"\xff"})
        rejects([&]{parse(OpenAiCompat,data);},"strict JSON");
    auto nested=[](size_t depth){return std::string(depth,'[')+"0"+std::string(depth,']');};
    check(readJson(nested(48)).type==Json::Array,"JSON at depth limit");
    rejects([&]{readJson(nested(49));},"JSON exceeds depth limit");
    rejects([]{readJson(R"({"id":1,"id":2})");},"duplicate key");
    rejects([]{readJson(R"({"id":1,"\u0069d":2})");},"duplicate key after unescaping");
    rejects([]{parse(OpenAiCompat,R"({"choices":[{"message":{"content":"one"}},{"message":{"content":"two"}}]})");},
            "multiple otherwise valid choices");
    check(parse(DeepL,R"({"translations":[{"text":"\u00a0한\u2003글\ufeff"}]})").text==L"한\u2003글",
          "trim Unicode edges and preserve internal spaces");
    Cache blank;
    blank.set(L"a",L"\u00a0");blank.set(L"b",L"\u2003");
    check(blank.size()==0,"Unicode whitespace is never cached");
    for(auto n:{"-1","2147483648","1e999",R"("3")","null","false","12.9"}){
        auto data=good.substr(0,good.size()-1)+R"(,"timings":{"predicted_per_second":)"+n+"}}";
        auto reply=parse(RemotePlamo,data);
        check(reply.text==L"𠮷 번역" && (std::string_view(n)=="12.9"?reply.speed==12:!reply.speed),"optional speed");
    }
    auto full=good+std::string(successLimit-good.size(),' ');
    check(!parse(PfnPlamo,full).text.empty(),"success boundary");
    rejects([&]{parse(PfnPlamo,full+" ");},"success overflow");
    rejects([&]{parseProbe(DeepL,ep,{},R"({"character_count":"0","character_limit":1})");},"usage coercion");
    rejects([&]{parseProbe(RemotePlamo,ep,{},R"({"status":"ok","ok":false})");},"contradictory health");
    using enum FailureKind;
    for(auto p:{RemotePlamo,PfnPlamo,AzureTranslator,OpenAiCompat,DeepL}){
        for(auto [code,kind]:{std::pair{400,Input},{401,Auth},{402,Quota},{403,Auth},{404,FailureKind::Endpoint},
            {429,RateLimit},{456,Quota},{503,Transient},{302,Protocol}})
            check(classify(p,code,"bad")==kind,"portable HTTP defaults");
    }
    std::string detail=R"({"error":{"code":"insufficient_quota"}})";
    detail.resize(errorLimit,' ');
    check(classify(OpenAiCompat,429,detail)==Quota && classify(OpenAiCompat,429,detail+" ")==RateLimit,"error boundary");
    check(classify(PfnPlamo,400,R"({"error":{"param":"model"}})")==FailureKind::Endpoint &&
        classify(PfnPlamo,400,R"({"detail":"bad input"})")==Input,"PFN scoped 400");
    check(classify(AzureTranslator,400,R"({"error":{"code":403001}})")==Quota &&
        classify(AzureTranslator,400,R"({"error":{"code":"403001"}})")==Input,"Azure numeric code");
    check(classify(GoogleTranslate,403,R"({"error":{"message":"Rate Limit Exceeded","status":"RESOURCE_EXHAUSTED"}})")==RateLimit,
          "Google precedence");
    check(classify(DeepL,403,R"({"message":"Quota exceeded"})")==Quota,"DeepL quota refinement");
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
    Blocks rows{{BlockKind::Dialogue,{0,5,60,14},L"よし",{}},{BlockKind::Dialogue,{0,20,60,32},L"𠮷",{}}};
    removeRuby(rows);
    check(rows.size()==1 && rows.front().ruby.size()==1,"ruby erasure");
    for(auto text:{L"12",L"１２",L"防御",L"HP"}){
        Blocks small{{BlockKind::Ui,{0,5,60,14},text,{}},{BlockKind::Ui,{0,20,60,32},L"攻撃",{}}};
        removeRuby(small,RubyMode::EraseOnly);
        check(small.size()==2 && small.back().ruby.empty(),"small UI labels never become ruby");
    }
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
void glossaryBoundaries(){
    auto decode=[](const auto& bytes){
        return utf8ToStr({reinterpret_cast<const char*>(bytes),std::size(bytes)});
    };
    auto raw=decode(reviewedGlossary);
    auto glossary=std::make_shared<const GlossaryMatcher>(raw);
    GlossaryScope scope(glossary);
    GlossaryMatcher reverseNames(L"まさら => M\nさな => S\n");
    GlossaryMatcher forwardNames(L"さな => S\nまさら => M\n");
    for(auto phrase:{L"まさらとさな",L"さなとまさら"})
        check(reverseNames.translationTerms(phrase).size()==2 && forwardNames.translationTerms(phrase).size()==2,
              "particle boundary independent of glossary order");
    std::wistringstream cases(decode(glossaryCases));
    for(Str line;std::getline(cases,line);){
        auto split=line.find(L'|');
        require(split!=Str::npos,"bad glossary case");
        std::wistringstream expected(trim(line.substr(split+1)));
        std::vector<Str> keys,hits;
        for(Str key;std::getline(expected,key,L',');)keys.push_back(key);
        for(auto& match:glossary->translationTerms(line.substr(0,split)))hits.push_back(match.first);
        std::ranges::sort(keys);
        std::ranges::sort(hits);
        check(keys==hits,strToUtf8(line).c_str());
    }
    auto all=glossary->translationTerms(raw);
    check(all.size()==1052 && glossaryLabel(L"★4以上キオクが1体確定")==L"★4 이상 기억 1체 확정",
          "all bundled terms and gacha label");
    check(glossaryLabel(L"アタシとあーしの方程式")==L"나와 너의 방정식" &&
          glossaryLabel(L"常設開催")==L"상설 개최" && glossaryLabel(L"常設開催のお知らせ").empty(),
          "event title translation and exact UI labels");
    check(glossaryLabel(L"めでたがはらで初詣 ～正月遊びは命がけ!?～")==L"메데타가하라에서 첫 참배 ～정월 놀이는 목숨 걸고!?～" &&
          glossaryLabel(L"想いを乗せる凧 ～願わくば安寧を～")==L"마음을 실은 연 ～바라건대 안녕을～" &&
          glossaryLabel(L"トラブルシューターは秘密を隠したい")==L"트러블슈터는 비밀을 숨기고 싶다" &&
          glossaryLabel(L"パラレルストーリー")==L"패러렐 스토리","2027 New Year events and parallel story label");
    for(auto text:{L"つかいま…",L"つかいま？"}){
        auto terms=glossary->translationTerms(text);
        check(terms.size()==1 && terms[0].first==L"つかいま" && terms[0].second==L"사역마",
              "kana familiar before punctuation");
    }
    for(auto text:{L"つかいます",L"つかいまわす"})
        check(glossary->translationTerms(text).empty(),"kana familiar inside verb");
    for(auto& entry:all){
        auto terms=glossary->translationTerms(entry.first);
        check(terms.size()==1 && terms.front()==entry,"standalone glossary entry");
    }
    GlossaryMatcher kanaNames(L"さな => S\nまさら => M\nリズ => R\nいろは => I\nやちよ => Y\nもみじ => J\n"
                          L"キオク => K\nマギカストーン => G\n");
    for(auto text:{L"小さな光",L"いまさら",L"強さなの？",L"さなぎ",L"さなえ",L"さながら",L"あいろは",L"やちよる",
                   L"もみじゅ",L"リズム",L"プリズ",L"リズー",L"リズァ",L"ーリズ",L"キオクレンタル",L"超マギカストーンズ"})
        check(kanaNames.translationTerms(text).empty(),"embedded kana term");
    for(auto text:{L"さな",L"二葉さな",L"さなちゃん",L"さなさん",L"さなの",L"さなは",L"さなが",L"さなを",
                   L"さなに",L"さなと",L"さなも",L"さなで",L"さな、",L"さな！",L"さな？",L"「さな」",
                   L"小さな光、さなは",L"まさらさん",L"いろはちゃん",L"やちよは",L"もみじの",
                   L"リズ・ホークウッド",L"リズは",L"リズさん",L"リズム、リズ",L"キオクを集めて",L"マギカストーン×100"})
        check(kanaNames.translationTerms(text).size()==1,"standalone kana term");
    check(glossary->translationTerms(L"小さな光とリズム、いまさら").empty() &&
          glossaryLabel(L"リズム").empty(),"bundled false positives");
    GlossaryMatcher givenNames(L"さな => S\nまどか => M\nうい => U\n");
    check(givenNames.translationTerms(L"もういやだ！").empty() &&
          givenNames.translationTerms(L"もういかない").empty() &&
          givenNames.translationTerms(L"私もういちゃん…")==givenNames.translationTerms(L"うい"),
          "distinguish もう from particle も followed by うい");
    check(givenNames.translationTerms(L"私はさなちゃんを待っている")==givenNames.translationTerms(L"さな") &&
          givenNames.translationTerms(L"まどかだよ")==givenNames.translationTerms(L"まどか") &&
          givenNames.translationTerms(L"強さなの？").empty(),"particles and copulas around given names");
    for(auto full:{L"二葉さな",L"リズ・ホークウッド",L"加賀見まさら"}){
        auto terms=glossary->translationTerms(full);
        check(terms.size()==1 && terms.front().first==full,"full cast name wins over kana alias");
    }
}
void copyParity(){
    for(size_t stride:{4u,7u})for(int w:{1,3,4,15,16,17,257}){
        constexpr int h=258;
        size_t pitch=(w+2)*stride+9;
        std::vector<uint8_t> bytes((h-1)*pitch+(w+1)*stride+4,0xcd);
        for(int y=0;y<h;++y)for(int x=0;x<w+2;++x){
            auto p=bytes.data()+y*pitch+x*stride;
            p[0]=uint8_t(x);p[1]=uint8_t(255-x);p[2]=uint8_t(x*73+11);p[3]=uint8_t(y);
            if(y==h-1)p[3]=uint8_t(x*61);
        }
        for(auto format:{PixelFormat::RGBA8888,PixelFormat::BGRA8888,PixelFormat::PBGRA8888}){
            FrameView src{bytes,w+2,h,pitch,stride,format};
            for(Rect r:{Rect{2,0,w,h},Rect{1,1,w,h-1}}){
                auto out=src.copy(r);
                OwnedFrame ref(r.w,r.h);
                for(int y=0;y<r.h;++y)for(int x=0;x<r.w;++x){
                    auto p=bytes.data()+(r.y+y)*pitch+(r.x+x)*stride;
                    auto c=[&](int k){return format==PixelFormat::PBGRA8888?p[k]:(p[3]*p[k]+127)/255;};
                    int red=format==PixelFormat::RGBA8888?0:2;
                    ref.data[y*r.w+x]=(uint32_t(p[3])<<24)|(c(red)<<16)|(c(1)<<8)|c(2-red);
                }
                check(ref.data==out.data,"frame copy scalar parity");
            }
        }
    }
}

// Independent tight-mask reference. These fixtures have dark donors, so
// every BFS pixel has a usable predecessor, including on the image border.
void eraseReference(OwnedFrame& dst,const Frame& src,double opacity){
    const int w=src.w,h=src.h,n=w*h,radius=std::clamp(h/12,2,7)+2;
    auto colors=std::vector<uint32_t>(src.pixels().begin(),src.pixels().end());
    std::vector<int> dist(n,w+h),wave;
    std::vector<bool> known(n);
    auto neighbours=[&](int i,auto visit){
        if(i%w)visit(i-1);
        if(i%w<w-1)visit(i+1);
        if(i>=w)visit(i-w);
        if(i<n-w)visit(i+w);
    };
    for(int i=0;i<n;++i)if(luminance(colors[i])>=199)
        for(int j=0;j<n;++j)dist[j]=std::min(dist[j],std::abs(i%w-j%w)+std::abs(i/w-j/w));
    for(int i=0;i<n;++i)if(dist[i]>radius){
        known[i]=true;
        bool boundary=false;
        neighbours(i,[&](int j){boundary|=dist[j]<=radius;});
        if(boundary)wave.push_back(i);
    }
    auto update=[&](int i){
        int weight=0,sums[3]{};
        neighbours(i,[&](int j){
            if(!known[j] || luminance(colors[j])>183)return;
            int wt=std::abs(i-j)==1?3:2;
            weight+=wt;
            for(int k=0;k<3;++k)sums[k]+=wt*int(colors[j]>>(8*k)&255);
        });
        require(weight!=0,"reference donor");
        known[i]=true;
        colors[i]=0;
        for(int k=0;k<3;++k)colors[i]|=uint32_t((sums[k]+weight/2)/weight)<<(8*k);
    };
    const size_t first=wave.size();
    for(size_t i=0;i<wave.size();++i)neighbours(wave[i],[&](int j){
        if(!known[j]){update(j);wave.push_back(j);}
    });
    require(first && first<wave.size(),"nonempty reference mask");
    for(int pass=0;pass<4;++pass){
        for(size_t i=first;i<wave.size();++i)update(wave[i]);
        std::reverse(wave.begin()+first,wave.end());
    }
    for(size_t i=first;i<wave.size();++i){
        int j=wave[i],a=int(255*opacity*(dist[j]==radius?.5:1.));
        uint32_t out=0;
        for(int k:{0,8,16,24}){
            int s=k==24?255:int(colors[j]>>k&255),d=int(dst.data[j]>>k&255);
            out|=uint32_t((s*a+d*(255-a)+127)/255)<<k;
        }
        dst.data[j]=out;
    }
}

void eraseParity(){
    for(int width:{29,53})for(int density:{2,5,9})for(double opacity:{.0,.49,.86,1.}){
        OwnedFrame src(width,23),dst(width,23);
        for(int y=0;y<src.h;++y)for(int x=0;x<width;++x){
            int i=y*width+x;
            // With no exterior samples the top-left pixel supplies the backdrop.
            bool ink=(x<density && y>0 && y<=density) || (std::abs(x-width/2)<density && y%5<2);
            src.data[i]=ink?0xffffffffu:0xff000000u|((i*74831u)&0x7f7f7f);
            dst.data[i]=0x80000000u|(0x007f7f7fu&uint32_t(i*1664525u));
        }
        OwnedFrame ref=dst;
        eraseReference(ref,src,opacity);
        Blocks rows{{BlockKind::Ui,src.rect(),L"表示",L"표시"}};
        rows[0].clipped=true;
        EraseStyle config;
        config.opacity=opacity;
        CaptionInk ink;
        EraseEnv env{src.h,false,{},0,src.rect()};
        check(eraseBlock(dst,src,rows[0],rows,config,env,ink) && dst.data==ref.data,"BFS raster parity");
    }
}

void projectionParity(){
    FrameAnalysis analysis;
    PlateProjection projection;
    for(int width:{317,960,1544,3840}){
        OwnedFrame f(width+6,width*9/16+4);
        uint32_t seed=5;
        for(auto& p:f.data)p=seed=seed*1664525u+1013904223u;
        Rect view{3,2,width,f.h-4};
        int mid=view.x+width/2,cy=f.h/2;
        int h=scaledInt(30,view.h,2160);
        auto dx=[&](int d){return scaledInt(d,width,3840);};
        int radius=std::max(dx(1000),dx(880)+dx(115)+1)+2;
        projection.measure(f,view,cy);
        for(int sign:{-1,1})for(int d=-radius-1;d<=radius;++d){
            int offset=std::clamp(d,-radius,radius-1);
            int x=sign>0?mid+offset:mid-1-offset;
            int peak=0;
            for(int y=cy-h;y<=cy+h;++y)peak=std::max(peak,luminance(f.data[y*f.w+x]));
            check(projection.peak(sign,d)==peak,"scalar mirrored projection");
        }
        Rect band{mid-width/6,cy-8,width/3,16};
        for(int epoch=0;epoch<2;++epoch){
            auto frame=analysis.borrow(f);
            auto expected=f.plateInterior(view,band);
            check(frame.plateInterior(view,band)==expected && frame.plateInterior(view,band)==expected,"plate epoch cache");
            std::ranges::fill(f.data,0u);
        }
    }
}

void motionParity(){
    std::array<uint8_t,19> a{},b{};
    for(int i=0;i<256;++i)for(int j=0;j<256;++j){
        a.fill(uint8_t(i));b.fill(uint8_t(j));
        int delta=std::abs(i-j);
        check(simd::differences<36>(a.data(),b.data(),19)==19*(delta>36) &&
              simd::differences<45>(a.data(),b.data(),19)==19*(delta>45) &&
              simd::differences<45,5>(a.data(),b.data(),19)==5*(delta>45),"byte thresholds");
    }
    Frame::Hash first{},second{};
    auto compare=[&]{
        int cells=0,bands=0,text=0;
        for(int i=0;i<2304;++i){
            int delta=std::abs(first[i]-second[i]);
            cells+=delta>36;
            bands+=delta>36 && (i<288 || i>=2016);
            text+=delta>45;
        }
        check(Frame::changed(first,second,true)==(text>=5) &&
              Frame::interiorChanged(first,second)==(bands<=28 && cells*100>2304*45) &&
              Frame::changed(first,second,false)==(bands>60 || (cells>275 && bands>40) ||
                                                    (bands>28 && cells*100>2304*45)) &&
              Frame::sceneCut(first,second,12)==(bands>28 && cells*100>2304*12 &&
                                                 (bands>48 || cells*100>2304*45)),"motion decision limits");
    };
    compare();
    for(int index:{0,287,288,2015,2016,2303}){second[index]=46;compare();}
    for(int bands:{28,29,40,41,48,49,60,61})for(int cells:{275,276,277,1036,1037})
        for(bool bottom:{false,true}){
            second.fill(36);
            std::fill_n(second.begin()+(bottom?2016:288-bands),bands,uint8_t{37});
            std::fill_n(second.begin()+(bottom?2016-(cells-bands):288),cells-bands,uint8_t{37});
            compare();
        }
}

Frame::Hash scalarHash(const Frame& f,Rect r,bool text,bool outline,bool color,bool pill,bool letterbox){
    Frame::Hash result{};
    int radius=std::max(1,std::min(f.w/640,f.h/360));
    for(int j=0;j<24;++j)for(int i=0;i<96;++i){
        int value=0;
        for(int dy:{1,3})for(int dx:{1,3}){
            int x=r.x+(4*i+dx)*r.w/384,y=r.y+(4*j+dy)*r.h/96;
            auto p=f.pixels().data()+y*f.w+x;
            int lum=luminance(*p);
            if(!text)value+=lum/4;
            else if(!outline)value+=lum>175?60:0;
            else{
                int sx=std::min({radius,x,f.w-1-x}),sy=std::min({radius,y,f.h-1-y})*f.w;
                int low=255,dark=0;
                for(int d:{-sx,sx,-sy,sy}){
                    low=std::min(low,luminance(p[d]));
                    dark+=luminance(p[d])<135;
                }
                if(pill && (lum<=172 || dark<2))continue;
                int ink=std::clamp(lum-172,0,16)*(14+std::clamp(lum-low,0,46))/16;
                if((letterbox && lum>100) || (color && coloredInk(*p))){
                    if((letterbox && low<48 && lum>100) || (low<92 && lum>low+22 && coloredInk(*p)))ink=60;
                }
                value+=ink;
            }
        }
        result[j*96+i]=uint8_t(value);
    }
    return result;
}

void hashParity(){
    OwnedFrame frame(1545,721);
    uint32_t seed=9;
    for(auto& p:frame.data)p=seed=seed*1664525u+1013904223u;
    for(Rect r:{frame.rect(),Rect{0,0,1,1},Rect{1542,719,3,2},Rect{1,0,1544,57},Rect{0,610,577,111}})
        for(int flags=0;flags<32;++flags){
            auto ref=scalarHash(frame,r,flags&1,flags&2,flags&4,flags&8,flags&16);
            check(ref==frame.hash(r,flags&1,flags&2,flags&4,flags&8,flags&16),"all signature bytes");
        }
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
    OwnedFrame f(960,540),dst(960,540);
    std::ranges::fill(f.data,0xff444444u);
    Blocks blocks{{BlockKind::Ui,{200,200,140,25},L"クエスト",L"퀘스트"}};
    CaptionInk ink;
    check(eraseBlock(dst,f,blocks[0],blocks,EraseStyle{},makeEraseEnv(f,f.rect()),ink) &&
          dst.data[210*960+240]!=0,"portable erase");
}
struct BrokenModel final:SceneModel {
    std::pair<int,int> inputSize()const override{return {224,128};}
    Prediction predict(const Frame&,Rect) override{throw std::runtime_error("Non-finite logits");}
};
void routing(){
    SceneRouter router(std::make_unique<BrokenModel>());
    OwnedFrame frame(320,180);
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
    static_assert(int(Local)==0 && int(OpenAiCompat)==1 && int(DeepL)==2 && int(AzureTranslator)==3 &&
                  int(GoogleTranslate)==4 && int(RemotePlamo)==5 && int(Unconfigured)==6);
    check(providerKey(PfnPlamo)==L"pfn_plamo","PFN serialized provider");
    for(auto url:{"","https://api.platform.preferredai.jp","https://api.platform.preferredai.jp/v1/",
                  "https://api.platform.preferredai.jp/v1/chat/completions"}){
        auto ep=MobileEngine::validateEndpoint(PfnPlamo,url);
        check(ep.secure && ep.origin==L"https://api.platform.preferredai.jp:443" && requiresKey(PfnPlamo,ep) &&
              ep.chatRoute==L"/v1/chat/completions" && ep.testRoute==ep.chatRoute && !ep.openRouter,
              "PFN translation and probe routes");
    }
    rejects([]{MobileEngine::validateEndpoint(PfnPlamo,"http://api.platform.preferredai.jp/v1/chat/completions");},
            "PFN rejects public HTTP");
    auto proxy=MobileEngine::validateEndpoint(PfnPlamo,"http://127.0.0.1:8080/base/v1/chat/completions/");
    check(requiresKey(PfnPlamo,proxy) && proxy.testRoute==L"/base/v1/chat/completions","PFN proxy still requires key");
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
void frameOwnership(){
    static_assert(sizeof(BlockKind)==1 && !std::is_copy_constructible_v<BorrowedFrame> &&
                  !std::is_constructible_v<OwnedFrame,BorrowedFrame>);
    MobileBatch wire;
    int value=0;
    for(auto kind:{BlockKind::Speaker,BlockKind::Dialogue,BlockKind::Choice,BlockKind::Ui,BlockKind::EpisodeTitle}){
        wire.captions={{kind,{"source","target"},{},{},{},{}}};
        check(wire.json().contains("\"kind\":"+std::to_string(value++)+","),"numeric block kind wire value");
    }
    Capture input;
    auto owned=input.view.copy();
    auto address=owned.data.data();
    owned.content={1,1,958,538};
    owned.hybridSubtitleMask={2,3,4,5};
    auto replay=[&]{FrameAnalysis analysis;return analysis.borrow(owned);}();
    int calls=0;
    for(int i=0;i<2;++i)FrameAnalysis::get(replay,owned.view(),&FrameAnalysis::film,[&]{++calls;return false;});
    auto clone=replay.clone();
    input.data[0]=255;
    check(calls==2 && clone.content==owned.content && clone.hybridSubtitleMask==owned.hybridSubtitleMask &&
          clone.data==owned.data && clone.data.data()!=address,"replay outlives observations and clones pixels");
    {
        FrameView self{{reinterpret_cast<const uint8_t*>(address),owned.pixels().size_bytes()},
                       owned.w,owned.h,size_t(owned.w)*4,4,PixelFormat::PBGRA8888};
        rejects([&]{self.copyInto(owned,Rect{1,1,480,270});},"reject overlapping self-crop before resize");
        self.bytes=self.bytes.subspan(4);
        --self.width;
        rejects([&]{self.copyInto(owned);},"reject interior frame storage alias");
        check(owned.data.data()==address && owned.rect()==clone.rect() && owned.data==clone.data &&
              owned.content==clone.content && owned.hybridSubtitleMask==clone.hybridSubtitleMask,
              "rejected self-copy leaves the destination untouched");
    }
    input.view.copyInto(owned,Rect{0,0,480,270});
    check(owned.data.data()==address && owned.data.size()==480*270 && owned.rect()==Rect{0,0,480,270} &&
          owned.content==Rect{} && owned.hybridSubtitleMask==Rect{} && owned.data.front()!=clone.data.front(),
          "copyInto reuses capacity and clears capture metadata");

    struct Record final:SceneModel {
        std::vector<const uint32_t*> addresses;
        Prediction predict(const Frame& f,Rect)override{
            auto p=f.pixels().data();
            if(std::ranges::find(addresses,p)==addresses.end())addresses.push_back(p);
            return {};
        }
        std::pair<int,int> inputSize()const override{return {1,1};}
    };
    auto model=std::make_unique<Record>();
    auto& addresses=model->addresses;
    MobileEngine engine({DisplayMode::InPlace},std::move(model));
    for(int i=0;i<5;++i){
        auto t=input.t+i*1s;
        engine.ingestFrame(input.view,t);
        auto ticket=engine.ingestFrame(input.view,t+200ms).ticket;
        engine.ingestFrame(input.view,t+250ms,false);
        engine.ingestFrame(input.view,t+300ms,false);
        engine.cancel(ticket);
    }
    check(addresses.size()==3 && std::ranges::none_of(addresses,[&](const auto* p){
        return reinterpret_cast<const uint8_t*>(p)==input.data.data();
    }),"scratch, job and latest native storage recycled across job cancellation");
}
// Paint keycaps on a copy of the same HUD, without changing the other
// anchors. Each test checks the keyboard interpretation as a positive control.
void addKeycaps(OwnedFrame& image,std::span<const int> keys){
    auto view=image.rect();
    for(int x:keys){
        int left=x*view.w/1920,right=(x+hud::key::width)*view.w/1920;
        int top=hud::key::top*view.h/1080,bottom=(hud::key::top+hud::key::height)*view.h/1080;
        for(int y=top;y<bottom;++y)std::fill_n(image.data.data()+y*view.w+left,right-left,0xffeeeeeeu);
    }
}

void soloSkip(){
    OwnedFrame image(1920,1080);
    const auto v=image.rect();
    constexpr uint32_t white=0xffe6e0d4, dark=0xff404040;
    auto paint=[&](Rect r,uint32_t color){
        for(int y=r.y;y<r.bottom();++y)std::fill_n(image.data.data()+y*v.w+r.x,r.w,color);
    };
    auto player=[&]{
        paint(v,0xffcccccc);
        paint({0,1020,1920,60},dark);
        paint({1688,1030,36,35},white);
        for(int i=0;i<9;++i)for(int dx:{-1,1})paint({1704+dx*(8-i),1038+i,3,1},dark);
        paint({1704,1046,3,11},dark);
        paint({1737,1030,19,35},white);
        paint({1760,1030,18,35},0xffe5c485);
        paint({1750,1034,15,20},dark);
        paint({1754,1037,7,14},white);
        for(int x=1790;x<1900;x+=20)paint({x,1038,9,22},white);
    };
    player();
    FrameAnalysis facts;
    for(auto profile:{LayoutProfile::keyboardOnly(),LayoutProfile::mixed()}){
        auto f=facts.borrow(image,profile);
        check(!f.movie(v) && !f.film(v) && guideLayout(f,v)==GuideLayout::SkipOnly &&
              SceneRouter::anchors(f,v)==SceneKind::Story && !transition(f,v),"solo Skip routes without bars");
        StoryTracker tracker;
        Cache cache;
        auto now=Clock::time_point{}+10s;
        check(tracker.refreshGuides(f,v,true,cache,now) && tracker.guides.size()==1 &&
              tracker.guides[0].ko==L"건너뛰기" && tracker.guides[0].box==hudBox(v,3575,2050,3810,2146),
              "solo Skip publishes only the player Skip slot");
        paint({0,0,1920,1000},0xff909090);
        auto moving=facts.borrow(image,profile);
        check(!tracker.refreshGuides(moving,v,true,cache,now+50ms) && tracker.guidesPresent(moving,v),
              "animation does not remove or duplicate Skip");
        paint({1735,1030,44,36},dark);
        auto gone=facts.borrow(image,profile);
        check(tracker.refreshGuides(gone,v,true,cache,now+80ms) && tracker.guides.empty(),"missing mouse retires Skip");
        player();
    }
    for(auto profile:{LayoutProfile::touchOnly(),LayoutProfile::hybrid(),LayoutProfile::controllerOnly()}){
        auto f=facts.borrow(image,profile);
        check(guideLayout(f,v)==GuideLayout::None && storyGuides(f,v).empty() &&
              SceneRouter::anchors(f,v)!=SceneKind::Story,"solo Skip requires keyboard input");
    }
    auto reject=[&](const char* label){
        check(guideLayout(image,v)!=GuideLayout::SkipOnly && storyGuides(image,v).empty(),label);
        player();
    };
    paint({1688,1030,36,35},dark);reject("missing Y");
    paint({1688,1030,36,35},white);reject("blank cap");
    paint({1696,1037,19,9},white);reject("stem without Y arms");
    paint({1754,1037,7,14},dark);reject("missing mouse wheel");
    paint({1760,1030,18,35},white);reject("ordinary white second cap");
    paint({1754,1053,6,12},white);reject("missing mouse split");
    paint({1724,1030,13,35},white);reject("joined controls");
    paint({1785,1030,120,36},white);reject("flat Skip caption");
    for(int x:{hud::playerKeys[0]/2,hud::otherKeys[0]/2,hud::otherKeys[1]/2,hud::key::space,
               hud::key::home[0],hud::key::battle,hud::key::speed,hud::key::tab,hud::key::singleTab}){
        addKeycaps(image,std::span(&x,1));
        reject("another footer cap excludes solo Skip");
    }
    paint({1795,10,80,80},dark);
    for(int d:{-1,1})for(int i=-21;i<=21;++i)paint({1834+i*d,51+i,3,1},white);
    reject("close glyph excludes solo Skip");
    for(int y:{150,222,294})paint({36,y-24,78,52},white);
    for(int x:{195,411,627})paint({x,965,80,1},0xff00dd00);
    reject("battle formation excludes solo Skip");
}

void layoutProfiles(){
    using enum SceneKind;
    constexpr auto keyboard=LayoutProfile::keyboardOnly(),touch=LayoutProfile::touchOnly();
    constexpr auto hybrid=LayoutProfile::hybrid(),controller=LayoutProfile::controllerOnly();
    const Rect v{0,0,960,540};
    OwnedFrame image(v.w,v.h);
    FrameAnalysis facts;
    auto paint=[&](Rect r,uint32_t color){
        for(int y=r.y;y<r.bottom();++y)std::fill_n(image.data.data()+y*v.w+r.x,r.w,color);
    };
    paint(v,0xff404040);
    for(int x:{957,1237,1400,1611,1745,420})paint({x/2,515,13,16},0xffeeeeee);
    auto keys=facts.borrow(image);
    SceneRouter implicit,mixed(LayoutProfile::mixed()),desktop(keyboard),phone(touch);
    check(implicit.classify(keys,v)==BattleCommand && mixed.classify(keys,v)==BattleCommand &&
          desktop.classify(keys,v)==BattleCommand,"keyboard command strip in mixed and keyboard profiles");
    check(phone.classify(keys,v)==MenuPopup && phone.provisional() &&
          SceneRouter::anchors(keys,v,hybrid)==Unknown && SceneRouter::anchors(keys,v)==BattleCommand,
          "touch fallback cannot reuse or replace a mixed HUD cache entry");
    // Check both orders on the same observation cache. In particular a
    // cached command underline must remain conditional on a real Tab strip.
    auto isolated=[&](SceneKind expected,const char* label){
        auto frame=facts.borrow(image);
        for(auto profile:{touch,controller,hybrid})check(SceneRouter::anchors(frame,v,profile)==expected,label);
    };
    auto injected=[&](SceneKind standard,SceneKind expected,const char* label){
        auto frame=facts.borrow(image);
        check(SceneRouter::anchors(frame,v)==standard,label);
        for(auto profile:{touch,controller,hybrid})check(SceneRouter::anchors(frame,v,profile)==expected,label);
        check(SceneRouter::anchors(frame,v,keyboard)==standard,label);
    };
    paint(v,0xff404040);
    paint({311,223,15,16},0xffeeeeee);
    paint({337,223,15,16},0xffeeeeee);
    isolated(Unknown,"path glyphs without keyboard controls");
    addKeycaps(image,hud::key::path);
    injected(MapExplore,Unknown,"D-branch keycaps cannot establish a touch path");

    paint(v,0xff404040);
    for(int y:{150,222,294})paint({18,(y-24)/2,39,26},0xffeeeeee);
    for(int x:{195,411,627})paint({x/2,482,40,1},0xff00dd00);
    paint({756,381,71,1},0xffeeeeee);
    isolated(BattleAction,"queue and formation with an unconfirmed underline");
    constexpr int tabKeys[]{957,1237,1400,1611,1745,420};
    addKeycaps(image,tabKeys);
    auto combat=facts.borrow(image);
    check(commandSelection(combat,v)==CommandSelection::Attack &&
          commandSelection(combat,v,false)==CommandSelection::None,"Tab underline cache respects keyboard capability");
    injected(BattleCommand,BattleAction,"Tab keycaps cannot promote a non-keyboard battle");

    for(int accelerator:{hud::key::gacha,hud::key::quickMenu}){
        paint(v,0xff404040);
        for(int x:{86,108})for(int y:{929,949,969})paint({x/2,y/2,1,1},0xffeeeeee);
        isolated(Unknown,"gacha dots alone do not identify a menu");
        addKeycaps(image,std::array{accelerator});
        injected(MenuPopup,Unknown,"gacha accelerator is keyboard-only evidence");
        paint({870,6,75,37},0xffeeeeee);
        injected(MenuPopup,MenuPopup,"gacha art remains independent of keyboard controls");
    }

    auto noMovie=LayoutProfile::touchOnly();
    noMovie.movie=false;
    for(bool fade:{false,true}){
        paint(v,fade?0xff000000:0xff404040);
        paint({380,470,200,36},0xff202020);
        for(int x=400;x<560;x+=4)paint({x,479,2,18},0xffeeeeee);
        check(SceneRouter::anchors(image,v,touch)==Story,"unobstructed subtitle pill");
        check(!storyLayout(LayoutConfig{},facts.borrow(image,noMovie),v).subtitles &&
              !storyLayout(LayoutConfig{},facts.borrow(image,controller),v).subtitles,
              "movie and touch gates also control subtitle layout");
        addKeycaps(image,hud::key::home);
        auto pill=facts.borrow(image);
        check(guideLayout(pill,v)==GuideLayout::Home && !mobileSubtitlePill(pill,v).w &&
              SceneRouter::anchors(pill,v)==(fade?Transition:MenuPopup),"mixed Home strip vetoes the pill");
        check(SceneRouter::anchors(pill,v,touch)==Story && SceneRouter::anchors(pill,v,hybrid)==Story &&
              mobileSubtitlePill(pill,v,false).w && !mobileSubtitlePill(pill,v).w,
              "Home keys cannot hide touch subtitles, including during a fade");
        check(SceneRouter::anchors(pill,v,noMovie)==(fade?Transition:Unknown),
              "disabled movie ignores subtitle pill and retains transition gating");
    }
    paint(v,0xff000000);
    paint({0,72,960,396},0xff606060);
    check(SceneRouter::anchors(image,v,touch)==Story && SceneRouter::anchors(image,v,noMovie)==Unknown,
          "disabled movie ignores letterbox seams");

    paint(v,0xff404040);
    paint({403,401,155,21},0xffeeeeee);
    paint({303,435,355,52},0xffeeeeee);
    paint({35,300,890,67},0xffeeeeee);
    auto pad=facts.borrow(image);
    check(SceneRouter::anchors(pad,v,controller)==Story && SceneRouter::anchors(pad,v,keyboard)==Unknown &&
          SceneRouter::anchors(pad,v)==Story,"controller-only dialogue and keyboard isolation");
    paint(v,0xff000000);
    for(auto profile:{LayoutProfile::mixed(),keyboard,touch,controller,hybrid}){
        SceneRouter router(profile);
        check(router.classify(image,v)==Transition && routeFor(Transition,true)==ScanRoute::Pause &&
              routeFor(BattleAction,true)==ScanRoute::Full,"transition gates manual full in every profile");
        Prediction story{Story,.80f};
        check(router.combine(Unknown,story)==MenuPopup && router.provisional() &&
              router.combine(Unknown,story)==Story && !router.provisional(),"profile preserves two .80 predictions");
    }
}
struct BattleFrame {
    OwnedFrame f;
    static constexpr uint32_t dark=0xff181818;
    explicit BattleFrame(int width=2316,int height=1080):f(width,height){paint(f.rect(),dark);}
    void paint(Rect r,uint32_t color=0xffffffff){
        for(int y=r.y;y<r.bottom();++y)std::fill_n(f.data.data()+size_t(y)*f.w+r.x,r.w,color);
    }
    void anchors(Rect v){
        auto left=BattleViews(v,f.w).left;
        int baseline=BattleViews(v,f.w).wide?1001:965;
        for(int y=150;y<720;y+=72)paint(hudBox(left,72,2*y-46,228,2*y+46));
        for(int i=0;i<5;++i){
            int x=195+i*216;
            paint(hudBox(left,2*x,2*baseline-10,2*x+160,2*baseline+10),0xff88ed55);
        }
    }
    void slots(int n){
        for(int i=0;i<n;++i)for(int x=294;x<470;x+=8)paint({x+216*i,784,4,23});
    }
    void title(Rect v){
        for(int x=592;x<1326;x+=8)paint(hudBox(v,x*2,348,x*2+8,424));
    }
    FrameView input()const{
        return {{reinterpret_cast<const uint8_t*>(f.data.data()),f.data.size()*4},
            f.w,f.h,size_t(f.w)*4,4,PixelFormat::PBGRA8888};
    }
};

void battleTransactions(){
    const auto t=Clock::time_point{}+10s;
    BattleFrame scene;
    auto v=scene.f.rect();
    scene.anchors(v);
    scene.slots(1);
    MobileEngine engine({DisplayMode::AutoRoute,{},16./9,4,{},true});
    auto step=[&](auto delta,bool available=true){return engine.ingestFrame(scene.input(),t+delta,available);};
    auto pending=step(0ms);
    MobileBox up{"攻撃力UP",{304,784,150,23}};
    for(auto bad:{MobileBox{"\xff",{304,784,150,23},.1f},MobileBox{"\xff",{1,1,10,10}},
                  MobileBox{"魔法",{1,NAN,10,10},.1f}})
        rejects([&]{engine.ingestOcr(pending.ticket,std::span(&bad,1),t);},"battle validates even discarded OCR");
    check(pending.battleCrop && engine.ingestOcr(pending.ticket,std::span(&up,1),t).requests.empty(),
          "stage fixed effect");
    check(!step(5ms,false).hudChanged,"no speculative effect in pending snapshot");
    scene.paint({294,784,176,23},BattleFrame::dark);
    auto lost=step(10ms,false);
    check(!lost.clear && !lost.hudChanged && lost.cancelledTicket==pending.ticket,"cancel effect independently");
    rejectsStale([&]{engine.commit(pending.ticket);},"disappeared effect cannot commit");
    check(!step(20ms).hudChanged,"no stale ticker after rejected commit");

    scene.title(centeredView(v));
    MobileBox label{"未知の魔法",{1050,174,216,38}};
    auto request=[&](auto delta,size_t count){
        auto d=step(delta);
        check(d.battleCrop && d.battleCrop->band==BattleHud::Band::Title,"pending title retry");
        auto batch=engine.ingestOcr(d.ticket,std::span(&label,1),t+delta);
        check(batch.requests.size()==count,"confirmed title remains translatable");
        return d.ticket;
    };
    engine.commit(request(100ms,0));
    auto partial=request(260ms,1);
    engine.completeUi(partial,{},UiStatus::Partial,t+260ms);
    engine.commit(partial);
    check(!step(300ms).ticket,"untranslated title respects retry cooldown");
    auto failed=request(740ms,1);
    engine.cancel(failed);
    auto moved=request(1220ms,1);
    scene.paint({810,145,36,22}); // only the crop background changes
    auto cancelled=step(1380ms,false);
    check(cancelled.cancelledTicket==moved && !cancelled.clear && !cancelled.hudChanged,
          "changed background retires translation without clearing stable HUD");
    rejectsStale([&]{engine.completeUi(moved,{},UiStatus::Partial,t+1380ms);},"late partial rejected");
    auto retry=request(1381ms,1);
    IndexedReply answer{0,"미지의 마법"};
    engine.completeUi(retry,std::span(&answer,1),UiStatus::Complete,t+1860ms);
    check(!step(1900ms,false).hudChanged,"translated plate is staged");
    engine.commit(retry);
    auto hit=step(2020ms);
    check(hit.hudChanged && hit.hudBlocks.size()==1 && hit.hudBlocks[0].ko==L"미지의 마법" &&
          !step(4260ms).ticket,"only translated plate can settle");
}

void battleScheduling(){
    const auto t=Clock::time_point{}+10s;
    BattleFrame scene;
    auto& f=scene.f;
    auto v=f.rect();
    scene.anchors(v);
    scene.slots(3);
    BattleHud hud;
    std::array<int,3> seen{};
    for(int i=0;i<10;++i){
        hud.observeFrame(f,v,t+i*160ms);
        for(auto crop:hud.planCrops(1)){
            check(crop.region.x==257+216*crop.targetId && crop.targetId>=0 && crop.targetId<3,
                  "stable three-slot geometry");
            ++seen[size_t(crop.targetId)];
            hud.acceptOcr(f,crop,{},{});
        }
    }
    check(std::ranges::min(seen)>=2,"160ms empty retries cannot starve middle slot");
    scene.slots(5);
    hud={};
    int count=0;
    auto empty=[&](const Frame&,Rect){++count;return Blocks{};};
    hud.observe(f,v,t,empty,{});
    check(count==int(BattleHud::frameBudget),"per-frame crop budget");
    hud.observe(f,v,t+10ms,empty,{});
    check(count==5,"budget defers the fifth candidate");
    hud.observe(f,v,t+200ms,empty,{});
    hud.observe(f,v,t+210ms,empty,{});
    check(count==10,"first miss cooldown expires");
    hud.observe(f,v,t+400ms,empty,{});
    check(count==10,"second miss doubles cooldown");
    scene.paint({294,784,24,23},BattleFrame::dark);
    hud.observe(f,v,t+410ms,empty,{});
    check(count==11,"new signature bypasses backoff");

    scene.title(centeredView(v));
    for(int x=1350;x<1750;x+=8)scene.paint({x+198,905,4,46});
    constexpr int cinema[]{1300,1540,1600,1745};
    addKeycaps(f,cinema);
    hud.observeFrame(f,v,t+600ms);
    auto crops=hud.planCrops();
    check(battleSurface(f,v)==BattleSurface::Cinema && crops.size()==1 &&
          crops.front().band==BattleHud::Band::Ultimate && hud.ticker.empty(),"wide cinema owns only ultimate");
}

void battleViewports(){
    const auto t=Clock::time_point{}+10s;
    for(int width:{1440,1350})for(bool full:{false,true}){
        BattleFrame scene(width);
        auto v=full?scene.f.rect():viewport(width,1080);
        scene.anchors(v);
        scene.title(v);
        MobileEngine engine({DisplayMode::AutoRoute,{},16./9});
        auto d=engine.ingestFrame(scene.input(),t);
        check(d.scene==SceneKind::BattleAction && d.viewport==v && d.battleCrop &&
              d.battleCrop->band==BattleHud::Band::Title && d.battleCrop->region==skillAreas[0].pixels(centeredView(v)),
              "tablet HUD uses detected letterbox or full-height viewport");
        BattleHud hud;
        hud.observeFrame(scene.f,v,t);
        hud.ticker.push_back({BattleHud::Side::Ally,3,{},L"攻撃力UP",L"공격력 증가",t+520ms,t});
        auto tag=hud.buildBlocks().back().box;
        check(abs(tag.x+tag.w/2-(v.x+scaledInt(265+3*216,v.w,1920)))<=1,"tablet tag follows horizontal portrait scale");
        if(!full){
            auto r=hudBox(v,1704,348,2136,424);
            MobileBox box{"攻撃力UP",{double(r.x),double(r.y),double(r.w),double(r.h)}};
            engine.ingestOcr(d.ticket,std::span(&box,1),t);
            auto shown=engine.ingestFrame(scene.input(),t+160ms,false);
            check(shown.hudChanged && shown.hudBlocks.size()==1,"tablet letterbox banner published");
            for(int i=-21;i<=21;++i)for(int sign:{-1,1})
                scene.paint({(1835+sign*i)*width/1920-1,51+i,3,1});
            auto modal=engine.ingestFrame(scene.input(),t+320ms,false);
            check(modal.scene==SceneKind::MenuPopup && modal.viewport==scene.f.rect() &&
                  modal.clear && modal.hudBlocks.empty() && !modal.battleCrop,
                  "full UI close button clears letterboxed tablet battle");
        }
    }
    for(Insets safe:{Insets{94,0,0,0},Insets{0,0,94,0}}){
        BattleFrame scene;
        MobileEngine engine({DisplayMode::AutoRoute,safe,16./9});
        scene.paint(scene.f.rect(),0xff000000);
        auto fade=engine.ingestFrame(scene.input(),t);
        check(fade.viewport==Rect{198,0,1920,1080},"asymmetric cutout preserves story center");
        auto ui=viewport(2316,1080,safe,0);
        auto views=BattleViews(ui,2316);
        check(views.left.x==96 && views.right.right()==2220 && views.center.x==198,
              "cutout consumed only on its own side");
        scene.paint(scene.f.rect(),BattleFrame::dark);
        scene.anchors(ui);
        scene.title(views.center);
        scene.slots(1);
        auto d=engine.ingestFrame(scene.input(),t+160ms);
        check(d.viewport==ui && d.battleCrop && d.battleCrop->region==skillAreas[0].pixels(views.center),
              "asymmetric full UI keeps centered banner");
        engine.ingestOcr(d.ticket,{},t+160ms);
        auto next=engine.ingestFrame(scene.input(),t+320ms);
        check(next.battleCrop && next.battleCrop->region.x==257,"physical left portrait anchor");
    }
    for(int inset:{196,198})for(bool left:{true,false}){
        BattleFrame scene;
        Insets safe{left?inset:0,0,left?0:inset,0};
        auto ui=viewport(2316,1080,safe,0);
        scene.anchors(ui);
        scene.title({198,0,1920,1080});
        MobileEngine engine({DisplayMode::AutoRoute,safe,16./9});
        auto ticket=engine.ingestFrame(scene.input(),t);
        check(ticket.battleCrop && ticket.battleCrop->band==BattleHud::Band::Title,"deep cutout title crop");
        MobileBox label{"攻撃力UP",{1050,174,216,38}};
        engine.ingestOcr(ticket.ticket,std::span(&label,1),t);
        auto hit=engine.ingestFrame(scene.input(),t+160ms,false);
        check(hit.hudChanged && hit.hudBlocks.size()==1 && hit.hudBlocks[0].box==Rect{1050,174,216,38},
              "physical title center accepted at 196/198px cutout");
    }
}

void movingEnemy(){
    BattleFrame scene;
    auto& f=scene.f;
    auto v=f.rect();
    scene.anchors(v);
    BattleHud hud;
    auto t=Clock::time_point{}+10s;
    auto badge=[&](int x,int y=410){
        scene.paint({x-10,y-10,21,21},0xff4189ce);
        scene.paint({x-2,y-10,5,21});
        for(int dx=25;dx<206;dx+=8)scene.paint({x+dx,y-12,4,24});
    };
    auto clearBadges=[&]{scene.paint({670,300,1300,180},BattleFrame::dark);};
    for(bool vertical:{false,true}){
        for(int i=0;i<5;++i){
            MobileEngine engine({DisplayMode::AutoRoute,{},16./9,4,{},true});
            auto start=t+i*160ms;
            int x=706+(vertical?0:12*i),y=440-(vertical?12*i:0);
            int dx=vertical?0:6,dy=vertical?-6:0;
            clearBadges();
            badge(x,y);
            auto d=engine.ingestFrame(scene.input(),start);
            check(d.ticket && d.battleCrop && d.battleCrop->side==BattleHud::Side::Enemy,
                  "moving enemy starts delayed OCR");
            auto r=d.battleCrop->region;
            MobileBox label{"攻撃力UP",{double(r.x+8+i),double(r.y+14),130,25}};
            auto stage=[&]{engine.ingestOcr(d.ticket,std::span(&label,1),start+135ms);};
            if(i%2==0)stage();
            clearBadges();
            badge(x+dx,y+dy);
            auto verify=engine.ingestFrame(scene.input(),start+135ms,false);
            check(!verify.cancelledTicket && !verify.clear && !verify.hudChanged,
                  "unique translated crop survives 135ms verification");
            if(i%2)stage();
            engine.commit(d.ticket);
            auto hit=engine.ingestFrame(scene.input(),start+136ms,false);
            check(hit.hudChanged && hit.hudBlocks.size()==1 && hit.hudBlocks[0].ja==L"攻撃力UP",
                  "delayed commit publishes one moving tag");
            auto tag=hit.hudBlocks[0].box;
            check(tag.x+tag.w/2==r.x+8+i+65+dx && tag.y==r.y+14-44+dy,
                  "OCR coordinates move exactly once at commit");
            clearBadges();
            badge(x+2*dx,y+2*dy);
            auto moved=engine.ingestFrame(scene.input(),start+160ms);
            check(!moved.ticket && moved.hudChanged && moved.hudBlocks.size()==1 &&
                  moved.hudBlocks[0].box.x==tag.x+dx && moved.hudBlocks[0].box.y==tag.y+dy,
                  "moving badge reuses validated OCR without another ticket");
        }
    }
    for(int mismatch=0;mismatch<5;++mismatch){
        MobileEngine engine({DisplayMode::AutoRoute,{},16./9,4,{},true});
        int x=mismatch==4?1684:706;
        clearBadges();
        badge(x);
        auto d=engine.ingestFrame(scene.input(),t);
        check(d.ticket && d.battleCrop,"negative control starts an enemy crop");
        auto r=d.battleCrop->region;
        MobileBox label{"攻撃力UP",{double(r.x+8),double(r.y+14),130,25}};
        engine.ingestOcr(d.ticket,std::span(&label,1),t+135ms);
        clearBadges();
        if(mismatch==0)badge(x+90); // disjoint target
        if(mismatch==1){badge(x+6);scene.paint({x+45,399,36,20});} // different ink
        if(mismatch==2){badge(x,392);badge(x,428);} // ambiguous pair
        if(mismatch==3){
            badge(x+6);
            scene.paint({x-4,400,21,21},0xffce5353);
            scene.paint({x+4,400,5,21});
        }
        if(mismatch==4)badge(x+6); // narrower crop near the edge
        auto lost=engine.ingestFrame(scene.input(),t+135ms,false);
        check(lost.cancelledTicket==d.ticket && !lost.hudChanged,"uncertain moving crop is retired");
        rejectsStale([&]{engine.commit(d.ticket);},"uncertain enemy must never commit");
    }
    clearBadges();
    auto read=[](const Frame&,Rect r){
        return Blocks{{BlockKind::Ui,{r.x+8,r.y+14,130,25},L"攻撃力UP",{}}};
    };
    badge(706);
    hud.observe(f,v,t,read,{});
    check(hud.ticker.size()==1,"enemy badge detected");
    auto original=hud.ticker.front();
    scene.paint({670,380,300,80},BattleFrame::dark);
    badge(712);
    hud.observe(f,v,t+160ms,read,{});
    check(hud.ticker.size()==1 && hud.ticker.front().targetId==original.targetId &&
          original.source.x==723 && hud.ticker.front().source.x==729,"moving enemy crosses grid with one tag");
    scene.paint({930,388,3,3});
    hud.observeFrame(f,v,t+210ms);
    check(hud.ticker.size()==1 && hud.ticker.front().targetId==original.targetId && hud.planCrops().empty(),
          "three-pixel sparkle beyond enemy text preserves the visible effect");
    scene.paint({753,398,48,24},BattleFrame::dark);
    hud.observeFrame(f,v,t+250ms);
    check(hud.ticker.empty() && hud.planCrops().size()==1,"changed enemy strokes require new OCR");
    clearBadges();
    badge(712);
    badge(1120);
    hud.observe(f,v,t+320ms,read,{});
    check(hud.ticker.size()==2,"separate enemies can share an effect");
    clearBadges();
    badge(712,392);
    badge(712,428);
    hud.observeFrame(f,v,t+350ms);
    check(hud.ticker.empty(),"two crossing badges cannot inherit a displayed enemy tag");
    clearBadges();
    badge(712);
    hud.observe(f,v,t+500ms,read,{});
    check(hud.ticker.size()==1,"badge reacquired after crossing");
    scene.paint({702,400,21,21},0xffce5353);
    scene.paint({710,400,5,21});
    hud.observeFrame(f,v,t+550ms);
    check(hud.ticker.empty(),"badge color change retires translated effect");
    for(int step:{24,6}){
        hud={};
        const int frames=step==24?2:6;
        const auto interval=step==24?160ms:70ms;
        int id=-1;
        for(int i=0;i<=frames;++i){
            scene.paint({670,360,750,120},BattleFrame::dark);
            int y=440-step*i;
            badge(706,y);
            hud.observeFrame(f,v,t+i*interval);
            auto crops=hud.planCrops(1);
            if(!i){
                check(crops.size()==1 && crops.front().side==BattleHud::Side::Enemy,"rising enemy candidate");
                id=crops.front().targetId;
                hud.acceptOcr(f,crops.front(),read(f,crops.front().region),{});
            }else check(crops.empty() && hud.ticker.size()==1 && hud.ticker.front().targetId==id &&
                        hud.ticker.front().anchorBox.y==hud.ticker.front().source.y+14,
                        "unique moving ink retains OCR and ID");
            check(hud.ticker.size()==1 && hud.buildBlocks().size()==1,"rising effect never duplicates");
        }
    }
}

void questPartyNames(){
    OwnedFrame f(2000,1333);
    const Rect v{0,104,2000,1125},name{1427,687,148,35},power{1288,682,126,47};
    // Only the upper rule is unobscured. The lower one may be over map artwork.
    for(int y=572;y<615;++y)f.data[size_t(y)*f.w+1419]=0xff777777;
    Blocks base{{BlockKind::Ui,{1049,575,98,36},L"推奨",{}},
                {BlockKind::Ui,{1290,566,266,56},L"9,620|推奨属性",{}},
                {BlockKind::Ui,{1044,684,164,48},L"パーティ",{}},
                {BlockKind::Ui,{1821,681,75,45},L"編成",{}}};
    auto verify=[&](Blocks rows,const Str& text,bool missing,int start=1427){
        int reads=0;
        auto read=[&](const Frame&,Rect crop){
            ++reads;
            check(crop.x>1420 && crop.x<=name.x && crop.right()>=name.right() && crop.right()<1821 &&
                  crop.y<=name.y && crop.bottom()>=name.bottom(),"party retry excludes native power and edit button");
            Rect padded{start,name.y,name.right()-start,name.h};
            return Blocks{{BlockKind::Dialogue,padded,text,{},{padded}}};
        };
        recoverUiRegions(f,v,rows,read);
        if(missing)check(rows.back().box.x>1420 && rows.back().lines==std::vector{rows.back().box},
                         "recovery already clips padded text and mask to the name cell");
        recoverUiRegions(f,v,rows,read);
        check(reads==int(missing),"only retry a missing party cell once");
        arrangeUi(f,v,rows);
        Str expected=text.starts_with(L"Party")?L"パーティ"+trim(text.substr(5)):text;
        auto it=std::ranges::find(rows,expected,&Block::ja);
        check(rows.size()==5 && it!=rows.end() && it->kind==BlockKind::Ui && it->box.x>1420 &&
              it->box.right()==name.right() && it->singleLine && it->clipped &&
              it->lines==std::vector{it->box},"party name and mask stay right of divider");
        if(expected.starts_with(L"パーティ"))check(it->ko==L"파티 "+expected.substr(4),"party number preserved");
        else check(it->ko.empty(),"custom name reaches normal translation");
        check(std::ranges::count(rows,L"パーティ",&Block::ja)==1 &&
              std::ranges::count(rows,L"推奨属性",&Block::ja)==1 &&
              std::ranges::count(rows,L"編成",&Block::ja)==1,"quest labels remain separate");
    };
    auto separate=base;
    separate.push_back({BlockKind::Ui,power,L"10,186",{},{power}});
    for(Str existing:{L"Party2",L"TEAM",L"炎"}){
        auto rows=separate;
        rows.push_back({BlockKind::Ui,name,existing,{},{name}});
        int reads=0;
        recoverUiRegions(f,v,rows,[&](const Frame&,Rect){
            ++reads;
            return Blocks{{BlockKind::Dialogue,name,L"パーティ2",{},{name}}};
        });
        check(!reads && rows.size()==6 && rows.back().ja==existing,"native party names occupy the cell without OCR");
        arrangeUi(f,v,rows);
        check(std::ranges::count(rows,L"パーティ2",&Block::ja)==int(existing==L"Party2"),
              "existing party number is normalized only once");
    }
    for(int n=1;n<=10;++n)verify(separate,L"パーティ"+std::to_wstring(n),true);
    for(Str english:{L"Party2",L"Party 2"})verify(separate,english,true);
    for(Str rule:{L"|",L"｜",L"¦"}){
        auto rows=separate;
        rows.push_back({BlockKind::Ui,{1415,682,16,47},rule,{}});
        verify(rows,L"パーティ2",true);
    }
    for(int y=682;y<730;++y)f.data[size_t(y)*f.w+927]=0xff777777;
    verify(separate,L"パーティ2",true);
    for(int y=682;y<730;++y)f.data[size_t(y)*f.w+927]=0;
    for(int absent:{2,3}){
        auto rows=base;
        rows.erase(rows.begin()+absent);
        auto r=united(power,name);
        rows.push_back({BlockKind::Ui,r,L"10,186 パーティ2",{},{r}});
        arrangeUi(f,v,rows);
        auto it=std::ranges::find(rows,L"パーティ2",&Block::ja);
        check(it!=rows.end() && it->ko==L"파티 2" && it->box.x>1420 && it->lines==std::vector{it->box},
              "default party name survives one missing side-panel anchor");
    }
    auto verifyPartyMask=[&](Blocks rows,Rect merged,const Str& expected,int rule,int margin,const Str& ko=L""){
        arrangeUi(f,v,rows);
        auto it=std::ranges::find(rows,expected,&Block::ja);
        check(it!=rows.end() && it->ko==ko && it->clipped && it->singleLine &&
              it->box.x>=rule+margin && it->box.right()==merged.right() && it->lines==std::vector{it->box},
              "custom name and erasure lines exclude power and rule");
        OwnedFrame layer(f.w,f.h);
        CaptionInk ink;
        check(eraseBlock(layer,f,*it,rows,{},makeEraseEnv(f,v),ink) &&
              layer.data[size_t(merged.y+merged.h/2)*f.w+rule+30]!=0,
              "custom party mask covers the name");
        for(int y=merged.y;y<merged.bottom();++y)for(int x=merged.x;x<=rule+1;++x)
            require(!layer.data[size_t(y)*f.w+x],"custom party mask cannot erase power or divider");
    };
    Blocks noEdit{base[0],base[1],base[2],{BlockKind::Ui,{1701,1038,94,46},L"挑戦",{}}};
    for(Str custom:{L"火力パーティ2",L"火力パーティ",L"炎の魔法少女"}){
        auto rows=noEdit;
        auto r=united(power,name);
        Str prefix=custom.ends_with(L"2")?L"10,186 ":L"10,186 | ";
        rows.push_back({BlockKind::Ui,r,prefix+custom,{},{r}});
        verifyPartyMask(rows,r,custom,1420,10);
    }
    for(Str custom:{L"回復パーティ2",L"月光",L"体力",L"連携",L"炎の魔法少女"}){
        const Rect r=united(power,name);
        for(Str prefix:{L"10,186 ",L"10,186",L"10,186 | "}){
            Block merged{BlockKind::Ui,r,prefix+custom,{},{r}};
            for(bool otherRow:{false,true}){
                Blocks rows{merged};
                if(otherRow)rows.push_back(base[1]);
                if(prefix.contains(L'|'))verifyPartyMask(rows,r,custom,1420,8);
                rows.push_back(base[2]);
                verifyPartyMask(rows,r,custom,1420,10);
                rows.push_back(base[3]);
                verifyPartyMask(rows,r,custom,1420,10);
                rows.erase(rows.end()-2);
                verifyPartyMask(rows,r,custom,1420,10);
            }
        }
    }
    // A visible rule and the formation button still locate a merged
    // custom name when the left label is missing.
    for(Str custom:{L"火力パーティ2",L"火力パーティ"}){
        Rect r=united(power,name);
        Str prefix=custom.ends_with(L"2")?L"10,186 ":L"10,186 | ";
        Blocks rows{base.back(),{BlockKind::Ui,r,prefix+custom,{},{r}}};
        arrangeUi(f,v,rows);
        auto it=std::ranges::find(rows,custom,&Block::ja);
        check(it!=rows.end() && it->ko.empty() && it->clipped && it->box.x>1420 &&
              it->box.right()==r.right() && it->lines==std::vector{it->box},
              "measured divider protects power even without the party label");
        OwnedFrame blank(f.w,f.h);
        rows={base.back(),{BlockKind::Ui,r,L"10,186 "+custom,{},{r}}};
        arrangeUi(blank,v,rows);
        check(std::ranges::count(rows,L"10,186 "+custom,&Block::ja)==1,
              "estimated divider alone cannot justify splitting a custom name");
    }
    for(int width:{2400,2560}){
        OwnedFrame wide(width,1080);
        const int origin=(width-1920)/2,rule=origin+1363;
        for(int y=450;y<490;++y)wide.data[size_t(y)*width+rule-1]=0xff777777;
        Rect r{origin+1235,554,276,46},edit{origin+1748,554,72,46};
        for(Str merged:{L"10,186 パーティ2",L"10,186 Party2"}){
            Blocks rows{{BlockKind::Ui,r,merged,{},{r}},{BlockKind::Ui,edit,L"編成",{},{edit}}};
            arrangeUi(wide,wide.rect(),rows);
            auto it=std::ranges::find(rows,L"パーティ2",&Block::ja);
            check(it!=rows.end() && it->ko==L"파티 2" && it->box.x>rule && it->box.x<=rule+12 &&
                  it->box.right()==r.right() && it->lines==std::vector{it->box},
                  "ultrawide party clipping uses the centered quest coordinates");
            OwnedFrame layer(width,1080);
            CaptionInk ink;
            check(eraseBlock(layer,wide,*it,rows,{},makeEraseEnv(wide,wide.rect()),ink),
                  "ultrawide party name erasure succeeds");
            check(layer.data[size_t(r.y+r.h/2)*width+rule+30]!=0,"ultrawide mask covers the party name");
            for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<=rule;++x)
                require(!layer.data[size_t(y)*width+x],"ultrawide power and divider stay visible");
        }
    }
    for(Str text:{L"火力パーティ2",L"10,186 火力パーティ2",L"1 パーティ2"}){
        Blocks other{{BlockKind::Ui,united(power,name),text,{}}};
        arrangeUi(f,v,other);
        check(other.size()==1 && other.front().ja==text && other.front().ko.empty(),
              "unanchored fallback requires valid power and an exact default name");
    }
    Blocks outside{{BlockKind::Ui,{400,684,286,48},L"10,186 パーティ2",{}}};
    arrangeUi(f,v,outside);
    check(outside.size()==1 && outside.front().ja==L"10,186 パーティ2","no default fallback outside power columns");
    verify(separate,L"炎の魔法少女",true);
    verify(separate,L"火力パーティ2",true);
    for(Str value:{L"10,186|",L"10,186 |",L"１０，１８６｜",L"10186",L"5,605"}){
        auto rows=separate;
        rows.back().ja=value;
        rows.back().box.w=116;
        verify(rows,L"炎の魔法少女",true,1415);
    }
    auto noRead=[](const Frame&,Rect){check(false,"unverified power row cannot trigger recovery");return Blocks{};};
    noEdit.push_back({BlockKind::Ui,power,L"10,186",{},{power}});
    recoverUiRegions(f,v,noEdit,noRead);
    for(Str value:{L"1",L"1,86",L"10,1862",L"1,2,345"}){
        auto rows=separate;
        rows.back().ja=value;
        recoverUiRegions(f,v,rows,noRead);
    }
    auto misplaced=separate;
    misplaced.back().box={1210,682,100,47};
    recoverUiRegions(f,v,misplaced,noRead);
    auto digitName=separate;
    digitName.push_back({BlockKind::Ui,{1419,687,156,35},L"2軍育成",{}});
    verify(digitName,L"2軍育成",false);
    Blocks challenge{{BlockKind::Ui,{1701,1038,94,46},L"挑戦",{}},
                     {BlockKind::Ui,united(power,name),L"3回クリア",{}}};
    arrangeUi(f,v,challenge);
    check(challenge.size()==2 && challenge.front().ja==L"3回クリア" &&
          challenge.front().box==united(power,name),"challenge alone cannot establish a party power column");
    challenge.front().ja=L"10,186 炎の魔法少女";
    arrangeUi(f,v,challenge);
    check(challenge.front().ja==L"10,186 炎の魔法少女","whitespace alone does not establish a party row");
    auto ambiguous=base;
    ambiguous.push_back({BlockKind::Ui,united(power,name),L"10,1862軍育成",{}});
    verify(ambiguous,L"10,1862軍育成",false);
    ambiguous.back().ja=L"56052軍育成";
    verify(ambiguous,L"56052軍育成",false);
    auto defaultSuffix=ambiguous;
    defaultSuffix.back().ja=L"56052パーティ2";
    verify(defaultSuffix,L"56052パーティ2",false);
    auto wider=ambiguous;
    wider.back().box={1268,682,name.right()-1268,47};
    verify(wider,L"軍育成",false);
    ambiguous.back().ja=L"5605|2軍育成";
    verify(ambiguous,L"2軍育成",false);
    auto explicitName=base;
    explicitName.push_back({BlockKind::Ui,united(power,name),L"10,186｜2軍育成",{}});
    verify(explicitName,L"2軍育成",false);
    for(Str prefix:{L"10,186 ",L"10186",L"5,605 | "}){
        for(Str text:{L"パーティ2",L"炎の魔法少女"}){
            auto rows=base;
            Rect merged=united(power,name);
            rows.push_back({BlockKind::Ui,merged,prefix+text,{},{merged}});
            verify(rows,text,false);
        }
    }
    separate[2].ja=L"現在のパーティ";
    recoverUiRegions(f,v,separate,noRead);
    Str condition=L"条件čパーティ9,620";
    repairLabel(condition);
    check(condition==L"条件パーティ9,620","condition sword is not part of the party label");
    // A centered quest can merge the power with an English default name.
    Blocks centered{{BlockKind::Ui,{818,571,222,51},L"1,461 Party1",{}}};
    auto blurred=centered;
    arrangeUi(f,v,blurred);
    check(blurred.size()==1 && blurred.front().ja==L"パーティ1" && blurred.front().ko==L"파티 1" &&
          blurred.front().box.x>927,"centered quest retains a default name without a visible divider");
    for(int y=560;y<630;++y)f.data[size_t(y)*f.w+927]=0xff777777;
    // A vertical stroke behind a quantity is not a quest divider. Check
    // the row again with a real quest divider on a different baseline.
    for(int y=680;y<730;++y)f.data[size_t(y)*f.w+927]=0xff777777;
    for(Str text:{L"3,000個★5提供割合",L"3,000 個★5提供割合",L"100回クリア",L"100　回クリア",
                  L"100％の水属性ダメージ",L"100%の水属性ダメージ",L"100 %の水属性ダメージ",
                  L"100 ％の水属性ダメージ",L"100回パーティ編成",L"100 回パーティ編成",L"100　回パーティ編成",
                  L"100 %のパーティ全体ダメージ",L"100時間限定",L"100魔法少女",L"1,461　炎の魔法少女"}){
        const Rect r{818,571,290,51};
        for(bool otherRow:{false,true}){
            Blocks rows{{BlockKind::Ui,r,text,{},{r}}};
            if(otherRow){
                rows.push_back({BlockKind::Ui,{618,682,122,47},L"パーティ",{}});
                rows.push_back({BlockKind::Ui,{818,682,222,47},L"1,461 Party1",{}});
                rows.push_back({BlockKind::Ui,{1320,682,80,47},L"編成",{}});
            }
            arrangeUi(f,v,rows);
            auto it=std::ranges::find(rows,text,&Block::ja);
            check(it!=rows.end() && it->box==r && it->lines==std::vector{r} && it->ko.empty() &&
                  !it->clipped && !it->singleLine && !it->inkHeight,"quantity keeps its number and original mask");
            if(otherRow)check(std::ranges::count(rows,L"パーティ1",&Block::ja)==1,
                              "only the actual party row splits");
        }
    }
    const Rect mergedCenter{818,571,290,51};
    for(bool otherRow:{false,true}){
        Blocks context;
        if(otherRow)context.push_back({BlockKind::Ui,{818,682,222,47},L"1,461 Party1",{}});
        auto centeredMask=[&](Str text,Str expected,Str ko=L""){
            auto rows=context;
            rows.push_back({BlockKind::Ui,mergedCenter,text,{},{mergedCenter}});
            verifyPartyMask(rows,mergedCenter,expected,927,8,ko);
        };
        centeredMask(L"1,461 Party1",L"パーティ1",L"파티 1");
        for(Str custom:{L"火力パーティ2",L"回復パーティ2",L"火力パーティ"})
            for(Str prefix:{L"1,461 ",L"1,461",L"1,461 | "})centeredMask(prefix+custom,custom);
        for(Str custom:{L"月光",L"体力",L"連携",L"炎の魔法少女"}){
            centeredMask(L"1,461 | "+custom,custom);
            centeredMask(L"1,461｜"+custom,custom);
            for(Block anchor:{Block{BlockKind::Ui,{618,571,122,47},L"パーティ",{}},
                              Block{BlockKind::Ui,{1320,571,80,47},L"編成",{}}}){
                context.push_back(anchor);
                centeredMask(L"1,461　"+custom,custom);
                centeredMask(L"1,461"+custom,custom);
                context.pop_back();
            }
        }
    }
    arrangeUi(f,v,centered);
    check(centered.size()==1 && centered.front().ja==L"パーティ1" && centered.front().ko==L"파티 1" &&
          centered.front().box.x>927,"centered quest splits a verified power column before default name matching");
}

void towerIsolation(){
    BattleFrame modal(1920);
    auto& f=modal.f;
    auto v=f.rect();
    modal.paint(v,0xff282828);
    modal.paint({800,560,310,120});
    Blocks rows{{BlockKind::Ui,{30,30,120,32},L"タワー",{}},
                {BlockKind::Ui,{850,350,220,40},L"報酬一覧",{}}};
    check(foreground(f,v).bounds.w>0,"ordinary reward modal detected");
    arrangeUi(f,v,rows);
    check(std::ranges::find(rows,L"報酬一覧",&Block::ja)!=rows.end(),"outside tower heading cannot erase rewards");
    modal.paint(v,BattleFrame::dark);
    rows={{BlockKind::Ui,{30,30,120,32},L"タワー",{}},
          {BlockKind::Ui,{400,200,180,36},L"報酬一覧",{}},
          {BlockKind::Ui,{580,290,150,36},L"第七鏡層",{}}};
    recoverTower(f,v,rows,{});
    check(rows.size()==3,"no drawer means no tower deletion");
    rows.push_back({BlockKind::Ui,{1100,260,180,36},L"初回報酬",{}});
    rows.push_back({BlockKind::Ui,{1100,460,180,36},L"推奨属性",{}});
    recoverTower(f,v,rows,{});
    check(rows.size()==4 && rows[1].ja==L"報酬一覧" && rows[2].ja==L"初回報酬",
          "only inactive layer removed behind actual tower drawer");
}

void battleHudSnapshots(){
    OwnedFrame frame(2316,1080);
    auto paint=[&](Rect r,uint32_t color){
        for(int y=r.y;y<r.bottom();++y)
            std::fill_n(frame.data.data()+size_t(y)*frame.w+r.x,r.w,color);
    };
    paint(frame.rect(),0xff222222u);
    for(int y=150;y<720;y+=72)paint({135,y-20,70,48},0xffdddddd);
    for(int i=0;i<5;++i){
        paint({291+i*216,998,80,8},0xff88ed55);
        for(int x=294;x<470;x+=8)paint({x+i*216,784,4,23},0xffffffff);
    }
    FrameView input{{reinterpret_cast<const uint8_t*>(frame.data.data()),frame.data.size()*4},
        frame.w,frame.h,size_t(frame.w)*4,4,PixelFormat::PBGRA8888};
    MobileEngine engine({DisplayMode::AutoRoute,{},16./9});
    const auto t=Clock::now();
    bool seen[5]{};
    for(int i=0;i<5;++i){
        auto d=engine.ingestFrame(input,t+i*20ms);
        check(d.ui && d.scene==SceneKind::BattleAction && d.ticket && d.battleCrop &&
              d.battleCrop->side==BattleHud::Side::Ally && d.viewport==frame.rect(),"wide enemy turn crop");
        int target=d.battleCrop->targetId;
        check(target>=0 && target<5 && !seen[target],"unread slots progress independently");
        seen[target]=true;
        auto r=d.battleCrop->region;
        MobileBox box{"与ダメージ UP",{double(r.x+8),double(r.y+3),double(r.w-16),double(r.h-6)}};
        auto batch=engine.ingestOcr(d.ticket,std::span(&box,1),t+i*20ms);
        check(batch.requests.empty(),"fixed effect uses no translation job");
    }
    auto hit=engine.ingestFrame(input,t+100ms);
    check(hit.hudChanged && !hit.ticket && hit.hudBlocks.size()==5,"zero OCR five-way snapshot");
    for(auto& block:hit.hudBlocks){
        check(block.noErase && block.lines.empty() && block.ja==L"与ダメージUP" &&
              block.ko==L"주는 피해 증가","effect ownership and no erase");
        for(auto& other:hit.hudBlocks)if(&block!=&other){
            auto a=block.box,b=other.box;
            check(a.right()<=b.x || b.right()<=a.x || a.bottom()<=b.y || b.bottom()<=a.y,"ticker collision");
        }
    }
    auto steady=engine.ingestFrame(input,t+140ms);
    check(!steady.ticket && !steady.hudChanged,"unchanged HUD is idle");
    paint({294,784,24,23},0xff222222);
    auto changed=engine.ingestFrame(input,t+240ms);
    check(changed.ticket && changed.battleCrop && changed.battleCrop->targetId==0,"changed slot only");
    paint(frame.rect(),0xff222222);
    auto cut=engine.ingestFrame(input,t+250ms,false);
    check(cut.clear && cut.hudBlocks.empty(),"cut-in retires effects while busy");
    rejectsStale([&]{engine.ingestOcr(changed.ticket,{});},"obsolete battle OCR ignored");
    auto menu=engine.ingestFrame(input,t+700ms);
    check(menu.ui && menu.viewport==frame.rect() && menu.ticket,"full-width UI viewport");
    paint({0,0,180,1080},0xfffafafa);
    auto side=engine.ingestFrame(input,t+730ms);
    check(side.clear && !side.ticket,"side-only changes invalidate UI");
}
void autoRoute(){
    Capture story,menu;
    auto paint=[](Capture& f,Rect r,uint8_t level){
        for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
            std::fill_n(f.data.data()+size_t(y*960+x)*4,3,level);
    };
    paint(story,{861,483,7,3},245);
    paint(story,{863,481,3,7},245);
    // Scaled S23 streaming-settings panel. The close icon is outside the viewport.
    paint(menu,{0,0,960,540},20);
    paint(menu,{131,61,698,418},44);
    paint(menu,{260,408,205,45},176);
    paint(menu,{495,408,205,45},190);
    check(SceneRouter::anchors(menu.view.copy(),{0,0,960,540})==SceneKind::MenuPopup,"paired modal anchors");
    Blocks overTitle{{BlockKind::Ui,{400,460,160,20},L"TAP TO START",{}},{BlockKind::Ui,{398,210,142,24},L"魔法少女",{}}};
    auto panel=menu.view.copy();
    filterForeground(panel,panel.rect(),overTitle);
    check(pairedModal(panel,panel.rect()) && overTitle.size()==2,"paired action buttons protect dialog without OCR heading");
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
    rejectsStale([&]{engine.complete(next.ticket,{});},"stale reply after route switch");
    auto pending=engine.ingestFrame(menu.view,t+3900ms);
    paint(menu,{0,0,960,540},0);
    auto paused=engine.ingestFrame(menu.view,t+4s);
    check(paused.scene==SceneKind::Transition && paused.clear && !paused.ticket,"auto pauses on transition");
    rejectsStale([&]{engine.ingestOcr(pending.ticket,modalRows);},"stale UI after transition");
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
        auto ticket=modal.ingestFrame(frame,t+500ms).ticket;
        const MobileBox dialog[]={{"<アップデート>",{510,65,138,20}},{"ダウンロードを開始しますか？",{420,204,318,24}},
                                  {"キャンセル",{406,434,110,21}},{"OK",{675,434,40,21}}};
        auto batch=modal.ingestOcr(ticket,dialog);
        check(std::ranges::any_of(batch.requests,[](auto& r){return r.input.contains("ダウンロード");}),
              "real 008 update prompt survives OCR filtering");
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
void vacancyGrowth(){
    OwnedFrame blank(960,540);
    std::ranges::fill(blank.data,0xff3c3c3cu);
    UiObserver ui;
    const Rect view=blank.rect(),probe{148,78,24,24};
    // The first empty tile ends at x=172. The adjacent label's leftmost
    // probes see the vacant texture after the rejected popup is gone.
    ui.begin(blank,blank.hash(view,false),{{BlockKind::Ui,{172,78,82,24},L"項目",L"항목"}});
    UiChangeSet change;
    auto sample=[&](UiObserver& state,const Frame& f){
        return (change=state.observe(f,f.hash(f.rect(),false),UiPhase::displayed)).stale;
    };
    OwnedFrame card=blank;
    for(int y=62;y<152;++y)for(int x=26;x<96;++x)
        if((x/7+y/6)%3==0)card.data[y*card.w+x]=0xfff4f4f4u;
    sample(ui,card);
    check(sample(ui,card) && ui.hasArrival() && ui.retryArrivals(UINT64_MAX) &&
          !ui.retryArrivals(UINT64_MAX) && ui.hasRejectedCard(),"neighbor popup rejected");
    for(bool twoAxes:{false,true}){
        auto state=ui;
        OwnedFrame f=blank;
        for(int y=0;y<24;++y)for(int x=0;x<24;++x)
            if((x/2+(twoAxes?y/2:0))%2)f.data[(probe.y+y)*f.w+probe.x+x]=0xffbebebeu;
        check(spatialInk(f,probe) && (twoAxes?growthInk(f,probe)!=0:
              popupDetail(f,probe).first==0 && f.strokeCount(probe)==132),"stripe probe geometry");
        check(!sample(state,f) && sample(state,f)==twoAxes && change.growth==twoAxes &&
              !state.hasRejectedCard(),"vacancy rebases bright stripes but retains two-axis ink");
        auto delayed=ui;
        check(!sample(delayed,blank) && delayed.hasRejectedCard() &&
              !sample(delayed,f) && !delayed.hasRejectedCard() &&
              sample(delayed,f)==twoAxes && change.growth==twoAxes,
              "blank first vacancy rebases delayed stripes and preserves delayed lettering");
    }
}

void platformParity(){
    Capture sample;
    const Rect view{0,0,960,540};
    auto paint=[&](Rect r,uint8_t level){
        for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
            std::fill_n(sample.data.data()+size_t(y*960+x)*4,3,level);
    };
    MobileEngine mobile({.mode=DisplayMode::AutoRoute,.profile=LayoutProfile::mixed()});
    auto desktop=std::make_unique<ScanState>();
    SceneRouter router;
    auto step=[&](Clock::duration elapsed,ScanRoute expected){
        auto frame=sample.view.copy();
        const auto now=sample.t+elapsed;
        auto scene=router.classify(frame,view);
        desktop->selectRoute(scene,router.provisional(),false,&frame,now);
        desktop->initialized=!desktop->routing.movieGap && desktop->route!=ScanRoute::Pause;
        auto decision=mobile.ingestFrame(sample.view,now);
        check(desktop->route==expected && routeFor(decision.scene)==expected &&
              decision.ui==(expected!=ScanRoute::Dialogue && expected!=ScanRoute::Pause),
              "desktop/mobile route parity");
        return decision;
    };
    for(int x:{645,902,1137,1360})paint({x/2,515,13,16},245);
    step(0ms,ScanRoute::Dialogue);
    auto line=step(300ms,ScanRoute::Dialogue);
    const MobileBox boxes[]={{"魔法少女です。",{269,443,422,27}}};
    auto request=mobile.ingestOcr(line.ticket,boxes);
    check(request.requests.size()==1,"parity dialogue sent");
    MobileEngine subtitle({.mode=DisplayMode::StorySubtitle,.profile=LayoutProfile::mixed()});
    subtitle.ingestFrame(sample.view,sample.t);
    auto first=subtitle.ingestFrame(sample.view,sample.t+300ms);
    check(first.scene==SceneKind::Story && first.ticket && subtitle.ingestOcr(first.ticket,boxes).requests.size()==1,
          "story-only first anchored dialogue sent");
    paint(view,64);
    auto retained=subtitle.ingestFrame(sample.view,sample.t+325ms);
    check(retained.scene==first.scene && !retained.ui && !retained.clear && !retained.ticket &&
          subtitle.complete(first.ticket,std::array{std::string("번역")}).replace,
          "story-only provisional menu retains first dialogue ticket");
    auto published=subtitle.ingestFrame(sample.view,sample.t+350ms);
    check(published.scene==first.scene && !published.ui && !published.clear && !published.ticket,
          "story-only identical provisional frame retains published dialogue");
    auto waiting=mobile.ingestFrame(sample.view,sample.t+325ms);
    check(waiting.scene==SceneKind::Story && !waiting.ui && !waiting.clear && !waiting.ticket &&
          mobile.complete(line.ticket,std::array{std::string("번역")}).replace,
          "provisional menu retains first dialogue translation before publication");
    desktop->dialogue.display.publish({{BlockKind::Dialogue,{269,443,422,27},L"魔法少女です。",L"번역"}},false,false,sample.t+300ms);
    paint(view,64);
    auto held=step(350ms,ScanRoute::Dialogue);
    check(router.provisional() && !held.clear && !held.ticket,"provisional frame keeps visible dialogue");
    for(int x:{395,650,842,1059,1687})paint({x/2,515,13,16},245);
    check(step(400ms,ScanRoute::Full).clear,"confirmed menu ends dialogue");
    desktop->dialogue.display.commit({},sample.t+400ms);
    paint(view,0);
    check(step(500ms,ScanRoute::Pause).clear,"transition clears menu");
    paint({0,72,960,396},90);
    auto frame=sample.view.copy();
    auto start=step(600ms,ScanRoute::Dialogue);
    auto empty=desktop->dialogue.observeFrame(frame,view,storyLayout({},frame,view),sample.t+600ms,
                                             true,false,false,desktop->routing.subtitleBar);
    check(empty.emptyBar && !desktop->dialogue.pendingLower() && !start.ticket &&
          !step(850ms,ScanRoute::Dialogue).ticket,"blank movie gutter suppresses OCR on both platforms");
    desktop->dialogue.display.publish({{BlockKind::Dialogue,{269,443,422,27},L"残像",L"잔상"}},true,false,sample.t+850ms);
    desktop->initialized=false; // a newer layer failed verification
    paint(view,64);
    auto gap=step(1s,ScanRoute::Dialogue);
    check(desktop->routing.enteredMovieGap && desktop->dialogue.display.layer.empty() &&
          !desktop->dialogue.display.inStory() && gap.clear && !gap.ticket,"movie gap retires stale layer after failed publication");
    check(!step(2199ms,ScanRoute::Dialogue).ticket && desktop->routing.movieGap &&
          !desktop->routing.enteredMovieGap,"hold through 1349ms without clearing twice");
    check(!step(2200ms,ScanRoute::Full).ticket && !desktop->routing.movieGap,"hold expires exactly at 1350ms");
    check(!step(2599ms,ScanRoute::Full).ticket && step(2600ms,ScanRoute::Full).ticket,"mobile quiet floor");
    paint({0,0,960,540},0);
    paint({0,72,960,396},90);
    step(3s,ScanRoute::Dialogue);
    for(int x:{957,1237,1400,1611,1745,420})paint({x/2,515,13,16},245);
    check(step(3100ms,ScanRoute::Commands).clear,"battle HUD preempts movie hold");

    // An uncertain exit needs two empty reads. Run the desktop read path
    // explicitly and compare it with actual mobile ticket publication.
    paint(view,64);
    for(int x:{645,902,1137,1360})paint({x/2,515,13,16},245);
    step(4s,ScanRoute::Dialogue);
    line=step(4300ms,ScanRoute::Dialogue);
    check(mobile.ingestOcr(line.ticket,boxes).replace,"cached dialogue republished");
    desktop->dialogue.display.publish({{BlockKind::Dialogue,{269,443,422,27},L"魔法少女です。",L"번역"}},false,false,sample.t+4300ms);
    paint(view,64);
    step(4400ms,ScanRoute::Dialogue);
    auto blank=sample.view.copy();
    for(auto elapsed:{4700ms,4800ms}){
        auto retry=step(elapsed,ScanRoute::Dialogue);
        check(retry.ticket!=0,"provisional recheck issued");
        auto result=mobile.ingestOcr(retry.ticket,{});
        auto accepted=desktop->dialogue.confirmRead({},false,NarrationScan::Skip,blank,view,ScanPolicy{},false,sample.t+elapsed);
        check(accepted==(elapsed==4800ms) && accepted==result.replace && result.captions.empty(),
              "two-read story exit parity");
        if(accepted)desktop->dialogue.display.commit({},sample.t+elapsed);
    }
    step(4900ms,ScanRoute::Full);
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
        OwnedFrame desktop(v.w,v.h);
        for(int y=130;y<468;++y)std::fill_n(desktop.data.data()+y*v.w,v.w,0x00606060u);
        for(int x:{12,36})desktop.data[82*v.w+x]=0x00606060u;
        check(!letterboxMovie(desktop,v),"zero high byte is not a desktop mask");
        for(auto& pixel:desktop.data)pixel|=0xff000000u;
        check(!letterboxMovie(desktop,v),"opaque desktop black matches BI_RGB behavior");
        desktop.hybridSubtitleMask={80,54,800,75};
        check(letterboxMovie(desktop,v),"explicit mask admits supplemental picture evidence");
        FrameAnalysis facts;
        auto masked=facts.borrow(desktop);
        check(SceneRouter::anchors(masked,v,LayoutProfile::touchOnly())==SceneKind::Unknown &&
              SceneRouter::anchors(masked,v,LayoutProfile::hybrid())==SceneKind::Story &&
              SceneRouter::anchors(masked,v)==SceneKind::Story,"hybrid alone adds masked movie evidence to touch");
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
        auto movieFirst=LayoutProfile::mixed();
        using enum LayoutProfile::Detector;
        std::ranges::iter_swap(std::ranges::find(movieFirst.priority,MovieSeam),
                               std::ranges::find(movieFirst.priority,Navigation));
        check(SceneRouter::anchors(f,v,movieFirst)==SceneKind::Story,"explicit movie priority overrides keyboard strip");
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
    MobileEngine engine(options),cooling(options);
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
        if(i==13 || i==14){
            auto changing=cooling.ingestFrame(frame,now);
            check(!changing.ticket && changing.clear,"new subtitle settles before retry");
            auto read=cooling.ingestFrame(frame,now+160ms);
            check(read.ticket && read.ocrRegion==band,"changed subtitle escapes prior strip cooldown");
            if(i==13){
                cooling.deferOcr(read.ticket,30000,now+170ms);
                auto unchanged=cooling.ingestFrame(frame,now+320ms);
                check(!unchanged.ticket && !unchanged.clear,"identical subtitle respects detector cooldown");
            }
        }
        if(spoken){
            const auto* line=text[i-13];
            Block candidate{BlockKind::Dialogue,r,utf8ToStr(line),{},{r}};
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
void shortDialogue(){
    check(stripSpeaker(L"유키 짱 : 냥",L"雪ちゃん：",L"にゃん",L"유키짱")==L"냥","spaced Korean echo");
    check(stripSpeaker(L"미나미레나：언제!",L"水波レナ：",L"いつ！",L"미나미 레나")==L"언제!","unspaced Korean echo");
    check(stripSpeaker(L"유키　짱： 냥",L"雪ちゃん：",L"にゃん",L"유키짱")==L"냥","ideographic spacing");
    check(stripSpeaker(L"유키 짱님 : 냥",L"雪ちゃん：",L"にゃん",L"유키짱")==L"유키 짱님 : 냥","different name");
    check(stripSpeaker(L"유키 짱 : 냥",L"雪ちゃん：",L"猫：にゃん",L"유키짱")==L"유키 짱 : 냥","literal label");
    rejects([]{stripSpeaker(L"유키 짱 : 　",L"雪ちゃん：",L"にゃん",L"유키짱");},"empty after echo");
    Blocks reply{{BlockKind::Speaker,{},L"雪ちゃん",{}},{BlockKind::Dialogue,{},L"にゃん",{}}};
    StoryPlan plan;
    plan.items={{L"",L"雪ちゃん",L"",L"유키짱",false},{L"雪ちゃん：",L"雪ちゃん：にゃん",L"",L"유키 짱 : 냥",false}};
    auto history=plan.resolved(reply,{},4);
    check(plan.items.back().result==L"냥" && history.back().second==L"유키짱：냥","legacy cached speaker echo");
    for(auto spaces:{std::string("\xc2\xa0"),std::string("\xe2\x80\xaf"),std::string("\xe3\x80\x80")}){
        auto gap=utf8ToStr(spaces);
        check(stripSpeaker(L"유키"+gap+L"짱:"+gap+L"냥"+gap,L"雪ちゃん：",L"にゃん",L"유키짱")==L"냥",
              "trim Unicode horizontal spacing after speaker");
        check(stripSpeaker(L"굴성지나"+gap+L":"+gap+L"냥",L"凪星そらな：",L"にゃん")==L"냥",
              "legacy Sorana echo with nonbreaking spaces");
        check(stripSpeaker(L"에류 아리아드네"+gap+L"미쿠니"+gap+L"："+gap+L"냥",
                           L"エリュー・アリアドネ・ミクニ：",L"にゃん")==L"냥",
              "legacy Ariadne echo with nonbreaking spaces");
    }
    Cache cache;
    const Str key=L"story|雪ちゃん：にゃん";
    cache.set(L"ui|雪ちゃん",L"유키짱");
    cache.set(key,L"유키 짱 :\u202f");
    check(plan.prepare(reply,cache,{},[]{return false;}) && plan.items.back().fresh &&
          plan.pending==std::vector<size_t>{1},"legacy empty echo is requested again");
    plan.items.back().result=L"유키 짱 :\u00a0";
    rejects([&]{plan.resolved(reply,{},4);},"fresh empty provider echo rejected");
    plan.items.back().result=L"유키 짱 :\u00a0냥";
    plan.resolved(reply,{},4);
    plan.commit(reply,cache);
    check(cache.get(key)==L"냥" && reply.back().ko==L"냥","new translation replaces bad cached echo");
    reply.back().ko.clear();
    check(plan.prepare(reply,cache,{},[]{return false;}) && plan.pending.empty(),"validated replacement is reused");

    OwnedFrame f(2000,1125);
    LayoutConfig cfg;
    auto select=[&](Blocks rows){
        std::optional<Block> name,body;
        check(selectStory(f,f.rect(),cfg,cfg.regions[0].pixels(f.rect()),rows,name,body) && body.has_value(),
              "expected dialogue");
        return body->ja;
    };
    auto row=[](Rect r,Str text){return Block{BlockKind::Dialogue,r,std::move(text),{},{r}};};
    auto first=row({760,906,480,60},L"マーケットのためにも");
    auto last=row({752,989,165,61},L"ねっ？");
    auto middle=row({1244,918,267,89},L"交");
    auto light=[&](int x,int y){f.data[size_t(y)*f.w+x]=0xffffffff;};
    light(800,935);light(805,1018);
    auto invalidTop=row({760,935,100,3},L"上の行"),invalidBottom=row({760,1018,100,3},L"下の行");
    auto dim=row({1230,955,42,37},L"誰");
    for(int y=961;y<985;++y)for(int x=1236;x<1260;x+=3)f.data[size_t(y)*f.w+x]=0xff787878;
    for(auto glyph:{L"誰",L"ﾝ"}){
        dim.ja=glyph;
        check(select({invalidTop,dim,invalidBottom})==glyph,"invalid neighbors cannot suppress dim dialogue");
        check(select({first,dim,last}).contains(glyph),"one-pixel neighbors do not prove a baseline");
    }
    auto strokes=[&](int x0,int y0){
        for(int y=y0;y<y0+36;++y)for(int x=0;x<120;++x)
            if(x%20<8 || x==119)light(x0+x,y);
    };
    strokes(780,917);strokes(780,1000);
    Rect probe{670,892,360,84};
    auto measured=storyBaselineInk(f,probe);
    light(709,930);
    check(measured.x==780 && measured.w==120 && storyBaselineInk(f,probe)==measured,
          "one stray pixel cannot expand the ink by 71 pixels");
    Blocks dense(4094,middle);
    dense.insert(dense.begin(),first);
    dense.push_back(last);
    check(select(std::move(dense))==L"マーケットのためにも\nねっ？","4096 detections use shared baseline evidence");
    check(select({first,middle,last})==L"マーケットのためにも\nねっ？","unlit ornament between lines");
    middle.ja=L"中";
    check(select({first,middle,last})==L"マーケットのためにも\nねっ？","glyph-independent ornament");
    for(auto text:{L"あ",L"えっ",L"中"})check(select({row({982,911,43,50},text)})==text,"single reply");
    light(1280,963);
    check(select({first,middle,last})==L"マーケットのためにも\n中\nねっ？","lit middle row retained");
    auto center=row({981,960,38,30},L"交");
    center.narration=true;
    check(select({first,center,last})==L"マーケットのためにも\n交\nねっ？","narration retained");
}

void scalarRules(){
    OwnedFrame frame(960,540);
    const auto view=frame.rect();
    const Str three=L"𠮷野へ";
    Block shortLine{BlockKind::Dialogue,{390,445,180,22},three,{}};
    check(!subtitleCandidate(frame,view,shortLine),"three-scalar subtitle requires ink");
    check(speakerCaption(frame,view,{360,400,240,20},three).w==66,"speaker width counts scalars");
    StoryTracker tracker;
    shortLine.ja=L"本文\n"+three;
    check(tracker.holdIncomplete({shortLine},true,Clock::time_point{}+5s),"short supplemental-plane tail");
    Cache cache;
    Blocks inputs{{BlockKind::Ui,{},three,{}},{BlockKind::Ui,{},L"魔法少女",{}}},visible;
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
    Block inset{BlockKind::Ui,{100,555,100,18},L"Enter次",{}};
    normalizeLabel(inset,{0,100,960,540});
    check(inset.ja==L"次" && inset.box.w==18,"inset does not create a footer");
    Block footer{BlockKind::Ui,{100,615,100,18},L"Enter次",{}};
    normalizeLabel(footer,{0,100,960,540});
    check(footer.ja==L"次へ" && footer.box.w==28,"footer relative to safe area");
    Block huge{BlockKind::Ui,{20,100,120,16384},L"Enter"+Str(150000,L'日'),{}};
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
    // Malformed first reply must not be decoded before validating later sizes.
    auto preflight=[&](std::string_view reason){
        try{engine.complete(id,answers);}
        catch(const StaleCapture&){throw;}
        catch(const std::runtime_error& e){
            check(reason==e.what(),"ordered reply preflight before decoding");
            return;
        }
        throw std::runtime_error("reply preflight missing");
    };
    answers.front().front()='\xff';
    preflight("Mobile UTF-8 budget exceeded");
    answers.front().resize(1);
    answers.back().push_back('x');
    preflight("Mobile UTF-8 budget exceeded");
    answers.emplace_back();
    preflight("Translation count mismatch");
    answers.pop_back();
    answers.assign(answers.size(),"OK");
    check(engine.complete(id,answers).captions.size()==requests.size(),"valid reply retry after budget rejection");
}
void mobileDeadlines(){
    Capture a,b;
    const auto t=a.t;
    AutoScan scan;
    check(!scan.nextDue(),"idle has no deadline");
    scan.request(t,true);
    check(scan.nextDue(400ms)==t+400ms && scan.due(t),"urgent respects only quiet");
    scan.request(t+550ms);
    check(scan.nextDue()==t+600ms && scan.nextDue(400ms)==t+950ms,"cap before minimum quiet");
    scan.start(t+500ms,AutoScan::Start::PreservePending);
    check(!scan.due(t+1399ms) && scan.due(t+1400ms),"last start floor inclusive");
    scan={};
    scan.scheduleEmptyFollowUp(t);
    check(scan.nextDue()==t+170ms,"verification settle");

    MobileEngine engine({DisplayMode::AutoRoute});
    check(engine.ingestFrame(a.view,t).nextDueMs==400,"initial auto quiet");
    check(engine.ingestFrame(a.view,t+399ms+100us).nextDueMs==1,"ceil submillisecond");
    check(engine.ingestFrame(a.view,t+400ms,false).nextDueMs==0,"due but busy");
    auto empty=[&](Clock::time_point when,int64_t expected){
        auto d=engine.ingestFrame(a.view,when);
        check(d.ticket && d.nextDueMs==-1,"ticket consumes deadline");
        auto batch=engine.ingestOcr(d.ticket,{},when);
        check(batch.replace && batch.nextDueMs==expected &&
              batch.json().contains("\"nextDueMs\":"+std::to_string(expected)),"empty batch deadline");
    };
    empty(t+400ms,900);
    empty(t+1300ms,-1);
    std::ranges::fill(b.data,uint8_t(180));
    check(engine.ingestFrame(b.view,t+1500ms).clear,"transient B");
    check(engine.ingestFrame(a.view,t+1700ms).clear,"return A");
    empty(t+2500ms,900);
    for(int ms:{2800,3100}){
        auto d=engine.ingestFrame(a.view,t+std::chrono::milliseconds(ms));
        check(!d.ticket && d.nextDueMs==3400-ms,"retained verification pending");
    }
    empty(t+3400ms,-1);
}
void stagedMobile(){
    Capture f;
    MobileOptions opts;
    opts.deferCommit=true;
    MobileEngine story(opts);
    const MobileBox line[]={{"魔法少女です。",{230,442,300,24}}};
    story.ingestFrame(f.view,f.t);
    auto id=story.ingestFrame(f.view,f.t+250ms).ticket;
    story.ingestOcr(id,line);
    story.complete(id,std::array{std::string("stale")});
    f.change();
    check(story.ingestFrame(f.view,f.t+350ms,false).clear,"new frame supersedes staged history");
    rejectsStale([&]{story.commit(id);},"stale commit rejected");
    id=story.ingestFrame(f.view,f.t+650ms).ticket;
    auto fresh=story.ingestOcr(id,line);
    check(fresh.requests.size()==1 && fresh.requests.front().context.empty(),"no stale story cache or history");

    Capture ui;
    opts.mode=DisplayMode::InPlace;
    MobileEngine engine(opts);
    std::vector<MobileBox> boxes;
    for(int i=0;i<10;++i)
        boxes.push_back({"魔法少女"+std::to_string(i),{80.+(i%5)*134,90.+(i/5)*60,105.,18.}});
    auto begin=[&](Clock::time_point when){
        check(engine.ingestFrame(ui.view,when).nextDueMs==115,"manual settle");
        id=engine.ingestFrame(ui.view,when+150ms).ticket;
        return engine.ingestOcr(id,boxes,when+150ms);
    };
    auto first=begin(ui.t);
    check(first.requests.size()==10 && first.identity.size()==10 &&
          first.json().contains("\"index\":9"),"pre-cache UI identity and task indices");
    auto partial=[&](std::vector<IndexedReply> replies){
        return engine.completeUi(id,replies,UiStatus::Partial,ui.t+1200ms);
    };
    rejects([&]{partial({{0,"a"},{0,"b"}});},"duplicate index");
    rejects([&]{partial({{10,"a"}});},"index out of range");
    rejects([&]{partial({{2,"\xff"}});},"partial malformed UTF-8");
    rejects([&]{partial({{3," "}});},"partial empty reply");
    rejects([&]{partial({{3,std::string(MobileLimits::reply+1,'a')}});},"partial reply limit");
    rejects([&]{engine.completeUi(id,{},UiStatus::Complete);},"incomplete final status");
    std::vector<IndexedReply> replies;
    for(size_t i=10;i--;)if(i!=4)replies.push_back({i,"ok"+std::to_string(i)});
    partial(replies);
    engine.resetCapture();
    rejectsStale([&]{engine.commit(id);},"hidden releases staged UI");
    auto again=begin(ui.t+1s);
    check(again.requests.size()==10,"stale partial writes discarded");
    auto batch=partial(replies);
    check(batch.captions.size()==10 && batch.nextDueMs==850,"retry scheduled with obstacle");
    for(auto& caption:batch.captions){
        auto it=std::ranges::find(first.requests,caption.text.source,&MobileRequest::input);
        auto index=it-first.requests.begin();
        check(it!=first.requests.end() && caption.text.target==(index==4?"":"ok"+std::to_string(index)),
              "out of order partial placement");
    }
    engine.commit(id);
    rejectsStale([&]{engine.commit(id);},"ticket commits only once");
    auto retry=engine.ingestFrame(ui.view,ui.t+2050ms);
    auto missing=engine.ingestOcr(retry.ticket,boxes);
    check(missing.identity==first.identity && missing.requests.size()==1 &&
          missing.requests.front().input==first.requests[4].input,"only failed item remains");
    auto done=engine.completeUi(retry.ticket,std::array{IndexedReply{0,"fixed"}},UiStatus::Complete);
    check(done.nextDueMs==-1 && done.captions.size()==10,"complete retry retains nine successes");
    engine.commit(retry.ticket);
    engine.resetCapture();
    check(begin(ui.t+3s).requests.empty(),"park preserves committed cache");
    engine.resetCapture();
    rejectsStale([&]{engine.commit(id);},"idle releases cached-only staged job");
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
        if(stage==0)rejectsStale([&]{engine.ingestOcr(id,label);},"late OCR detects label replacement");
        else check(changed.clear,"old label invalidated");
        if(stage==1)rejectsStale([&]{engine.complete(id,std::array{std::string("late")});},"stale label translation");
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
    rejectsStale([&]{engine.ingestOcr(id,fragments);},"obsolete centered OCR");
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
    auto before=storyHashes(frame,frame.view(),ScanPolicy{});
    for(int y=240;y<280;++y)for(int x=310;x<650;x+=2)
        std::fill_n(&f.data[(y*960+x)*4],3,uint8_t(255));
    auto after=storyHashes(f.view.copy(),frame.view(),ScanPolicy{});
    check(different(before,after,true,true) && !different(before,after,true,false),"only center ink changed");
    auto tick=engine.ingestFrame(f.view,f.t+900ms);
    check(!tick.clear && !tick.needsOcr(),"center motion preserves pending lower dialogue");
    auto done=engine.complete(id,std::array{std::string("내일 봐.")});
    check(done.replace && done.captions.size()==1 && done.captions[0].text.target=="내일 봐.",
          "lower translation completes after centered publication");
}
void insetProbes(){
    OwnedFrame frame(960,540);
    std::ranges::fill(frame.data,0xff404040u);
    const Rect v{60,30,840,480};
    frame.content=v;
    Blocks rows{{BlockKind::Ui,{v.x,210,96,24},L"魔法少女",{}},
                {BlockKind::Ui,{v.right()-96,270,96,24},L"クエスト",{}},
                {BlockKind::Ui,{350,v.bottom()-24,96,24},L"お知らせ",{}}};
    UiObserver snapshot;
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
        check(!snapshot.observe(frame,hash,UiPhase::displayed).stale,"excluded strips cannot invalidate labels");
    patterns({v.x+96,210,48,24});
    check(!snapshot.observeGrowth(frame) && snapshot.observeGrowth(frame),"in-viewport neighbor growth still detected");
}
void splitRuby(){
    OwnedFrame frame(960,540);
    std::ranges::fill(frame.data,0xff303030u);
    const Rect condition{552,410,23,8},party{601,411,41,8};
    Blocks rows{{BlockKind::Ui,{550,420,185,18},L"条件パーティ12345",{}}};
    rows[0].ruby={party,condition};
    splitResultLabels(frame,frame.rect(),rows);
    check(rows.size()==2 && rows[0].ruby==std::vector{condition} && rows[1].ruby==std::vector{party},
          "requirement readings split across the sword gap");

    const Rect title{580,160,170,24},name{580,194,120,24};
    for(int y=title.y+4;y<title.bottom()-4;++y)
        for(int x=title.x+6;x<title.right()-6;x+=3)frame.data[size_t(y)*frame.w+x]=0xffffdd70u;
    const Rect first{589,149,45,9},second{630,185,55,8},more{656,150,47,8};
    rows={{BlockKind::Ui,united(title,name),L"魔法少女\n鹿目まどか",{},{title,name}}};
    rows[0].ruby={second,first,more};
    splitResultLabels(frame,frame.rect(),rows);
    check(rows.size()==2 && rows[0].ruby==std::vector{first,more} && rows[1].ruby==std::vector{second},
          "roster readings follow the nearest baseline without loss or duplication");
    for(int x:{86,108})for(int y:{929,949,969})frame.data[(y/2)*frame.w+x/2]=0xffeeeeee;
    addKeycaps(frame,std::array{hud::key::gacha});
    check(gachaMenu(frame,frame.rect()),"gacha roster exclusion fixture");
    rows={{BlockKind::Ui,united(title,name),L"魔法少女\n鹿目まどか",{},{title,name}},
          {BlockKind::Ui,{550,420,185,18},L"条件パーティ12345",{}}};
    splitResultLabels(frame,frame.rect(),rows);
    check(rows.size()==3 && rows[0].lines.size()==2 && !rows[0].leading && rows[1].ja==L"条件" &&
          rows[2].ja==L"パーティ","gacha preserves two-line text while splitting party condition");
}
void towerHelpTail(){
    for(int width:{1280,1920,3840}){
        OwnedFrame frame(width,width*9/16);
        auto v=frame.rect();
        std::ranges::fill(frame.data,0xff282828u);
        auto paint=[&](Rect r){
            for(int y=r.y;y<r.bottom();++y)std::fill_n(frame.data.data()+size_t(y)*width+r.x,r.w,0xffffffffu);
        };
        // A modal with a wrapped まし / う。 and one small missed glyph.
        paint(hudBox(v,1600,1120,2220,1360));
        auto line=hudBox(v,715,1560,3001,1653);
        auto tail=hudBox(v,724,1676,844,1770);
        auto glyph=hudBox(v,3015,1595,3047,1635);
        auto group=[&](const Str& title){
            Blocks rows{{BlockKind::Ui,hudBox(v,1658,1225,2174,1324),title,{}},
                        {BlockKind::Ui,line,L"キオクを育成して挑みまし",{}},
                        {BlockKind::Ui,tail,L"う。",{}}};
            arrangeUi(frame,v,rows);
            check(rows.size()==2 && rows.back().lines.size()==2,"tower help paragraph structure");
            return rows.back();
        };
        check(group(L"魔法少女タワー").box.right()==line.right(),"no tower extension over empty background");
        paint(glyph);
        check(group(L"通常ヘルプ").box.right()==line.right(),"other help panels keep their masks");
        auto b=group(L"魔法少女タワー");
        check(b.ja.ends_with(L"ましょう。") && b.lines.front().right()>=glyph.right() &&
              b.box.right()==b.lines.front().right() && b.lines.back()==tail,"tower final kana and line mask recovered");
        OwnedFrame layer(v.w,v.h);
        CaptionInk ink;
        check(eraseBlock(layer,frame,b,{b},{},makeEraseEnv(frame,v),ink),"tower erase succeeds");
        for(int y=glyph.y;y<glyph.bottom();++y)for(int x=glyph.x;x<glyph.right();++x)
            require((layer.data[size_t(y)*width+x]>>24)>200,"tower glyph must be fully covered");
    }
}
void bannerParagraph(){
    OwnedFrame frame(1920,1080);
    std::ranges::fill(frame.data,0xff404040u);
    for(int x:{86,108})for(int y:{929,949,969})frame.data[size_t(y)*frame.w+x]=0xffffffffu;
    for(int y=1030;y<1060;++y)std::fill_n(frame.data.begin()+y*frame.w+1080,24,0xffffffffu);
    check(gachaMenu(frame,frame.rect()),"banner HUD fixture");
    Blocks rows{{BlockKind::Ui,{1100,295,280,26},L"魔法少女",{}},
                {BlockKind::Ui,{1100,330,210,26},L"𠮷野へ",{}},
                {BlockKind::Ui,{1100,365,280,26},L"明日の世界",{}}};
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
    rejectsStale([&]{engine.complete(id,{});},"explicit history reset cancels ticket");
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
void shortHiraganaRuby(){
    // v6M reads the first glyph of 凧あげ inconsistently. Its padded ruby
    // overlaps the first dialogue box by ten pixels (slightly over 1/6).
    constexpr Rect reading{1011,881,73,36},line{759,907,478,57};
    auto filter=[](Str text,Rect box,Str base,Rect body,Rect speaker={},const Frame* frame=nullptr){
        Blocks rows{{BlockKind::Dialogue,box,text,{}},{BlockKind::Dialogue,body,base,{}}};
        removeRuby(rows,RubyMode::Story,speaker,frame);
        return rows;
    };
    // Keep the detector boxes fixed. Only the height of the upper strokes
    // changes. The 42-pixel baseline extends into the bottom of the ruby box.
    BattleFrame scene(1280,1000);
    for(int x=775;x<1220;x+=46)scene.paint({x,915,7,42});
    for(int h:{0,18,23,24,34}){
        auto sample=scene;
        if(h){
            int y=reading.y+(reading.h-h)/2;
            for(int x:{1027,1049})sample.paint({x,y,4,h});
        }
        for(auto text:{L"あげに、独楽回し…",L"凧あげに、独楽回し…"}){
            auto rows=filter(h==34?L"いや":L"こま",reading,text,line,{},&sample.f);
            if(h==18 || h==23)
                check(rows.size()==1 && rows[0].ja==text && rows[0].ruby==std::vector{reading},
                      "ink smaller than 55 percent is erased over the kanji");
            else
                check(rows.size()==2 && rows[1].ruby.empty(),"missing or full-size ink cannot confirm padded ruby");
        }
    }
    check(filter(L"こま",reading,L"凧あげに、独楽回し…",line).size()==2,
          "padded readings require a frame even with the observed v6M boxes");
    scene.paint({1027,889,4,18});
    scene.paint({1049,889,4,18});
    check(filter(L"こま",reading,L"これはかなだけです",line,{},&scene.f).size()==2,
          "small ink still requires a kanji beneath the reading");
    check(filter(L"こま",reading,L"凧あげに、独楽回し…",line,line,&scene.f).size()==2,
          "padded dialogue readings do not apply to a name plate");
    // The upper ink ends at y=917. Moving the baseline up one pixel
    // crosses the permitted 42/6 overlap without changing either box.
    for(int top:{910,909}){
        BattleFrame overlap(1280,1000);
        overlap.paint({1027,899,3,18});
        overlap.paint({1049,899,3,18});
        overlap.paint({775,top,12,42});
        auto rows=filter(L"こま",reading,L"凧あげに、独楽回し…",line,{},&overlap.f);
        check(rows.size()==(top==910?1u:2u),"ink overlap is bounded by one sixth of the baseline height");
    }
    constexpr Rect body{100,100,400,50};
    auto keep=[&](Str text,Rect box,Str base){
        auto rows=filter(text,box,base,body);
        auto label=strToUtf8(L"keep separate line / "+text+L" / h="+std::to_wstring(box.h));
        check(rows.size()==2 && rows[0].ja==text && rows[1].ja==base && rows[1].ruby.empty(),label.c_str());
    };
    for(auto reply:{L"いや",L"はい",L"ええ",L"でも",L"うん",L"ああ",L"まあ",L"そう",L"ねえ"}){
        keep(reply,{270,70,60,30},L"これは大事なこと");
        keep(reply,{270,68,60,30},L"これは大事なこと");
        keep(reply,{270,71,60,30},L"これは大事なこと");
        keep(reply,{100,68,60,30},L"大事なことだよ");
    }
    constexpr Rect speaker{743,793,434,61};
    for(int y:{857,853,852}){ // Even an overlapping dialogue box is outside the plate.
        for(int h:{27,30}){
            auto rows=filter(L"さな",{930,853-h,60,h},L"これは大事なこと",{760,y,400,50},speaker);
            check(rows.size()==2 && rows.front().ja==L"さな" && rows.back().ruby.empty(),
                  "two-kana speaker inside the plate cannot become dialogue ruby");
        }
    }
    {
        constexpr Rect nameReading{411,396,40,10};
        auto rows=filter(L"みき",nameReading,L"美樹さやか",{411,408,138,19},{371,396,217,31});
        check(rows.size()==1 && rows[0].ja==L"美樹さやか" && rows[0].ruby==std::vector{nameReading},
              "a reading and name on the same speaker plate stay together");
    }
    for(int y:{468,470}){
        auto rows=filter(L"いや",{970,y,60,30},L"これは大事なこと",{760,500,400,50});
        auto combined=narration(rows,{0,0,1920,1080});
        check(rows.size()==2 && combined.size()==1 && combined[0].ja==L"いや\nこれは大事なこと" &&
              combined[0].ruby.empty(),"separate narration survives story and centered ruby passes");
    }
    {
        BattleFrame page(1920,1080);
        const auto& frame=page.f;
        page.paint({948,471,6,24});
        page.paint({966,471,6,24});
        for(int x=775;x<1150;x+=46)page.paint({x,504,7,42});
        auto rows=filter(L"いや",{930,468,60,30},L"これは大事なこと",{760,500,400,50},{},&frame);
        auto retained=[](const Blocks& text){
            return text.size()==1 && text[0].ja==L"いや\nこれは大事なこと" &&
                   text[0].lines.size()==2 && text[0].ruby.empty();
        };
        check(rows.size()==2 && retained(narration(rows,frame.rect(),&frame)),
              "centered 24/42-pixel dialogue survives both ruby passes");
        auto merged=readNarration(frame,frame.rect(),[&](const Frame& pass,Rect){return &pass==&frame?rows:Blocks{};});
        check(retained(merged),"narration reconciliation retains original frame ink evidence");
    }
    {
        BattleFrame page(1920,1080);
        const auto& frame=page.f;
        page.paint({948,475,6,18});
        page.paint({966,475,6,18});
        page.paint({947,504,25,42});
        constexpr Rect centered{930,469,60,30};
        for(auto source:std::array<const Frame*,2>{&frame,nullptr}){
            auto rows=filter(L"ゆき",centered,L"雪",{935,500,50,50},{},source);
            auto combined=narration(rows,frame.rect(),source);
            check(rows.size()==2 && combined.size()==1 && combined[0].ja==L"雪" &&
                  combined[0].ruby==std::vector{centered},"centered 18/42-pixel reading with or without frame");
        }
    }
    for(int height:{18,24}){
        BattleFrame page(1920,1080);
        const auto& frame=page.f;
        page.paint(frame.rect(),0xff000000);
        page.paint({948,471,6,height});
        page.paint({966,471,6,height});
        page.paint({947,504,25,42},0xffdc2828);
        const auto band=narrationBand.pixels(frame.rect());
        const Rect upperBox{930,468,60,30},base{935,500,50,50};
        Blocks rows{{BlockKind::Dialogue,upperBox,height==18?L"ゆき":L"いや",{}},
                    {BlockKind::Dialogue,base,L"雪",{}}};
        auto direct=narration(rows,frame.rect(),&frame);
        if(height==18)
            check(direct.size()==1 && direct[0].ja==L"雪" && direct[0].ruby==std::vector{upperBox} &&
                  direct[0].box==base,"mobile red narration erases a small white reading");
        else
            check(direct.size()==1 && direct[0].ja==L"いや\n雪" && direct[0].ruby.empty() &&
                  direct[0].lines==std::vector{upperBox,base},"mobile red narration preserves full-size dialogue");
        auto result=readNarration(frame,frame.rect(),[&](const Frame& pass,Rect){
            if(&pass==&frame)return Blocks{};
            auto local=[&](Rect r){return Rect{r.x-band.x,r.y-band.y,r.w,r.h};};
            return Blocks{{BlockKind::Dialogue,local(upperBox),height==18?L"ゆき":L"いや",{}},
                          {BlockKind::Dialogue,local(base),L"雪",{}}};
        });
        if(height==18)
            check(result.size()==1 && result[0].ja==L"雪" && result[0].ruby==std::vector{upperBox} &&
                  result[0].box==base,"mask-only red narration retains the ruby erase rectangle in frame coordinates");
        else
            check(result.size()==1 && result[0].ja==L"いや\n雪" && result[0].ruby.empty() &&
                  result[0].lines==std::vector{upperBox,base},"mask-only red narration preserves full-size dialogue");
    }
    auto tight=filter(L"ゆき",{270,71,60,27},L"きれいな雪だよね",body);
    check(tight.size()==1 && tight[0].ruby.size()==1,"unpadded reading retains the original gap allowance");
    for(int h:{28,33})keep(L"いや",{270,101-h,60,h},L"これは大事なこと");
}
void atejiRuby(){
    const Rect box{100,78,64,18};
    auto verify=[&](Str base,Str ruby,Str expected,float score=.95f,BlockKind kind=BlockKind::Dialogue,RubyMode mode=RubyMode::Story){
        Blocks rows{{kind,box,ruby,{}},{kind,{100,100,int(scalarCount(base))*32,40},base,{}}};
        rows[0].confidence=score;
        removeRuby(rows,mode);
        auto label=strToUtf8(L"ruby text and erase rect / "+base+L" / "+ruby);
        check(rows.size()==1 && rows[0].ja==expected && rows[0].ruby==std::vector{box},label.c_str());
    };
    verify(L"冗長性",L"じょうちょうせい",L"冗長性");
    verify(L"天柱は超流動体の遠心力と",L"スカイポール",L"天柱(スカイポール)は超流動体の遠心力と");
    verify(L"天柱計画",L"スカイポール",L"天柱(スカイポール)計画");
    {
        Rect second{164,78,64,18};
        Blocks adjacent{{BlockKind::Dialogue,second,L"プラン",{}},{BlockKind::Dialogue,box,L"スカイポール",{}},
                        {BlockKind::Dialogue,{100,100,128,40},L"天柱計画",{}}};
        adjacent[0].confidence=adjacent[1].confidence=.95f;
        removeRuby(adjacent);
        check(adjacent.size()==1 && adjacent[0].ja==L"天柱(スカイポール)計画(プラン)" &&
              adjacent[0].ruby.size()==2,"adjacent kanji readings retain distinct offsets");
        Block body{BlockKind::Dialogue,{100,50,150,90},L"「台詞\n天柱計画です",{},{{100,50,100,40},{100,100,150,40}}};
        body.ruby={box};
        Block wide{BlockKind::Dialogue,{100,100,180,40},L"天柱計画(プラン)です」",{}};
        wide.ruby={box,second,second};
        check(completeDialogueTail(body,wide) && body.ruby==std::vector{box,second} &&
              body.ja==L"「台詞\n天柱計画(プラン)です」" && body.lines.back()==wide.box && body.box.w==180,
              "wide dialogue retry merges unique erase rectangles");
        body.ja=L"「台詞\n𠮷野(ヨシノ)計画です";
        wide.ja=L"𠮷野計画が完了」";
        check(!completeDialogueTail(body,wide),"supplementary prefix compares the fifth scalar");
        wide.ja=L"𠮷野計画です」";
        check(completeDialogueTail(body,wide) && body.ja==L"「台詞\n𠮷野(ヨシノ)計画です」",
              "wide retry restores a missing reading after supplementary kanji");
        Block narrow{BlockKind::Dialogue,{100,50,150,90},L"「台詞\n天柱(スカイ)",{},{{100,50,100,40},{100,100,150,40}}};
        narrow.ruby={box};
        Block expanded{BlockKind::Dialogue,{100,100,180,40},L"天柱はスカイ」",{}};
        check(completeDialogueTail(narrow,expanded) && narrow.ja==L"「台詞\n天柱はスカイ」" &&
              narrow.ruby==std::vector{box},"wide retry keeps the erase rectangle without repeating spoken kana");
        check(restoreRuby(L"天柱(タワー)計画です」",{L"天柱(スカイ)計画(プラン)です"})==
              L"天柱(タワー)計画(プラン)です」","retry reading wins at an occupied position");
        check(restoreRuby(L"天柱計画です」",{L"天柱計画(プラン)でさ"})==L"天柱計画(プラン)です」",
              "tail correction after a verified reading preserves it");
        check(restoreRuby(L"計算です」",{L"計画(プラン)です"})==L"計算です」" &&
              restoreRuby(L"計画と計画",{L"計画(プラン)"})==L"計画と計画",
              "changed or ambiguous glyphs do not inherit a reading");
        Block left{BlockKind::Dialogue,{100,100,64,40},L"天柱(タワー)",{}};
        Block right{BlockKind::Dialogue,{164,100,64,40},L"計画(プラン)",{}};
        left.ruby={box};
        right.ruby={second};
        Blocks wider{{BlockKind::Dialogue,{100,100,128,40},L"天柱(タワー)計画",{}}};
        wider[0].ruby={box};
        auto originalLeft=left;
        check(recoverSplitDialogue(left,right,wider) && left.ruby==std::vector{box,second} &&
              left.ja==L"天柱(タワー)計画(プラン)","split retry preserves both readings and erase rectangles");
        Blocks bare{{BlockKind::Dialogue,{100,100,128,40},L"天柱計画",{}}};
        check(recoverSplitDialogue(originalLeft,right,bare) && originalLeft.ja==left.ja &&
              originalLeft.ruby==left.ruby,"matching split retry restores both omitted readings");
        for(auto mode:{RubyMode::Story,RubyMode::WinrtStory,RubyMode::EraseOnly}){
            Blocks plate{{BlockKind::Dialogue,box,L"フタバ",{}},{BlockKind::Dialogue,{100,100,128,40},L"二葉さな",{}}};
            plate.front().confidence=.97f;
            removeRuby(plate,mode,{80,98,180,44});
            check(plate.size()==1 && plate.front().ja==L"二葉さな" && plate.front().ruby==std::vector{box},
                  "speaker plate stays erase-only");
        }
        for(auto mode:{RubyMode::Story,RubyMode::Speaker}){
            Rect reading{411,396,40,11},base{411,408,138,19};
            Blocks name{{BlockKind::Dialogue,reading,L"ミキ",{}},{BlockKind::Dialogue,base,L"美樹さやか",{}}};
            if(mode==RubyMode::Story)name.front().confidence=.97f;
            removeRuby(name,mode,mode==RubyMode::Story?base:Rect{});
            check(name.size()==1 && name[0].ja==L"美樹さやか" && name[0].ruby==std::vector{reading},
                  "padded two-kana surname removed before speaker selection");
        }
    }
    verify(L"天柱",L"スカイポール",L"天柱(スカイポール)",0,BlockKind::Dialogue,RubyMode::WinrtStory);
    verify(L"天柱",L"ス",L"天柱");
    verify(L"天柱",L"スー・",L"天柱");
    verify(L"天柱",L"ス・・カ",L"天柱");
    verify(L"天柱",L"スカい",L"天柱");
    verify(L"天柱",L"スカイ",L"天柱",.55f);
    verify(L"天柱",L"スカイ",L"天柱",0);
    verify(L"条件パーティ",L"ボーナス",L"条件パーティ",.99f,BlockKind::Ui);
    verify(L"条件パーティ",L"ボーナス",L"条件パーティ",.99f,BlockKind::Dialogue,RubyMode::EraseOnly);
    verify(L"天柱(スカイ)",L"スカイ",L"天柱(スカイ)");
    verify(L"天柱はスカイ",L"スカイ",L"天柱はスカイ");
    verify(L"ABCDの光",L"エー・ビー",L"ABCD(エー・ビー)の光");
    Blocks rows{{BlockKind::Dialogue,{264,78,60,18},L"タワー",{}},{BlockKind::Dialogue,{164,78,50,18},L"ソラ",{}},
                {BlockKind::Dialogue,{100,100,256,40},L"あの𠮷野に天柱が",{}}};
    rows[0].confidence=rows[1].confidence=.98f;
    removeRuby(rows);
    check(rows.size()==1 && rows[0].ja==L"あの𠮷野(ソラ)に天柱(タワー)が" && rows[0].ruby.size()==2,
          "mid-line ruby uses original scalar offsets for multiple spans");
    Blocks padded{{BlockKind::Dialogue,{100,72,64,24},L"ソラ",{}},{BlockKind::Dialogue,{100,100,160,40},L"天柱がある",{}}};
    padded[0].confidence=.97f;
    removeRuby(padded);
    check(padded.size()==1 && padded[0].ja==L"天柱(ソラ)がある","padded two-katakana reading");
    Blocks shifted{{BlockKind::Dialogue,{72,78,64,18},L"タワー",{}},{BlockKind::Dialogue,{100,100,256,40},L"天柱がある",{}}};
    shifted[0].confidence=.95f;
    removeRuby(shifted);
    check(shifted.size()==1 && shifted[0].ja==L"天柱がある" && shifted[0].ruby.size()==1,
          "poorly aligned reading is erased only");
    OwnedFrame frame(640,240);
    Blocks retry{{BlockKind::Dialogue,{100,100,256,40},L"天柱(タワー)！～ん！",{}}};
    retry[0].ruby={box};
    recoverRubyKana(frame,frame.rect(),retry,[](const Frame&,Rect region){
        return Blocks{{BlockKind::Dialogue,region,L"天柱！どど～ん！",{}}};
    });
    check(retry[0].ja==L"天柱(タワー)！どど～ん！" && retry[0].ruby==std::vector{box},
          "baseline recovery preserves ateji");
    Capture f;
    MobileEngine engine;
    engine.ingestFrame(f.view,f.t);
    auto id=engine.ingestFrame(f.view,f.t+250ms).ticket;
    std::array<MobileBox,2> boxes{{{"天柱は超流動体の遠心力と",{250,445,312,26},.99f},
                                  {"スカイポール",{250,431,62,12},.93f}}};
    auto request=engine.ingestOcr(id,boxes);
    check(request.requests.size()==1 && request.requests[0].input=="天柱(スカイポール)は超流動体の遠心力と",
          "story ticket includes ateji");
    auto out=engine.complete(id,std::array{std::string("천주(스카이폴)")});
    check(out.captions.size()==1 && out.captions[0].text.source==request.requests[0].input &&
          out.captions[0].ruby==std::vector{Rect{250,431,62,12}},"story caption retains ateji erase rect");
    MobileEngine named;
    named.loadGlossary("二葉さな => 후타바 사나");
    named.ingestFrame(f.view,f.t);
    auto ticket=named.ingestFrame(f.view,f.t+250ms).ticket;
    std::array<MobileBox,3> detections{{{"二葉さな",{411,399,138,22},.99f},
                                       {"フタバ",{411,388,68,10},.97f},
                                       {"魔法少女です。",{269,443,422,27},.99f}}};
    auto prompt=named.ingestOcr(ticket,detections);
    check(prompt.requests.size()==1 && prompt.requests.front().input=="二葉さな：魔法少女です。" &&
          prompt.requests.front().terms.size()==1,"mobile speaker glossary key survives katakana ruby");
    auto published=named.complete(ticket,std::array{std::string("후타바 사나：마법소녀예요.")});
    check(published.captions.size()==2 && published.captions.front().ruby==std::vector{Rect{411,388,68,10}},
          "mobile speaker retains ruby erase geometry");
    MobileEngine miki;
    miki.loadGlossary("美樹さやか => 미키 사야카");
    miki.ingestFrame(f.view,f.t);
    auto first=miki.ingestFrame(f.view,f.t+250ms).ticket;
    detections[0]={"美樹さやか",{411,408,138,19},.99f};
    detections[1]={"ミキ",{411,396,40,11},.97f};
    auto dialogue=miki.ingestOcr(first,detections);
    check(dialogue.requests.size()==1 && dialogue.requests[0].input=="美樹さやか：魔法少女です。" &&
          dialogue.requests[0].terms.size()==1,"960x540 padded speaker ruby cannot replace the name");
    auto result=miki.complete(first,std::array{std::string("미키 사야카：마법소녀예요.")});
    check(result.captions.size()==2 && result.captions[0].ruby==std::vector{Rect{411,396,40,11}},
          "960x540 retains padded speaker reading erase area");
}
void touchDialogue(){
    // S23 Ultra story_line1_missing and story_asa_line1_missing, downscaled
    // to capture resolution. Recreate the Japanese under the translated strip.
    constexpr int w=1544,h=720;
    const Rect v{132,0,1280,h};
    const auto t=Clock::now();
    for(bool asa:{false,true}){
        std::vector<uint8_t> data(w*h*4,255);
        FrameView frame{data,w,h,w*4};
        auto paint=[&](Rect r,int level){
            for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
                std::fill_n(data.data()+4*(w*y+x),3,uint8_t(level));
        };
        auto ink=[&](Rect r){
            for(int x=r.x;x<r.right();x+=6)paint({x,r.y,2,r.h},245);
            paint({r.right()-2,r.y,2,r.h},245);
        };
        paint({0,0,w,h},48);
        const int width=asa?192:345;
        const Rect lower{(w-width)/2,637,width,26};
        ink(lower);
        check(mobileSubtitlePill(frame.copy(),v).w==width+24,"isolated line matches logged movie crop");
        // Center-crop the ASA scene to 16:9. Start with just a movie strip
        // so the incoming nameplate must also end the movie-gap hold.
        FrameView centered{frame.bytes.subspan(v.x*4),v.w,h,frame.rowStride};
        MobileEngine previousMovie({DisplayMode::AutoRoute});
        if(asa)check(previousMovie.ingestFrame(centered,t).subtitlePill,"16:9 movie before dialogue");
        const Rect upper=asa?Rect{702,587,130,24}:Rect{597,586,171,25};
        ink(upper);
        ink({708,539,128,22});
        auto star=[&](int x,int y){
            paint({x-5,y-1,11,3},180);
            paint({x-1,y-5,3,11},180);
        };
        star(686,549);star(857,549);
        if(asa){
            auto image=centered.copy();
            auto view=image.rect();
            SceneRouter router;
            check(!image.hasAdvanceDiamond(view,false) && touchStory(image,view) &&
                  !mobileSubtitlePill(image,view).w && router.classify(image,view)==SceneKind::Story &&
                  !router.provisional(),"16:9 ASA without diamond has a definite story anchor");
            check(SceneRouter::anchors(image,view,LayoutProfile::touchOnly())==SceneKind::Story &&
                  SceneRouter::anchors(image,view,LayoutProfile::hybrid())==SceneKind::Story &&
                  SceneRouter::anchors(image,view,LayoutProfile::keyboardOnly())==SceneKind::Unknown,
                  "touch plate without diamond is isolated from keyboard-only detection");
            addKeycaps(image,hud::key::home);
            FrameAnalysis facts;
            auto home=facts.borrow(image);
            auto noMovie=LayoutProfile::touchOnly();
            noMovie.movie=false;
            check(guideLayout(home,view)==GuideLayout::Home && !touchStory(home,view) &&
                  SceneRouter::anchors(home,view)==SceneKind::MenuPopup,"mixed Home strip still vetoes ASA");
            check(SceneRouter::anchors(home,view,LayoutProfile::touchOnly())==SceneKind::Story &&
                  SceneRouter::anchors(home,view,LayoutProfile::hybrid())==SceneKind::Story &&
                  SceneRouter::anchors(home,view,noMovie)==SceneKind::Story,
                  "ASA dialogue survives Home keycaps independently of movie support");
            previousMovie.ingestFrame(centered,t+100ms);
            auto story=previousMovie.ingestFrame(centered,t+600ms);
            check(story.scene==SceneKind::Story && !story.ui && story.ticket && !story.ocrRegion.w &&
                  story.firstLine.w && story.secondLine.w,"16:9 ASA ends movie hold before the diamond arrives");
        }
        const MobileOptions opts{DisplayMode::AutoRoute,{63,0,63,0},16./9};
        auto verify=[&](bool speaker){
            MobileEngine engine(opts);
            engine.loadGlossary("鹿目まどか => 카나메 마도카\n鹿目タツヤ => 카나메 타츠야");
            auto start=engine.ingestFrame(frame,t);
            auto d=engine.ingestFrame(frame,t+500ms);
            check(start.scene==SceneKind::Story && !start.ocrRegion.w,"S23 story vetoes movie crop");
            check(!d.ui && d.ticket && !d.ocrRegion.w && d.firstLine.w && d.secondLine.w,
                  "S23 two-line story uses full frame");
            if(!speaker)return;
            const MobileBox rows[]={{asa?"鹿目タツヤ":"鹿目まどか",{708,539,128,22}},
                {asa?"あ～さっ！":"仁美ちゃんに",{double(upper.x),double(upper.y),double(upper.w),double(upper.h)}},
                {asa?"あ～さっ！":"またラブレターが届いたよ",{double(lower.x),637,double(width),26}}};
            auto batch=engine.ingestOcr(d.ticket,rows);
            check(batch.requests.size()==1 && batch.requests[0].input==rows[0].text+"："+rows[1].text+"\n"+rows[2].text,
                  "S23 speaker and both lines reach translation");
        };
        verify(true); // No advance marker yet.
        paint({670,528,208,42},48);
        star(1285,645);
        verify(false); // Diamond alone.
        paint({1275,635,20,20},48);
        for(int i=0;i<5;++i){
            const int cx=w-63-scaledInt(104+124*i,h,1080);
            for(int y=49;y<64;++y)for(int x=cx-2;x<=cx+2;++x){
                auto p=data.data()+4*(w*y+x);
                p[0]=240;p[1]=200;p[2]=120;
            }
        }
        verify(false); // Five buttons relative to the safe edge.
    }
}
void ocrVariants(){
    BattleFrame scene(1920);
    auto& f=scene.f;
    const auto v=f.rect();
    Blocks table{
        {BlockKind::Ui,{110,220,140,30},L"攻撃力",{}},
        {BlockKind::Ui,{410,220,130,30},L"９９９％",{}},
        {BlockKind::Ui,{110,270,140,30},L"防御力",{}},
        {BlockKind::Ui,{410,270,130,30},L"５，０００",{}}};
    ui_detail::isolateCells(f,table);
    check(table[0].leading && table[2].leading,"full-width values preserve both table labels");
    for(auto text:{L"挑戦可能 10/10",L"挑戦可能　１０／１０"}){
        Blocks attempts{{BlockKind::Ui,{100,500,140,30},text,{}}};
        scene.paint({100,504,76,22});
        scene.paint({184,504,56,22});
        ui_detail::isolateCells(f,attempts);
        check(attempts.front().ja==L"挑戦可能" && attempts.front().box.right()<=184,
              "spaced fraction stays outside erase bounds");
    }
    Blocks guide{{BlockKind::Ui,{650,1020,310,31},L"ｶﾞﾁｬﾍﾟｰｼﾞ",{}}};
    splitGuides(f,v,guide);
    check(guide.size()==1 && guide.front().ja==L"ｶﾞﾁｬﾍﾟｰｼﾞ","halfwidth voicing does not split a guide");
    Block multi{BlockKind::Ui,{100,200,200,100},L"目記憶の光（物語）",{},{Rect{100,200,190,34},Rect{100,260,200,40}}};
    ui_detail::inset(multi,125);
    check(multi.lines==std::vector{Rect{125,200,165,34},Rect{125,260,175,40}},"icon inset keeps both baselines");
}

void touchRoster(){
    BattleFrame scene;
    const auto t=Clock::time_point{}+5s;
    auto stripe=[&](Rect r,uint32_t color){
        for(int i=r.x;i<r.right();i+=6)scene.paint({i,r.y,3,r.h},color);
    };
    std::vector<MobileBox> source;
    for(int i=0;i<5;++i){
        int y=234+136*i;
        stripe({1473,y-10,156,20},0xfff2e0a8);
        stripe({1472,y+21,88,19},0xffeeeeee);
        scene.paint({1470,y+49,287,6},0xffefddaa);
        source.push_back({i==1?"ストラーダ・":"かこのキオク",{1460.,double(y-24),182.,48.}});
        source.push_back({i==1?"環いろは":"夏目かこ",{1464.,double(y+9),112.,45.}});
    }
    stripe({1630,360,80,20},0xfff2e0a8);
    scene.paint({1716,368,27,1},0xfff2e0a8);
    stripe({1748,360,25,20},0xfff2e0a8);
    MobileEngine engine({DisplayMode::AutoRoute,{94,0,0,0},16./9});
    engine.ingestFrame(scene.input(),t);
    auto id=engine.ingestFrame(scene.input(),t+400ms).ticket;
    auto batch=engine.ingestOcr(id,source);
    if(!batch.requests.empty())batch=engine.complete(id,std::vector<std::string>(batch.requests.size(),"번역"));
    check(batch.captions.size()==10,"roster appears without the late advance button");
    for(int i=0;i<5;++i){
        auto& title=batch.captions[i*2];
        auto& name=batch.captions[i*2+1];
        check(title.singleLine && name.singleLine && title.leading && name.leading &&
              title.placement.bottom()<name.placement.y && title.erase.x>=1470 && name.erase.x>=1470 &&
              title.inkHeight>=18 && name.inkHeight>=18 && name.eraseBottom>0 &&
              name.erase.bottom()<283+136*i,"measured roster protects portrait and progress");
        if(i==1)check(title.text.source=="ストラーダ・フトゥーロ" && title.erase.right()>=1770,
                      "long vowel stroke extends gold title to final character");
    }
    scene.paint({1530,947,400,87},0xffbb9966);
    stripe({1694,972,72,34},0xfffefefe);
    auto next=engine.ingestFrame(scene.input(),t+900ms);
    check(!next.clear && next.hudChanged && next.hudBlocks.size()==11 && next.hudBlocks.back().ko==L"다음",
          "late gold advance button joins all ten roster labels");
    check(!engine.ingestFrame(scene.input(),t+1100ms).hudChanged,"unchanged next button stays quiet");
}

void mobileHomeSequence(){
    BattleFrame home;
    auto& f=home.f;
    const auto t=Clock::time_point{}+10s;
    addKeycaps(f,hud::key::corridor);
    check(guideLayout(f,f.rect())==GuideLayout::Corridor,"synthetic desktop corridor");
    const MobileOptions opts{DisplayMode::AutoRoute,{94,0,0,0},16./9};
    MobileEngine autoUi(opts);
    auto first=autoUi.ingestFrame(home.input(),t);
    check(first.scene==SceneKind::MenuPopup && first.ui,"mobile ignores keyboard corridor");
    auto ticket=autoUi.ingestFrame(home.input(),t+400ms).ticket;
    auto empty=autoUi.ingestOcr(ticket,{},t+400ms);
    check(empty.captions.empty() && empty.requests.empty(),"no synthetic movement or found-items navigation");

    MobileEngine engine(opts);
    std::vector<MobileBox> navigation;
    for(auto [x,label]:{std::pair{300,"光の間"},{1050,"ユニオン"},{1700,"クエスト"}}){
        for(int dx=0;dx<160;dx+=8)home.paint({x+dx,945,4,38});
        navigation.push_back({label,{double(x),945,160,38}});
    }
    engine.ingestFrame(home.input(),t);
    auto d=engine.ingestFrame(home.input(),t+400ms);
    auto request=engine.ingestOcr(d.ticket,navigation,t+401ms);
    check(!request.requests.empty(),"touch navigation identified");
    auto done=engine.complete(d.ticket,std::vector<std::string>(request.requests.size(),"번역"),t+420ms);
    check(done.captions.size()==3 && !done.json().contains("이동") && !done.json().contains("발견한 것"),
          "touch navigation never adds desktop slots");
    for(int i=1;i<=56;++i){
        home.paint({100,0,90,1080},i%2?0xffeeeeee:BattleFrame::dark);
        home.paint({640,220,680,580},i%2?0xff777777:BattleFrame::dark);
        for(int x=460;x<750;x+=8)home.paint({x,886,4,43});
        auto observed=engine.ingestFrame(home.input(),t+420ms+i*200ms);
        check(!observed.clear && !observed.ticket && !observed.hudChanged && observed.ui,
              "posted home survives 11 seconds of portrait, side and adjacent stroke animation");
    }
    home.paint({300,945,160,38},BattleFrame::dark);
    auto retired=engine.ingestFrame(home.input(),t+12s);
    check(!retired.clear && retired.hudChanged && retired.hudBlocks.size()==2 && retired.nextDueMs>=0,
          "retire only the vanished label and schedule a refresh");

    MobileEngine blocked(opts);
    blocked.ingestFrame(home.input(),t);
    d=blocked.ingestFrame(home.input(),t+400ms);
    check(!blocked.ingestOcr(d.ticket,navigation,t+401ms).requests.empty(),"blocked UI has requests");
    blocked.setUiRetry(d.ticket,0);
    auto partial=blocked.completeUi(d.ticket,{},UiStatus::Partial,t+410ms);
    check(!partial.replace && partial.nextDueMs<0,"no-progress partial parks the static UI");
    for(int i=1;i<=12;++i){
        auto observed=blocked.ingestFrame(home.input(),t+i*2s);
        check(!observed.clear && !observed.ticket && observed.nextDueMs<0,"blocked UI never reissues OCR");
    }
}

void homeBeforeNavigation(){
    BattleFrame scene(1544,720);
    FrameAnalysis facts;
    for(int inset:{0,63}){
        const Rect safe{0,0,1544-inset,720};
        auto f=facts.borrow(scene.f,LayoutProfile::touchOnly(),safe);
        for(bool timer:{false,true}){
            Blocks rows{{BlockKind::Ui,{1198,238,132,31},L"3章スタート",{}},
                        {BlockKind::Ui,{1216,161,164,54},L"そマ",{}}};
            if(timer)rows.push_back({BlockKind::Ui,{225,286,77,27},L"あと13日",{}});
            finishUi(f,safe,rows,false);
            auto chapter=std::ranges::find(rows,L"3章スタート",&Block::ja);
            check(chapter!=rows.end() && chapter->singleLine==timer &&
                  (std::ranges::find(rows,L"そマ",&Block::ja)==rows.end())==timer,
                  "a chapter alone cannot trigger early home logo filtering");
        }
    }
}

void homePanelPublication(){
    const auto t=Clock::time_point{}+5s;
    BattleFrame scene(1544,720);
    std::vector<MobileBox> rows;
    auto add=[&](std::string text,int x,int y,int w,int h){
        for(int i=0;i<w;i+=8)scene.paint({x+i,y,4,h});
        rows.push_back({std::move(text),{double(x),double(y),double(w),double(h)}});
    };
    add("光の間",210,665,64,20);
    add("ショップ",732,665,80,20);
    add("パーティ",1086,665,80,20);
    MobileEngine engine({DisplayMode::AutoRoute,{},16./9});
    auto step=[&](auto delta){return engine.ingestFrame(scene.input(),t+delta);};
    auto publish=[&](uint64_t id,auto delta){
        auto batch=engine.ingestOcr(id,rows,t+delta);
        if(batch.requests.empty())return batch;
        return engine.complete(id,std::vector<std::string>(batch.requests.size(),"번역"),t+delta);
    };
    step(0ms);
    auto initial=step(400ms);
    engine.deferOcr(initial.ticket,2000,t+430ms);
    for(int i=1;i<=6;++i)check(!step(430ms+i*320ms).ticket,"cooling detector does not issue UI work");
    auto ready=step(2430ms);
    check(ready.ticket && publish(ready.ticket,2440ms).captions.size()==3,"home links after detector recovery");
    for(int i=0;i<6;++i)add("中央パネルの説明"+std::to_string(i),412,160+i*60,720,25);
    for(int i=0;i<3;++i){
        auto d=step(4s+i*200ms);
        check(!d.ticket && !d.clear,"panel growth preserves the visible links while settling");
    }
    auto refresh=step(4600ms);
    check(refresh.ticket && !refresh.clear,"settled six-row panel issues a refresh");
    auto result=publish(refresh.ticket,4610ms);
    for(int i=0;i<6;++i){
        check(result.replace && std::ranges::count_if(result.captions,[&](const MobileCaption& c){
            return c.text.source==rows[3+i].text && !c.text.target.empty() && c.placement.y==160+i*60;
        })==1,"all six long home panel rows survive publication");
    }
}

void battleProviderDelay(){
    const auto t=Clock::time_point{}+5s;
    BattleFrame scene;
    scene.anchors(scene.f.rect());
    scene.title(centeredView(scene.f.rect()));
    MobileEngine engine({DisplayMode::AutoRoute,{},16./9});
    auto step=[&](auto delta){return engine.ingestFrame(scene.input(),t+delta);};
    const std::array label{MobileBox{"未知の魔法",{1050,174,216,38}}};
    auto first=step(0ms);
    engine.deferOcr(first.ticket,2000,t);
    scene.slots(1);
    auto other=step(200ms);
    check(other.battleCrop && other.battleCrop->band==BattleHud::Band::Effect,
          "cooling title does not block a different detector shape");
    engine.cancel(other.ticket);
    scene.paint({294,784,176,23},BattleFrame::dark);
    check(!step(1999ms).ticket,"no repeated title work during detector cooldown");
    auto confirm=step(2s);
    check(engine.ingestOcr(confirm.ticket,label,t+2s).requests.empty(),"first title observation");
    auto request=[&](auto delta){
        auto d=step(delta);
        check(d.ticket && engine.ingestOcr(d.ticket,label,t+delta).requests.size()==1,"title retry eligible");
        return d.ticket;
    };
    auto fail=[&](auto delta,int delay,bool attempted){
        auto ticket=request(delta);
        engine.setUiRetry(ticket,delay,attempted);
        auto out=engine.completeUi(ticket,{},UiStatus::Partial,t+delta+50ms);
        check(out.nextDueMs==delay,"provider deadline measured from completion");
    };
    fail(2200ms,2000,true);
    scene.paint({810,145,36,22}); // same title, changed crop background
    for(int i=1;i<=6;++i)check(!step(2250ms+i*320ms).ticket,"503 does not spend budget before provider recovery");
    check(!step(4249ms).ticket,"cooldown lasts through final millisecond");
    for(int i=0;i<4;++i)fail(4250ms+i*400ms,350,i!=1);
    fail(5850ms,4000,true);
    check(!step(9899ms).ticket,"429 extended cooldown");
    auto recovered=request(9900ms);
    engine.complete(recovered,std::array<std::string,1>{"미지의 마법"},t+9910ms);
    check(step(10s).hudChanged,"suppressed requests did not exhaust translation retries");
}

void retryAndReplacement(){
    const auto t=Clock::time_point{}+5s;
    BattleFrame scene;
    auto stripe=[&](int x,int y,int w=146,int h=32){
        for(int dx=0;dx<w;dx+=8)scene.paint({x+dx,y,4,h});
    };
    auto disappear=[&](int i){scene.paint({220+300*i,946,150,32},BattleFrame::dark);};
    std::vector<MobileBox> rows;
    for(int i=0;i<7;++i){
        stripe(220+300*i,946);
        rows.push_back({i==0?"光の間":i==1?"ユニオン":"魔法少女"+std::to_string(i),{220.+300*i,946,150,32}});
    }
    const MobileOptions opts{DisplayMode::AutoRoute,{},16./9};
    MobileEngine engine(opts);
    engine.ingestFrame(scene.input(),t);
    auto d=engine.ingestFrame(scene.input(),t+400ms);
    auto batch=engine.ingestOcr(d.ticket,rows);
    check(batch.requests.size()==7,"seven independently keyed labels");
    engine.setUiRetry(d.ticket,2000);
    auto failed=engine.completeUi(d.ticket,{},UiStatus::Partial,t+450ms);
    check(!failed.replace && failed.nextDueMs==2000,"empty transient batch carries provider deadline");
    auto early=engine.ingestFrame(scene.input(),t+2449ms);
    check(!early.ticket && early.nextDueMs==1,"no repeated OCR before HTTP cooldown");
    auto retry=engine.ingestFrame(scene.input(),t+2450ms);
    check(retry.ticket && retry.reuseUi && !retry.needsOcr(),"stationary network retry reuses validated geometry");
    auto again=engine.ingestOcr(retry.ticket,{});
    check(again.requests.size()==7,"all failed inputs remain eligible");
    engine.setUiRetry(retry.ticket,4000);
    auto one=engine.completeUi(retry.ticket,std::array{IndexedReply{0,"번역"}},UiStatus::Partial,t+2500ms);
    check(one.nextDueMs==4000 && one.replace,"one success does not bypass provider backoff");
    check(!engine.ingestFrame(scene.input(),t+3400ms).ticket,"no suppressed 900ms retry");
    auto remaining=engine.ingestFrame(scene.input(),t+6500ms);
    auto rest=engine.ingestOcr(remaining.ticket,{});
    check(remaining.reuseUi && rest.requests.size()==6 &&
          std::ranges::none_of(rest.requests,[&](const MobileRequest& q){return q.input==batch.requests[0].input;}),
          "retry sends only the remaining failed labels");
    engine.complete(remaining.ticket,std::vector<std::string>(6,"번역"),t+6510ms);
    check(!engine.ingestFrame(scene.input(),t+12s).ticket,"recovered static UI parks after success");

    // The navigation is unchanged while a new writing surface arrives.
    scene.paint({480,260,1350,455},0xff484848);
    for(int i=0;i<6;++i)stripe(560,280+i*70,1080,32);
    for(int i=0;i<3;++i){
        auto step=engine.ingestFrame(scene.input(),t+13s+i*200ms);
        check(!step.clear && !step.ticket,"new home panel settles without clearing navigation");
    }
    auto refresh=engine.ingestFrame(scene.input(),t+13600ms);
    check(refresh.ticket && !refresh.clear && refresh.needsOcr(),"new multiline home panel receives a refresh");
    scene.paint({560,280,1080,32},0xff484848);
    check(!engine.ingestFrame(scene.input(),t+13700ms,false).clear,"latest panel revision keeps the old layer");
    auto candidate=rows;
    candidate.push_back({"新規のお知らせ",{560,280,1080,32}});
    rejectsStale([&]{engine.ingestOcr(refresh.ticket,candidate);},"reject only the stale refresh candidate");
    for(int i=0;i<3;++i){
        disappear(i);
        auto step=engine.ingestFrame(scene.input(),t+14s+i*200ms);
        check(!step.ticket && !step.clear && step.hudChanged && step.hudBlocks.size()==size_t(6-i) &&
              step.nextDueMs==(i==0?500:400),"label loss restarts settle while preserving the 900ms start floor");
    }
    check(!engine.ingestFrame(scene.input(),t+14799ms).ticket &&
          engine.ingestFrame(scene.input(),t+14800ms).ticket,"quiet interval follows last label retirement");
}

void mobilePopupLifecycle(){
    // A fixed guide is intentionally omitted from replacement OCR. It
    // must still retire immediately while an unrelated provider retries.
    for(bool missing:{false,true}){
        Capture f;
        auto paint=[&](Rect r,bool enabled,int dx,int dy){
            for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
                std::fill_n(&f.data[(960*y+x)*4],3,uint8_t(enabled && ((x-r.x)/dx+(y-r.y)/dy)%2?210:64));
        };
        const Rect label{640,508,100,20},card{172,164,153,110};
        paint(label,true,3,3);
        MobileEngine engine({DisplayMode::AutoRoute});
        auto step=[&](int ms){return engine.ingestFrame(f.view,f.t+std::chrono::milliseconds(ms));};
        const std::array rows{MobileBox{"魔法少女",{640,508,100,20}}};
        step(0);
        auto ticket=step(400).ticket;
        check(engine.ingestOcr(ticket,rows).requests.size()==1,"guide fixture");
        engine.complete(ticket,std::array{std::string("마법소녀")},f.t+410ms);
        paint(card,true,13,9);
        check(!step(700).ticket && !step(1000).ticket,"popup settles with guide still published");
        auto first=step(1400);
        check(first.needsOcr() && !first.clear,"popup refresh retains published guide");
        if(!missing){
            const std::array replacement{MobileBox{"新しい魔法",{180,183,135,24}}};
            auto request=engine.ingestOcr(first.ticket,replacement);
            check(request.requests.size()==1 && request.identity.size()==1,"replacement omits the guide");
            engine.setUiRetry(first.ticket,4000);
            auto failed=engine.completeUi(first.ticket,{},UiStatus::Partial,f.t+1410ms);
            check(!failed.replace && failed.nextDueMs==4000,"failed refresh preserves display");
            auto waiting=step(1550);
            check(!waiting.ticket && !waiting.clear && waiting.nextDueMs==3860,
                  "same popup cannot bypass provider deadline");
            paint(label,false,3,3);
            auto loss=step(1700);
            check(loss.clear || (loss.hudChanged && loss.snapshot().captions.empty()),
                  "old guide retired before unrelated retry");
            continue;
        }
        check(engine.ingestOcr(first.ticket,rows,f.t+1410ms).replace,"missed popup retains cached guide");
        int retries=0;
        for(int ms=1600;ms<=31600;ms+=200){
            auto d=step(ms);
            check(!d.clear,"stationary guide survives popup miss");
            if(!d.ticket)continue;
            ++retries;
            engine.ingestOcr(d.ticket,rows,f.t+std::chrono::milliseconds(ms));
        }
        check(retries==1 && step(31800).nextDueMs==-1,"missed popup exhausts one retry over thirty seconds");
        // A stays visible while another, disconnected card B is translated.
        // Republishing B must retain A's quiet image and rejection state.
        paint({631,164,153,110},true,13,9);
        step(32000);step(32200);
        auto second=step(32600);
        check(second.needsOcr(),"new popup B still eligible beside exhausted A");
        auto b=engine.ingestOcr(second.ticket,std::array{rows.front(),MobileBox{"星の記憶",{650,183,110,24}}});
        check(b.requests.size()==1,"independent popup B request");
        engine.complete(second.ticket,std::array{std::string("별의 기억")},f.t+32610ms);
        check(step(33000).nextDueMs==-1 && step(33200).nextDueMs==-1,"B does not rearm stationary A");
        paint(card,false,13,9);
        step(33400);step(33600);
        paint(card,true,13,9);
        step(33800);step(34000);step(34200);
        check(step(34400).needsOcr(),"confirmed vacancy rearms A after B publication");
    }
}

void mobileFailedGrowth(){
    for(int delayMs:{0,4000}){
        Capture f;
        MobileEngine engine({DisplayMode::AutoRoute});
        auto step=[&](int ms){return engine.ingestFrame(f.view,f.t+std::chrono::milliseconds(ms));};
        auto stripes=[&](int x,bool horizontal){
            for(int y=508;y<528;++y)for(int i=x;i<x+100;++i)
                std::fill_n(&f.data[(y*960+i)*4],3,uint8_t(((horizontal?y:i)/3)%2?255:64));
        };
        stripes(420,false);
        step(0);
        auto first=step(400);
        engine.ingestOcr(first.ticket,std::array{MobileBox{"少女の記憶",{420,508,100,20}}});
        engine.complete(first.ticket,std::array{std::string("기억")},f.t+410ms);
        // These stripes light the original guide's neighbor probes forever.
        stripes(520,false);
        step(700);step(1000);
        auto refresh=step(1400);
        check(refresh.needsOcr() && !refresh.clear,"guide growth triggers refresh");
        auto batch=engine.ingestOcr(refresh.ticket,std::array{MobileBox{"新しい魔法",{520,508,100,20}}});
        check(batch.requests.size()==1 && batch.identity.size()==1,"unrelated replacement only");
        engine.setUiRetry(refresh.ticket,delayMs);
        auto failed=engine.completeUi(refresh.ticket,{},UiStatus::Partial,f.t+1410ms);
        check(!failed.replace,"growth failure keeps displayed guide");
        for(int elapsed=100;elapsed<=(delayMs?3900:30000);elapsed+=100){
            auto d=step(1410+elapsed);
            check(!d.ticket && !d.clear && d.nextDueMs==(delayMs?delayMs-elapsed:-1),
                  "repeated published growth cannot bypass provider parking or delay");
        }
        if(delayMs){
            check(!step(5409).ticket,"provider waits full four seconds");
            auto resume=step(5410);
            check(resume.ticket && resume.reuseUi && engine.ingestOcr(resume.ticket,{}).requests.size()==1,
                  "growth retry reuses observed rows at deadline");
        }else{
            stripes(520,true);
            step(31600);
            check(step(32000).needsOcr(),"fresh ink on parked replacement wakes OCR");
        }
    }
}

enum class ParkedRead { Same, Jitter, Omitted, Blank, NewText, Duplicate };
void mobileParkedSibling(ParkedRead read){
    Capture f;
    MobileEngine engine({DisplayMode::AutoRoute});
    std::array boxes{MobileBox{"少女の記憶",{150,200,96,24}},MobileBox{"星の記憶",{400,200,96,24}},
                     MobileBox{"新しい魔法",{610,200,96,24}}};
    auto stripe=[&](int x,bool horizontal){
        for(int y=200;y<224;++y)for(int i=x;i<x+96;++i)
            std::fill_n(&f.data[(y*960+i)*4],3,uint8_t(((horizontal?y:i)/3)%2?255:64));
    };
    stripe(150,false);
    stripe(400,false);
    if(read!=ParkedRead::Blank)stripe(610,false);
    engine.ingestFrame(f.view,f.t);
    auto id=engine.ingestFrame(f.view,f.t+400ms).ticket;
    auto batch=engine.ingestOcr(id,boxes);
    check(batch.requests.size()==3,"three independently parked rows");
    std::vector<IndexedReply> replies;
    for(size_t i=0;i<3;++i)if(batch.requests[i].input!=boxes[2].text)replies.push_back({i,"번역"});
    engine.setUiRetry(id,0);
    engine.completeUi(id,replies,UiStatus::Partial,f.t+410ms);
    stripe(150,true);
    engine.ingestFrame(f.view,f.t+1s);
    auto refresh=engine.ingestFrame(f.view,f.t+1400ms);
    boxes[0].text="少女の秘密";
    auto detected=std::vector<MobileBox>(boxes.begin(),boxes.end());
    if(read==ParkedRead::Jitter)detected[2].bounds.x=611;
    if(read==ParkedRead::Omitted || read==ParkedRead::Blank){
        detected.pop_back();
        engine.ingestFrame(f.view,f.t+1405ms,false);
    }
    if(read==ParkedRead::NewText)detected[2].text="新しい世界";
    if(read==ParkedRead::Duplicate)detected.push_back({boxes[2].text,{752,200,96,24}});
    auto sibling=engine.ingestOcr(refresh.ticket,detected);
    if(read==ParkedRead::Blank){
        check(sibling.identity.size()==2 && sibling.requests.size()==1,"flat pixels cannot restore a phantom obstacle");
        return;
    }
    if(read==ParkedRead::NewText || read==ParkedRead::Duplicate){
        check(sibling.requests.size()==2 &&
              std::ranges::find(sibling.requests,detected.back().text,&MobileRequest::input)!=sibling.requests.end(),
              "different text or another slot is not blocked by a parked label");
        return;
    }
    check(sibling.identity.size()==3 && sibling.requests.size()==1 && sibling.requests[0].input==boxes[0].text,
          read==ParkedRead::Jitter?"one pixel of OCR jitter must not resubmit a parked label":
          read==ParkedRead::Omitted?"unchanged ink keeps an omitted label parked and tracked":
          "sibling change cannot resubmit parked label");
    auto result=engine.complete(refresh.ticket,std::array{std::string("비밀")},f.t+1410ms);
    check(result.captions.size()==3 && result.captions.back().text.target.empty(),
          "republication preserves parked obstacle");
    auto quiet=engine.ingestFrame(f.view,f.t+1800ms);
    check(!quiet.ticket && quiet.nextDueMs==-1,"sibling publication remains parked");
    stripe(610,true);
    auto changed=engine.ingestFrame(f.view,f.t+2s);
    check(changed.nextDueMs==400,"first changed frame starts the replacement deadline");
    auto next=engine.ingestFrame(f.view,f.t+2400ms);
    check(next.needsOcr(),"parked label change schedules fresh OCR after a missed or jittered read");
    auto retry=engine.ingestOcr(next.ticket,boxes);
    check(retry.requests.size()==1 && retry.requests.front().input==boxes[2].text,
          "changed ink unblocks even identical OCR text");
}

void mobileParkedOcrRace(){
    enum class Read { Omitted, Deferred, Covered };
    for(auto read:{Read::Omitted,Read::Deferred,Read::Covered}){
        const bool deferred=read==Read::Deferred;
        Capture f;
        MobileOptions options{DisplayMode::AutoRoute};
        options.deferCommit=deferred;
        MobileEngine engine(options);
        auto step=[&](int ms,bool available=true){
            return engine.ingestFrame(f.view,f.t+std::chrono::milliseconds(ms),available);
        };
        auto stripe=[&](int x,bool horizontal){
            for(int y=200;y<224;++y)for(int i=x;i<x+96;++i)
                std::fill_n(&f.data[(y*960+i)*4],3,uint8_t(((horizontal?y:i)/3)%2?255:64));
        };
        std::array boxes{MobileBox{"少女の記憶",{150,200,96,24}},MobileBox{"星の記憶",{350,200,96,24}},
                         MobileBox{"新しい魔法",{610,200,96,24}},MobileBox{"星の世界",{780,200,96,24}}};
        for(int x:{150,350,610,780})stripe(x,false);
        step(0);
        auto first=step(400).ticket;
        auto batch=engine.ingestOcr(first,boxes,f.t+405ms);
        check(batch.requests.size()==4,"four independent labels before parked OCR race");
        std::vector<IndexedReply> replies;
        for(size_t i=0;i<batch.requests.size();++i)if(batch.requests[i].input!=boxes[2].text)
            replies.push_back({i,"번역"});
        engine.setUiRetry(first,0);
        engine.completeUi(first,replies,UiStatus::Partial,f.t+410ms);
        if(deferred)engine.commit(first);

        stripe(150,true);
        step(1000);
        auto refresh=step(1450);
        check(refresh.needsOcr(),"changed sibling starts fresh OCR");
        stripe(610,true);
        auto loss=step(1550,false);
        check(loss.hudChanged && !loss.clear && !loss.cancelledTicket,
              "parked label retires while sibling OCR is outstanding");
        boxes[0].text="少女の秘密";
        if(read==Read::Covered){
            // A transient change can revert before submission. The full
            // detection now validates against the latest frame.
            stripe(610,false);
            step(1560,false);
            auto covered=engine.ingestOcr(refresh.ticket,boxes,f.t+1570ms);
            check(covered.requests.size()==2,"full OCR can resolve both changed regions");
            auto done=engine.complete(refresh.ticket,std::array{std::string("비밀"),std::string("마법")},f.t+1600ms);
            check(done.nextDueMs==-1 && !step(3000).ticket,"validated coverage needs no additional pass");
            continue;
        }
        const std::array omitted{boxes[0],boxes[1],boxes[3]};
        auto sibling=engine.ingestOcr(refresh.ticket,omitted,f.t+1570ms);
        check(sibling.identity.size()==3 && sibling.requests.size()==1 && sibling.requests[0].input==boxes[0].text,
              "sibling OCR omits the changed parked region");
        auto staged=engine.complete(refresh.ticket,std::array{std::string("비밀")},f.t+1600ms);
        check(staged.nextDueMs==750,"omitted unparked label keeps the next scan deadline");
        if(deferred){
            check(step(1650,false).nextDueMs==-1,"parked rescan remains private until commit");
            engine.commit(refresh.ticket);
        }
        for(int ms:{1700,1800,1900,2000,2100,2200,2349}){
            auto d=step(ms);
            check(!d.ticket && d.nextDueMs==2350-ms,"quiet frames preserve the one follow-up");
        }
        auto next=step(2350);
        check(next.needsOcr(),"missed unparked region receives a fresh scan");
        boxes[2].text="新しい世界";
        auto recovered=engine.ingestOcr(next.ticket,boxes,f.t+2360ms);
        check(recovered.requests.size()==1 && recovered.requests.front().input==boxes[2].text,
              "only the missed row requires translation");
        engine.complete(next.ticket,std::array{std::string("새 세계")},f.t+2370ms);
        if(deferred)engine.commit(next.ticket);
        auto settled=step(4000);
        check(!settled.ticket && settled.nextDueMs==-1,"successful recovery consumes the rescan");
    }
}

void mobileParkedRows(){
    for(bool partial:{false,true}){
        Capture f;
        MobileEngine engine({DisplayMode::AutoRoute});
        auto stroke=[&](int x,bool horizontal){
            for(int y=200;y<224;++y)for(int i=x;i<x+96;++i)
                std::fill_n(&f.data[(y*960+i)*4],3,uint8_t(((horizontal?y:i)/3)%2?255:64));
        };
        stroke(400,false);
        stroke(610,false);
        std::array detections{MobileBox{"少女の記憶",{400,200,96,24}},MobileBox{"新しい魔法",{610,200,96,24}}};
        engine.ingestFrame(f.view,f.t);
        auto id=engine.ingestFrame(f.view,f.t+400ms).ticket;
        auto batch=engine.ingestOcr(id,detections);
        check(batch.requests.size()==2,"park fixture has independent detections");
        engine.setUiRetry(id,0);
        std::vector<IndexedReply> replies;
        if(partial)replies.push_back({0,"번역"});
        auto result=engine.completeUi(id,replies,UiStatus::Partial,f.t+405ms);
        check(result.replace==partial && result.nextDueMs==-1 && !engine.ingestFrame(f.view,f.t+5s).ticket,
              "unchanged failed detections stay parked");
        stroke(610,true);
        engine.ingestFrame(f.view,f.t+6s);
        auto next=engine.ingestFrame(f.view,f.t+6500ms);
        check(next.needsOcr(),"changed untranslated row rearms OCR");
        detections[1].text="新しい世界";
        auto changed=engine.ingestOcr(next.ticket,detections);
        check(std::ranges::find(changed.requests,detections[1].text,&MobileRequest::input)!=changed.requests.end(),
              "new text at parked position is translatable");
    }
}

void mobileStoryBaselines(){
    Capture f;
    const auto full=LayoutConfig{}.regions[1].pixels({0,0,960,540});
    const Rect quadrant{full.x,full.y,full.w/2,full.h/2};
    auto dot=[&](int cell,bool lit){
        const int x=quadrant.x+(cell*4+1)*quadrant.w/384;
        const int y=quadrant.y+quadrant.h/96;
        std::fill_n(&f.data[(y*960+x)*4],3,uint8_t(lit?255:64));
    };
    for(int cell=8;cell<16;++cell)dot(cell,true);
    MobileOptions options;
    options.deferCommit=true;
    MobileEngine engine(options);
    engine.ingestFrame(f.view,f.t);
    auto id=engine.ingestFrame(f.view,f.t+250ms).ticket;
    const std::array line{MobileBox{"魔法少女です。",{230,442,300,24}}};
    check(engine.ingestOcr(id,line).requests.size()==1,"gradual-change dialogue fixture");
    engine.complete(id,std::array{std::string("마법소녀")});
    auto previous=f.view.copy().hash(quadrant,true);
    for(int tick=0;tick<2;++tick){
        for(int i=0;i<2;++i){
            dot(8+tick*2+i,false);
            dot(30+tick*2+i,true);
        }
        auto current=f.view.copy().hash(quadrant,true);
        check(changedCells(previous,current)==4 && !Frame::changed(previous,current,true),"balanced four-cell step");
        previous=current;
        auto live=engine.ingestFrame(f.view,f.t+300ms+tick*50ms,false);
        check(live.clear==(tick==1),"lower signature accumulates changes across frames");
    }
    rejectsStale([&]{engine.commit(id);},"cumulative change rejects stale story commit");

    // Put the ink between columns of the broad signature. Only the
    // committed OCR line's higher-resolution samples can see it vanish.
    Capture local,blank;
    for(int x=230;x<302;++x){
        bool sampled=false;
        for(int i=0;i<192;++i)sampled|=x==quadrant.x+(2*i+1)*quadrant.w/384;
        if(!sampled)for(int y=443;y<460;++y)std::fill_n(&local.data[(y*960+x)*4],3,uint8_t(255));
    }
    check(local.view.copy().hash(quadrant,true)==blank.view.copy().hash(quadrant,true),"wide hash misses local loss");
    MobileEngine ink;
    ink.ingestFrame(local.view,f.t);
    auto shown=ink.ingestFrame(local.view,f.t+250ms);
    ink.ingestOcr(shown.ticket,line);
    ink.complete(shown.ticket,std::array{std::string("마법소녀")});
    check(!ink.ingestFrame(local.view,f.t+300ms).clear && ink.ingestFrame(blank.view,f.t+350ms).clear,
          "mobile revalidates displayed dialogue ink independently");

    for(bool beforeOcr:{false,true}){
        MobileEngine staged(options);
        staged.ingestFrame(local.view,f.t);
        auto pending=staged.ingestFrame(local.view,f.t+250ms);
        if(beforeOcr)staged.ingestFrame(blank.view,f.t+260ms,false);
        staged.ingestOcr(pending.ticket,line);
        staged.complete(pending.ticket,std::array{std::string("사라진 대사")});
        if(!beforeOcr)staged.ingestFrame(blank.view,f.t+300ms,false);
        rejectsStale([&]{staged.commit(pending.ticket);},"vanished local ink rejects deferred publication");
        rejectsStale([&]{staged.commit(pending.ticket);},"vanished ticket retired");
        auto again=staged.ingestFrame(local.view,f.t+650ms);
        auto request=staged.ingestOcr(again.ticket,line);
        check(request.requests.size()==1 && request.requests.front().context.empty(),
              "vanished dialogue writes neither cache nor history");
    }

    for(double jitter:{0.,1.}){
        const std::array pieces{MobileBox{"魔法",{230,442,60,24}},MobileBox{"少女",{300,442-2*jitter,60,24}},
                                MobileBox{"です。",{370,442-jitter,72,24}}};
        std::array order{0,1,2};
        do{
            MobileEngine reader;
            reader.ingestFrame(f.view,f.t);
            auto d=reader.ingestFrame(f.view,f.t+250ms);
            auto text=reader.ingestOcr(d.ticket,std::array{pieces[order[0]],pieces[order[1]],pieces[order[2]]});
            check(text.requests.size()==1 && text.requests.front().input=="魔法　少女　です。",
                  "dialogue fragments read left to right in all permutations");
        }while(std::next_permutation(order.begin(),order.end()));
    }
}

void mobileCommitFaults(){
    Capture f;
    MobileOptions opts{DisplayMode::AutoRoute};
    opts.deferCommit=true;
    MobileEngine engine(opts);
    auto step=[&](int ms){return engine.ingestFrame(f.view,f.t+std::chrono::milliseconds(ms));};
    const std::array rows{MobileBox{"魔法少女",{640,508,100,20}},MobileBox{"星の記憶",{670,194,110,24}}};
    step(0);
    auto ticket=step(400).ticket;
    engine.ingestOcr(ticket,std::span(rows).first(1));
    engine.complete(ticket,std::array{std::string("마법소녀")},f.t+410ms);
    engine.commit(ticket);
    for(int y=164;y<274;++y)for(int x=172;x<325;++x)
        if(((x-172)/13+(y-164)/9)%2)std::fill_n(&f.data[(y*960+x)*4],3,uint8_t(210));
    step(700);step(1000);
    ticket=step(1400).ticket;
    check(engine.ingestOcr(ticket,rows).requests.size()==1,"commit fixture has a write and unresolved popup");
    engine.complete(ticket,std::array{std::string("별의 기억")},f.t+1410ms);
    int failures=0;
    for(;;){
        failAllocationAfter=failures;
        try{
            engine.commit(ticket);
            failAllocationAfter=-1;
            break;
        }catch(const std::bad_alloc&){
            failAllocationAfter=-1;
            if(++failures>1024)throw;
            // The original observer and staged candidate must still be usable.
            auto d=step(1420);
            require(!d.clear && !d.hudChanged && !d.ticket && !d.cancelledTicket && d.nextDueMs==-1,
                    "failed commit leaked state");
        }
    }
    check(failures>0,"allocation faults exercised before atomic publication");
    rejectsStale([&]{engine.commit(ticket);},"recovered commit consumes ticket once");
    check(step(1600).nextDueMs==700,"failed preparations did not consume the popup retry");
    auto retry=step(2300);
    check(retry.needsOcr(),"unresolved popup receives its one retry");
    // Empty OCR input needs no detection buffer. Fail the first allocation
    // while applying the committed batch, then resubmit on the same ticket.
    failAllocationAfter=0;
    try{
        engine.ingestOcr(retry.ticket,{});
        failAllocationAfter=-1;
        throw std::runtime_error("cache allocation fault was not reached");
    }catch(const std::bad_alloc&){failAllocationAfter=-1;}
    auto cached=engine.ingestOcr(retry.ticket,rows);
    check(cached.requests.empty() && cached.captions.size()==2,"recovered publication preserves both cache entries");
    engine.commit(retry.ticket);
    check(step(2500).nextDueMs==-1 && !step(3400).ticket,"recovered retry exhausts only the original arrival");
}

void mobileStaging(){
    Capture f;
    MobileOptions options{DisplayMode::AutoRoute};
    options.deferCommit=true;
    MobileEngine engine(options);
    engine.ingestFrame(f.view,f.t);
    auto id=engine.ingestFrame(f.view,f.t+400ms).ticket;
    const std::array noise{MobileBox{"ABCD",{702,509,92,21}}};
    auto staged=engine.ingestOcr(id,noise,f.t+400ms);
    check(staged.requests.empty() && staged.captions.empty() && staged.nextDueMs==900,
          "touch guide noise still schedules empty verification");
    check(engine.ingestFrame(f.view,f.t+500ms,false).nextDueMs==-1,"staged verification stays private");
    rejects([&]{engine.setUiRetry(id,10);},"cannot reschedule staged result");
    rejects([&]{engine.complete(id,{});},"cannot complete staged result twice");
    engine.commit(id);
    check(engine.ingestFrame(f.view,f.t+500ms,false).nextDueMs==800,"commit releases staged verification");
}

void snapshotObstacles(){
    BattleFrame scene;
    std::vector<MobileBox> rows;
    for(int i=0;i<4;++i){
        int x=600+i*200;
        for(int dx=0;dx<144;dx+=8)scene.paint({x+dx,410,4,34});
        rows.push_back({"物語の記憶"+std::to_string(i),{double(x),410,144,34}});
    }
    MobileEngine engine({DisplayMode::AutoRoute,{},16./9});
    auto t=Clock::now();
    engine.ingestFrame(scene.input(),t);
    auto ticket=engine.ingestFrame(scene.input(),t+400ms).ticket;
    auto req=engine.ingestOcr(ticket,rows);
    check(req.requests.size()==4,"four obstacle fixture labels");
    engine.setUiRetry(ticket,0);
    std::vector<IndexedReply> replies;
    for(size_t i=0;i<4;++i)if(req.requests[i].input!=rows[3].text)replies.push_back({i,"번역"});
    auto original=engine.completeUi(ticket,replies,UiStatus::Partial,t+410ms);
    scene.paint({600,410,144,34},BattleFrame::dark);
    auto d=engine.ingestFrame(scene.input(),t+1200ms);
    auto partial=d.snapshot();
    check(d.hudChanged && partial.replace && partial.captions.size()==3 &&
          std::ranges::count_if(partial.captions,[](const MobileCaption& c){return c.text.target.empty();})==1,
          "incremental snapshot retains only live obstacles and captions");
    for(const auto& c:partial.captions){
        auto match=std::ranges::find_if(original.captions,[&](const MobileCaption& before){
            return c.text.source==before.text.source;
        });
        check(match!=original.captions.end() && match->erase==c.erase && match->placement==c.placement &&
              c.erase.w>c.placement.w,"same erase environment on initial and incremental publication");
    }
}

void resultGeometry(){
    for(auto [w,h,inset]:{std::tuple{2316,1080,0},{1544,720,0},{2316,1080,94},{1920,1440,0}}){
        OwnedFrame f(w,h);
        std::ranges::fill(f.data,0xff181818u);
        const Rect safe{inset,0,w-inset,h};
        const int width=std::min(w,h*16/9),height=std::min(h,w*9/16);
        const Rect v{(w-width)/2,(h-height)/2,width,height};
        check(resultView(f,safe)==v,"centered result projection");
        auto ink=[&](Rect r,uint32_t color){
            for(int y=r.y+1;y<r.bottom()-1;++y)for(int x=r.x;x<r.right();x+=3)
                f.data[size_t(y)*w+x]=color;
        };
        Blocks rows;
        for(int i=0;i<5;++i){
            int cy=498+i*272;
            auto title=hudBox(v,2336,cy-80,2770,cy-32);
            auto name=hudBox(v,2336,cy-24,2600,cy+24);
            ink(title,0xfff2e0a8);
            ink(name,0xffeeeeee);
            rows.push_back({BlockKind::Ui,title,L"魔法少女",{},{title}});
            rows.push_back({BlockKind::Ui,name,L"鹿目まどか",{},{name}});
        }
        check(foreground(f,safe).reward!=RewardPanel::Result,"five-person roster is not the book panel");
        splitResultLabels(f,safe,rows);
        for(int i=0;i<5;++i){
            auto& name=rows[2*i+1];
            int ceiling=v.y+scaledInt(536+i*272,v.h,2160);
            check(name.leading && name.eraseBottom>=name.box.bottom() && name.eraseBottom<ceiling &&
                  makeEraseEnv(f,safe).dirtyBounds(f,name,{}).bottom()<ceiling,"all five transparent EXP bars protected");
        }
        auto title=hudBox(v,920,590,1540,664),body=hudBox(v,930,730,2100,808);
        Blocks book{{BlockKind::Ui,title,L"記憶の光（物語）",{},{title}},
                    {BlockKind::Ui,body,L"もう何も恐くない",{},{body}}};
        finishUi(f,safe,book,false);
        check(book.size()==2 && book[0].box.x==v.x+scaledInt(1008,width,3840) &&
              book[1].box.x==v.x+scaledInt(1070,width,3840),"projected book title and body indents");
    }
}

void battleTargetAndLimits(){
    BattleFrame f;
    auto v=f.f.rect();
    f.anchors(v);
    const auto right=BattleViews(v,f.f.w).right;
    f.paint(hudBox(right,3090,1458,3400,1464));
    for(int x=2950;x<3530;x+=16)f.paint(hudBox(right,x,1360,x+8,1430));
    BattleHud hud;
    auto t=Clock::now();
    hud.observeFrame(f.f,v,t);
    auto crops=hud.planCrops();
    check(battleSurface(f.f,v)==BattleSurface::Target && crops.size()==1 &&
          crops.front().band==BattleHud::Band::Action && crops.front().region==hudBox(right,2940,1335,3550,1460),
          "wide target keeps the action description");
    f.paint(v,BattleFrame::dark);
    f.anchors(v);
    f.slots(1);
    int attempts=0;
    for(int i=0;i<16;++i)hud.observe(f.f,v,t+i*4s,[&](const Frame&,Rect r){
        ++attempts;
        return Blocks{{BlockKind::Ui,r,L"未登録効果UP",{}}};
    },{});
    check(attempts==5 && hud.ticker.empty(),"unregistered effect has a finite retry budget");

    f.paint(v,BattleFrame::dark);
    f.anchors(v);
    f.title(centeredView(v));
    hud={};
    attempts=0;
    for(int i=0;i<13;++i)hud.observe(f.f,v,t+i*4s,[&](const Frame&,Rect){
        ++attempts;
        return Blocks{};
    },{});
    check(attempts==5 && hud.planCrops().empty(),"empty title plate exhausts its visual retry budget");
    f.paint({810,145,36,22});
    hud.observeFrame(f.f,v,t+56s);
    check(hud.planCrops().size()==1,"a new title signature rearms recognition");

    f.paint(v,BattleFrame::dark);
    const BattleViews views(v,f.f.w);
    for(int x=1350;x<1750;x+=8)f.paint({views.center.x+x,905,4,46});
    FrameAnalysis facts;
    auto plain=facts.borrow(f.f,LayoutProfile::touchOnly(),v);
    check(battleSurface(plain,v)==BattleSurface::None,"a lower title alone is not an ultimate");
    for(int cx:{1598,1718,1838})for(int dx=-22;dx<22;dx+=8)
        f.paint({views.right.x+cx+dx,60,4,27});
    check(SceneRouter::anchors(f.f,v,LayoutProfile::touchOnly())==SceneKind::BattleAction &&
          SceneRouter::anchors(f.f,v,LayoutProfile::keyboardOnly())!=SceneKind::BattleAction,
          "explicit touch profile detects the ultimate on uncached frames");
    auto touch=facts.borrow(f.f,LayoutProfile::touchOnly(),v);
    check(guideLayout(touch,v)==GuideLayout::None && battleSurface(touch,v)==BattleSurface::Cinema,
          "touch playback controls and lower ribbon establish cinema without keycaps");
    MobileEngine engine({DisplayMode::AutoRoute,{},16./9});
    auto d=engine.ingestFrame(f.input(),t);
    check(d.scene==SceneKind::BattleAction && d.battleCrop && d.battleCrop->band==BattleHud::Band::Ultimate,
          "touch ultimate route issues the dedicated crop");

}

void resultFade(){
    Capture menu;
    const auto t=menu.t;
    {
        OwnedFrame f(1280,720);
        std::ranges::fill(f.data,0xff303030u);
        Blocks paragraph{{BlockKind::Ui,{315,210,110,20},L"ある程度",{}},
                         {BlockKind::Ui,{315,238,290,26},L"記憶の光が集まったみたいだね",{}}};
        arrangeUi(f,f.rect(),paragraph);
        check(paragraph.size()==1 && paragraph[0].lines.size()==2 &&
              paragraph[0].ja==L"ある程度\n記憶の光が集まったみたいだね","ordinary description stays one paragraph");
        Blocks result{{BlockKind::Ui,{315,210,110,20},L"記憶の光（物語）",{}},
                      {BlockKind::Ui,{315,238,290,26},L"夢の中で逢った、ような…… Episode1",{}}};
        arrangeUi(f,f.rect(),result);
        check(result.size()==2 && result[0].lines.size()==1 && result[1].lines.size()==1,
              "Result heading stays separate at the same size ratio and gap");
    }
    {
        MobileEngine engine({DisplayMode::AutoRoute});
        engine.ingestFrame(menu.view,t);
        int reads=0;
        for(int i=0;i<10;++i){
            const auto now=t+400ms+i*1200ms;
            auto start=engine.ingestFrame(menu.view,now);
            if(start.ticket){
                ++reads;
                engine.ingestOcr(start.ticket,{});
            }
            // Empty OCR has returned, but the worker still owns its bitmap
            // when the next poll sees the expired 900 ms verification gate.
            auto busy=engine.ingestFrame(menu.view,now+950ms,false);
            check(!busy.ticket && !busy.clear,"busy poll preserves pending verification and snapshot");
        }
        check(reads==2,"slow empty OCR receives exactly one verification across ten collisions");
        Capture black;
        std::ranges::fill(black.data,uint8_t{0});
        auto cut=engine.ingestFrame(black.view,t+13s,false);
        check(cut.clear && !cut.ticket,"busy worker still observes real scene clears");
    }
    for(bool faded:{false,true}){
        MobileEngine engine({DisplayMode::AutoRoute});
        engine.ingestFrame(menu.view,t);
        auto start=engine.ingestFrame(menu.view,t+400ms);
        const MobileBox heading[]={{"Result",{415,55,130,39}}};
        auto empty=engine.ingestOcr(start.ticket,heading);
        check(empty.replace && empty.captions.empty(),"Latin Result alone has no captions");
        check(!engine.ingestFrame(menu.view,t+1299ms).ticket,"automatic UI verification respects OCR interval");
        auto next=engine.ingestFrame(menu.view,t+1300ms);
        check(next.ui && next.ticket && !next.clear,"verify a quiet fade without another scene cut");
        if(faded){
            const MobileBox rows[]={{"記憶の光（物語）",{252,156,112,25}},
                                    {"夢の中で逢った、ような…… Episode1",{266,194,344,32}}};
            auto batch=engine.ingestOcr(next.ticket,rows);
            if(!batch.requests.empty())batch=engine.complete(next.ticket,std::vector<std::string>(batch.requests.size(),"번역"));
            check(batch.captions.size()==2 && batch.captions[0].lines.size()==1 &&
                  batch.captions[1].lines.size()==1,"separate Result memory heading and episode title");
        }else engine.ingestOcr(next.ticket,heading);
        check(!engine.ingestFrame(menu.view,t+33s).ticket,"one verification per settled UI");
    }
}
void cinemaDialogue(){
    constexpr int w=1544,h=720;
    std::vector<uint8_t> pixels(w*h*4,255);
    FrameView frame{pixels,w,h,w*4};
    auto paint=[&](Rect r,int level){
        for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
            std::fill_n(pixels.data()+4*(y*w+x),3,uint8_t(level));
    };
    paint({0,0,w,h},0);
    paint({0,67,w,586},48);
    paint({1229,589,9,3},230);
    paint({1232,586,3,9},230);
    auto ink=[&](int y,int width){
        for(int x=613;x<613+width;x+=7)paint({x,y,2,24},245);
    };
    ink(539,316);
    auto t=Clock::now();
    MobileEngine engine({DisplayMode::AutoRoute,{63,0,63,0},16./9});
    auto first=engine.ingestFrame(frame,t);
    check(!first.ui && first.viewport==Rect{132,0,1280,720},"S23 cinema viewport");
    auto one=engine.ingestFrame(frame,t+166ms);
    check(one.ticket && !one.ocrRegion.w && !one.secondLine.w,"one baseline needs no crop");
    MobileBox lines[]={{"???",{749,499,46,16}},{"魔法少女の経験そのもので",{613,539,316,24}},
                       {"彼女たちが生きた証",{613,592,240,24},.41f}};
    auto publish=[&](uint64_t id,bool both){
        auto batch=engine.ingestOcr(id,lines);
        check(batch.requests.size()==1 && batch.requests.front().input.ends_with(
            both?"魔法少女の経験そのもので\n彼女たちが生きた証":"魔法少女の経験そのもので"),"one request per dialogue");
        auto out=engine.complete(id,std::array{std::string("마법소녀의 경험")});
        check(!out.captions.empty() && out.captions.back().lines.size()==(both?2u:1u),
              "only pixel-backed weak second line adds erase geometry");
    };
    publish(one.ticket,false);
    ink(592,240);
    check(engine.ingestFrame(frame,t+332ms).clear,"late second line invalidates first");
    auto two=engine.ingestFrame(frame,t+498ms);
    check(two.ticket && two.secondLine==Rect{613,592,240,24} && two.dialogue==Rect{332,526,880,107},
          "report exact selection bounds and second baseline in full-frame coordinates");
    publish(two.ticket,true);
    check(!engine.ingestFrame(frame,t+31s).ticket,"complete cinema dialogue stays settled");
    auto read=[&](std::initializer_list<MobileBox> boxes,bool paired=true){
        MobileEngine test({DisplayMode::AutoRoute,{63,0,63,0},16./9});
        test.ingestFrame(frame,t);
        auto job=test.ingestFrame(frame,t+300ms);
        check(job.ticket && bool(job.firstLine.w)==paired && bool(job.secondLine.w)==paired,
              "only sustained upper and lower strokes enable paired recovery");
        auto batch=test.ingestOcr(job.ticket,boxes);
        check(batch.requests.size()==1,"partial OCR must preserve a valid dialogue or narration");
        return batch.requests.front().input;
    };
    paint({345,579,1,1},255);
    check(read({lines[2],lines[1]})==lines[1].text+"\n"+lines[2].text,
          "a single midpoint glint cannot disable recovery, even with reversed OCR order");
    const MobileBox centered{"遠い記憶",{652,346,240,28}};
    check(read({centered,lines[2]})==centered.text,"weak lower stripe cannot replace centered narration");
    check(read({lines[1],{"閉じる",{613,592,240,24},.41f}})==lines[1].text,
          "weak close button cannot veto first line");
    check(read({lines[1],{"第３階層",{613,600,240,24},.41f}})==lines[1].text,
          "weak floor label cannot veto first line");
    for(auto floor:{"第３階層","第12階層","３階層","12階層"})
        check(read({lines[1],{floor,{613,592,240,24},.41f}})==lines[1].text,
              "weak floor text above the positional cutoff cannot become dialogue");
    check(read({lines[1],{"第３階層へ行こう",{613,592,240,24},.41f}}).ends_with("第３階層へ行こう"),
          "a complete sentence mentioning a floor remains dialogue");
    check(read({lines[1],{"彼女たち",{613,592,110,24},.51f},{"が生きた証",{743,592,110,24},.50f}})==lines[1].text,
          "individual weak fragments below half coverage remain ineligible");
    check(read({lines[1],{"彼女たち",{613,592,110,24},.95f},{"が生きた証",{743,592,110,24},.95f}})==
          lines[1].text+"\n彼女たち　が生きた証","strong split second line joins on its baseline");
    paint({613,592,240,24},48);
    ink(609,240);
    check(read({lines[1],{"彼女たちが生きた証",{613,609,240,24},.41f}}).ends_with(lines[2].text),
          "full-height weak line touching the bottom remains eligible");
    check(read({lines[1],{"彼女たちが生きた証",{613,621,240,12},.95f}})==lines[1].text,
          "short bottom-edge crop would be rejected by native selection");
    paint({613,609,240,24},48);
    ink(592,240);
    paint({613,539,317,24},48);
    paint({760,539,3,11},255);
    check(read({centered,{"閉じる",{613,592,240,24},.41f}},false)==centered.text,
          "a three by eleven glint above stripes does not establish an upper baseline");
    paint({760,539,3,11},48);
    check(engine.ingestFrame(frame,t+32s).clear,"first line removal invalidates dialogue");
    auto lone=engine.ingestFrame(frame,t+33s);
    check(lone.ticket && !lone.secondLine.w,"lone lower label cannot trigger second-line recovery");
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
    rejectsStale([&]{engine.complete(id,{});},"stale translation");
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
    rejectsStale([&]{engine.complete(retry.ticket,std::array{std::string("마법소녀")});},"late server response");
    auto next=engine.ingestFrame(f.view,f.t+950ms);
    check(next.needsOcr() && engine.ingestOcr(next.ticket,boxes).requests.size()==1,"discarded reply never cached");
}
void titleLogo(){
    OwnedFrame frame(1158,540);
    std::ranges::fill(frame.data,0xff141414u);
    auto view=frame.rect();
    Blocks title{{BlockKind::Ui,{73,15,80,17},L"Ver.3.27.1",{}},{BlockKind::Ui,{995,14,88,23},L"サポート",{}},
                 {BlockKind::Ui,{815,14,141,23},L"動画配信設定",{}},{BlockKind::Ui,{488,460,183,20},L"TAP TO START",{}},
                 {BlockKind::Ui,{466,486,190,20},L"お知らせ",{}},{BlockKind::Ui,{402,130,99,20},L"廃法",{}},
                 {BlockKind::Ui,{404,130,96,20},L"魔 法",{}},{BlockKind::Ui,{671,130,95,20},L"少女",{}},
                 {BlockKind::Ui,{292,205,220,41},L"まどか",{}},{BlockKind::Ui,{475,260,120,28},L"魔法少女",{}},
                 {BlockKind::Ui,{205,180,91,21},L"魔法少女",{}}};
    auto clean=title;
    filterForeground(frame,view,clean);
    check(clean.size()==6 && clean[0].ja==L"Ver.3.27.1" && clean[1].ja==L"サポート" &&
          clean[2].ja==L"動画配信設定" && clean[3].ja==L"TAP TO START" && clean[4].ja==L"お知らせ" &&
          clean.back().ja==L"魔法少女" && clean.back().box.x==205,"003 remove only fully contained logo fragments");

    const Block tap=title[3],version=title[0],wordmark{BlockKind::Ui,{399,312,369,47},L"Magia Exedra",{}},
        series{BlockKind::Ui,{504,310,150,12},L"PUELLA MAGI MADOKA MAGICA",{}},
        credit{BlockKind::Ui,{428,511,302,15},L"©2024 Magica Quartet",{}},
        publisher{BlockKind::Ui,{548,511,80,15},L"Aniplex",{}},
        fullCredit{BlockKind::Ui,{428,511,302,15},L"©2024 Magica Quartet/Aniplex",{}};
    // Bundled Hybrid 5S (003 and 007) and v5 (003), in original S23 pixels.
    const Blocks artwork{{BlockKind::Ui,{204,134,717,261},L"まどかA力",{}},{BlockKind::Ui,{217,140,695,238},L"まど力",{}},
                         {BlockKind::Ui,{204,134,717,261},L"まどかAマギカ",{}},{BlockKind::Ui,{209,138,710,250},L"まどA力",{}},
                         {BlockKind::Ui,{209,138,710,250},L"まどか人マギカ",{}},{BlockKind::Ui,{217,140,695,240},L"まどガマギカ",{}},
                         {BlockKind::Ui,{205,136,719,258},L"まどかマギカ",{}},title[5],title[8],title[9]};
    auto replay=[&](Blocks anchors,bool suppress,const char* label){
        auto expected=anchors.size()+(suppress?0:artwork.size());
        anchors.insert(anchors.end(),artwork.begin(),artwork.end());
        filterForeground(frame,view,anchors);
        check(anchors.size()==expected,label);
    };
    replay({tap},true,"003 prompt alone identifies centered title artwork");
    replay({wordmark,credit},true,"wordmark plus copyright without version");
    replay({series,version},true,"series plus version without footer");
    replay({fullCredit},true,"complete copyright alone without version or wordmark");
    replay({version,credit},true,"007 version and credit without prompt or wordmark");
    replay({version,publisher},true,"version and publisher fragment without prompt or wordmark");
    replay({},false,"unanchored artwork and character names stay visible");
    replay({version},false,"version alone is insufficient");
    replay({wordmark},false,"wordmark alone is insufficient");
    replay({publisher},false,"publisher alone is insufficient");
    replay({credit},false,"partial copyright alone is insufficient");
    replay({{BlockKind::Ui,{470,300,211,23},L"TAP TO START",{}}},false,"misplaced prompt is insufficient");
    replay({version,{BlockKind::Ui,{428,275,302,15},L"©2024 Magica Quartet/Aniplex",{}}},false,"misplaced credit is insufficient");
    replay({{BlockKind::Ui,{470,300,211,23},L"ガチャ",{}}},false,"non-title gacha labels stay visible");
    // Exercise each dialog veto in isolation, including a heading whose text
    // isn't recognized and dialog keywords away from the heading region.
    replay({tap,{BlockKind::Ui,{522,65,114,21},L"お知らせ",{}}},false,"centered dialog heading alone");
    for(auto text:{L"<アップデート>",L"エラー",L"確認"})
        replay({tap,{BlockKind::Ui,{425,178,308,21},text,{}}},false,"dialog text alone protects central labels");
    for(auto text:{L"キャンセル",L"OK",L"閉じる",L"はい",L"いいえ"})
        replay({version,credit,{BlockKind::Ui,{421,435,88,20},text,{}}},false,"single modal action vetoes loading artwork filter");
    Blocks unrelated{tap,{BlockKind::Ui,{204,134,717,261},L"魔法少女のデータが必要です",{}},
                     {BlockKind::Ui,{217,140,95,22},L"まど力",{}},{BlockKind::Ui,{1,134,717,261},L"まどかA力",{}}};
    filterForeground(frame,view,unrelated);
    check(unrelated.size()==4,"oversized filtering requires matching text, size and alignment");

    MobileEngine engine({DisplayMode::InPlace});
    FrameView pixels{std::span(reinterpret_cast<const uint8_t*>(frame.data.data()),size_t(1158*540*4)),1158,540,1158*4};
    auto t=Clock::now();
    engine.ingestFrame(pixels,t);
    auto ticket=engine.ingestFrame(pixels,t+500ms).ticket;
    const MobileBox boxes[]={{"サポート",{995,14,88,23}},{"廃法",{402,130,99,20}},{"まどかA力",{204,134,717,261}},
                             {"少女",{671,130,95,20}},{"まどか",{292,205,220,41}},{"TAP TO START",{488,460,183,20}}};
    auto batch=engine.ingestOcr(ticket,boxes);
    check(batch.requests.size()==1 && batch.requests.front().input=="サポート","003 logo never reaches translator");
    engine.configure({DisplayMode::InPlace,{47,0,47,0},16./9});
    engine.ingestFrame(pixels,t+1s);
    ticket=engine.ingestFrame(pixels,t+1500ms).ticket;
    const MobileBox loading[]={{"Ver.3.27.1",{73,15,80,17}},{"まど力",{217,140,695,238}},
                               {"©2024 Magica Quartet",{428,511,302,15}}};
    check(engine.ingestOcr(ticket,loading).requests.empty(),"007 cropped viewport suppresses oversized artwork");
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
    rejectsStale([&]{engine.ingestOcr(id,boxes);},"obsolete ticket");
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
        mobileFailedGrowth();mobileCommitFaults();
        for(auto read:{ParkedRead::Same,ParkedRead::Omitted,ParkedRead::Jitter,ParkedRead::Blank,
                       ParkedRead::NewText,ParkedRead::Duplicate})
            mobileParkedSibling(read);
        mobileParkedRows();mobileParkedOcrRace();mobilePopupLifecycle();mobileStoryBaselines();mobileStaging();
        homeBeforeNavigation();homePanelPublication();battleProviderDelay();retryAndReplacement();snapshotObstacles();ocrVariants();touchRoster();mobileHomeSequence();resultGeometry();battleTargetAndLimits();
        battleTransactions();battleScheduling();battleViewports();movingEnemy();towerIsolation();questPartyNames();
        battleHudSnapshots();frameOwnership();copyParity();eraseParity();projectionParity();motionParity();hashParity();
        translationProtocol();unicode();glossaryBoundaries();images();routing();endpoints();shortHiraganaRuby();atejiRuby();story();cinemaDialogue();cancellation();overlay();autoRoute();
        layoutProfiles();soloSkip();gameplay(nullptr);titleLogo();movieRegressions();touchDialogue();resultFade();platformParity();vacancyGrowth();
        if(argc==2)gameplay(argv[1]);
        opening(540);opening(720);
        fullHeightMovie(540);fullHeightMovie(720);
        if(option=="--play2"){
            fullHeightMovie(540,argv[2]);fullHeightMovie(720,argv[3]);
        }
        if(option=="--opening"){
            opening(540,argv[2]);opening(720,argv[3]);
        }
        shortDialogue();scalarRules();budgets();mobileDeadlines();stagedMobile();smallLabelChanges();centeredRace();resizeHistory();uiGeometry();
        lowerAfterNarration();insetProbes();splitRuby();bannerParagraph();towerHelpTail();
        std::printf("madodra_portable_tests (wchar_t=%zu): %d passed, 0 failed, 0 skipped\n",sizeof(wchar_t),passed);
        return 0;
    }catch(const std::exception& e){
        std::fprintf(stderr,"FAIL after %d checks: %s\n",passed,e.what());
        return 1;
    }
}
