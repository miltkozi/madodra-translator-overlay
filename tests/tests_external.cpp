#include "translation.h"
#include "tests.h"
#include "story_tracker.h"
#include <commctrl.h>
#include "cli_tools.h"
#include "app_controller.h"
#include "external_window.h"
#include "settings_window.h"
#include "core/log.h"
#include <winsock2.h>

namespace md {
// Only the test binary can substitute a loopback socket. Routes, key binding,
// headers, WinHTTP, response parsing and the retry gate use production code.
struct ServerTestAccess {
    static void managed(Server& client,std::function<translation_detail::JobState()> query){
        Config cfg;
        cfg.installed=InstalledServer{SetupBackend::Plamo3Fast,SetupModel::Two};
        client.recordLaunch(cfg,std::move(query));
    }
    static void legacyFast(Server& client,bool& owned){
        Config cfg;
        cfg.installed=InstalledServer{SetupBackend::Plamo3Fast,SetupModel::Eight};
        client.recordLaunch(cfg,[]{return translation_detail::JobState::running;});
        client.matchesListener=[&]{return owned;};
    }
    static void loopback(Server& client,const Str& url){
        auto mock=parseEndpoint(TranslateProvider::RemotePlamo,url);
        require(client.isConfiguredReady() && mock.host==L"127.0.0.1","Expected configured loopback mock");
        WinHttpCloseHandle(client.connection);
        client.connection=WinHttpConnect(client.session,mock.host.c_str(),mock.port,0);
        winrt::check_pointer(client.connection);
        client.endpoint.secure=false;
    }
};
namespace {
using enum TranslateProvider;
constexpr auto secret=L"mock-api-key-A926";
constexpr auto source=L"秘密の魔法";
constexpr auto translated=L"비밀 마법";
constexpr auto running=[]{return false;};
struct Scope {
    Path previous=glossaryFile();
    Scope(){WSADATA data{};require(!WSAStartup(MAKEWORD(2,2),&data),"WSAStartup");}
    ~Scope(){diag::stop();setConfiguredGlossary(previous);WSACleanup();}
};
struct Socket {
    SOCKET value;
    ~Socket(){if(value!=INVALID_SOCKET)closesocket(value);}
};
struct Reply {int code;std::string data,headers;std::chrono::milliseconds delay{};};
struct Mock {
    Socket listener{socket(AF_INET,SOCK_STREAM,IPPROTO_TCP)};
    Str url;
    std::vector<std::string> requests;
    std::atomic_size_t count{};
    std::jthread worker;
    explicit Mock(std::vector<Reply> replies):requests(replies.size()){
        sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        int len=sizeof(addr);
        require(bind(listener.value,reinterpret_cast<sockaddr*>(&addr),len)==0 &&
                getsockname(listener.value,reinterpret_cast<sockaddr*>(&addr),&len)==0 &&
                listen(listener.value,4)==0,"Mock bind");
        url=L"http://127.0.0.1:"+std::to_wstring(ntohs(addr.sin_port));
        worker=std::jthread([this,script=std::move(replies)](std::stop_token stop){
            for(auto& reply:script){
                while(!stop.stop_requested()){
                    fd_set pending{};FD_ZERO(&pending);FD_SET(listener.value,&pending);
                    timeval wait{0,20000};
                    if(select(0,&pending,nullptr,nullptr,&wait)==1)break;
                }
                if(stop.stop_requested())return;
                Socket client{accept(listener.value,nullptr,nullptr)};
                if(client.value==INVALID_SOCKET)return;
                DWORD timeout=2000;
                for(int opt:{SO_RCVTIMEO,SO_SNDTIMEO})
                    setsockopt(client.value,SOL_SOCKET,opt,reinterpret_cast<const char*>(&timeout),sizeof(timeout));
                auto& request=requests[count.load()];
                while(request.size()<256*1024){
                    char chunk[4096]{};
                    int n=recv(client.value,chunk,sizeof(chunk),0);
                    if(n<=0)return;
                    request.append(chunk,n);
                    auto split=request.find("\r\n\r\n");
                    if(split==request.npos)continue;
                    auto pos=request.find("Content-Length: ");
                    auto bytes=pos==request.npos?0:std::strtoul(request.c_str()+pos+16,nullptr,10);
                    if(request.size()>=split+4+bytes)break;
                }
                ++count;
                auto until=Clock::now()+reply.delay;
                while(Clock::now()<until && !stop.stop_requested())Sleep(5);
                if(stop.stop_requested())return;
                auto data=std::format("HTTP/1.1 {} Mock\r\n{}Connection: close\r\nContent-Length: {}\r\n\r\n",
                                      reply.code,reply.headers,reply.data.size())+reply.data;
                for(size_t sent=0;sent<data.size();){
                    int n=send(client.value,data.data()+sent,int(data.size()-sent),0);
                    if(n<=0)break;
                    sent+=n;
                }
                shutdown(client.value,SD_SEND);
            }
        });
    }
    Config config(TranslateProvider provider)const{
        Config c;c.provider=provider;c.externalEndpoint=url;
        if(provider==OpenAiCompat)c.externalModel=L"model-id";
        c.apiKeyOrigin=translationEndpoint(c).origin;
        c.apiKeyDpapi=protectApiKey(secret,provider,c.apiKeyOrigin);
        return c;
    }
    JsonObject body(size_t index=0)const{
        require(count.load()>index,"No mock POST");
        auto& r=requests[index];
        return JsonObject::Parse(wide(r.substr(r.find("\r\n\r\n")+4)));
    }
};
void policy(TestSuite& suite){
    auto valid=[](TranslateProvider provider,std::wstring_view url){
        return attempt([&]{return parseEndpoint(provider,url);}).has_value();
    };
    suite.test(valid(Local,localUrl) && !valid(Local,L"http://127.0.0.1:8080") &&
        !valid(Local,L"http://127.0.0.1:8081") && !valid(Local,L"https://example.com"),L"Local exact allowlist");
    suite.test(valid(DeepL,deepLUrl(false)) && valid(DeepL,deepLUrl(true)) &&
        !valid(DeepL,L"http://api.deepl.com") && !valid(DeepL,L"https://example.com") &&
        !valid(DeepL,L"https://api.deepl.com/path") && !valid(DeepL,L"https://api.deepl.com:444") &&
        !valid(DeepL,L"https://api.deepl.com?x") && !valid(DeepL,L"https://api.deepl.com#x") &&
        !valid(DeepL,L"https://api.deepl.com/../"),L"DeepL pinned hosts only");
    for(auto provider:{AzureTranslator,GoogleTranslate}){
        Str url=provider==AzureTranslator?azureUrl:googleUrl;
        auto ep=parseEndpoint(provider,url+L":443");
        suite.test(ep.secure && ep.port==443 && ep.origin==url+L":443" &&
            !valid(provider,L"http"+url.substr(5)) && !valid(provider,L"https://user@"+url.substr(8)) &&
            !valid(provider,L"https://example.com") && !valid(provider,provider==AzureTranslator?googleUrl:azureUrl),
            L"Pinned cloud translation origin");
        for(auto suffix:{L":444",L"/",L"/path",L"?key=test",L"#frag",L".example.com",L"@host",L"\r\n"})
            suite.test(!valid(provider,url+suffix),L"Reject cloud URL suffix / "+Str(suffix));
    }
    for(auto provider:{OpenAiCompat,RemotePlamo}){
        for(auto host:{L"127.0.0.1",L"localhost",L"192.168.1.10",L"10.0.0.5",L"172.16.0.1",L"172.31.255.255",
                       L"100.64.1.2",L"100.127.255.255",L"[::1]",L"[fc00::1]",L"[fd20::2]",L"[fe80::1]"})
            suite.test(valid(provider,L"http://"+Str(host)+L":1234"),L"Private HTTP / "+Str(host));
        for(auto url:{L"",L" http://localhost",L"http://example.com",L"http://8.8.8.8",L"http://172.32.0.1",
                      L"http://100.128.0.1",L"http://100.63.1.2",L"http://[2001:db8::1]",L"ftp://localhost",
                      L"file://localhost",L"https://user:pass@host",L"https://host?query",L"https://host#frag",
                      L"https://host/a/../b",L"https://host/..",L"https://host/%2e%2e",L"https://bad\\host",
                      L"https://bad..host",L"https://host:99999",L"https://host:0",L"https://host:abc",
                      L"https://bad host",L"https://host\r\n",L"http://127.1",L"http://127.0.0.1.example.com"})
            suite.test(!valid(provider,url),L"Rejected unsafe URL / "+Str(url));
        suite.test(!valid(provider,Str(L"https://example.com")+wchar_t(0)+L"evil"),L"Embedded NUL rejected");
        auto ep=parseEndpoint(provider,L"https://EXAMPLE.com:443/base/v1/");
        suite.test(ep.origin==L"https://example.com:443" && ep.displayHost==L"example.com" &&
            ep.chatRoute==L"/base/v1/chat/completions" && ep.modelsRoute==L"/base/v1/models" &&
            ep.testRoute==(provider==RemotePlamo?L"/base/health":L"/base/v1/models"),L"Origin and base path normalization");
    }
    for(auto url:{L"https://host",L"https://host/v1",L"https://host/v1/",L"https://host/v1/chat/completions"}){
        auto ep=parseEndpoint(OpenAiCompat,url);
        suite.test(ep.chatRoute==L"/v1/chat/completions" && ep.testRoute==L"/v1/models",L"Chat route / "+Str(url));
    }
    auto api=parseEndpoint(OpenAiCompat,L"https://host/v1beta/openai");
    suite.test(api.chatRoute==L"/v1beta/openai/chat/completions" && api.modelsRoute==L"/v1beta/openai/models",
               L"OpenAI compatibility prefix");
}
void credentials(TestSuite& suite){
    Config c;c.provider=OpenAiCompat;c.externalEndpoint=L"https://example.com";c.externalModel=L"test";
    c.apiKeyOrigin=translationEndpoint(c).origin;
    c.apiKeyDpapi=protectApiKey(secret,c.provider,c.apiKeyOrigin);
    auto restored=unprotectApiKey(c.apiKeyDpapi,c.provider,c.apiKeyOrigin);
    suite.test(restored && restored->view()==secret,L"DPAPI round trip");
    for(auto origin:{L"https://evil.com:443",L"https://example.com:444",L"http://example.com:443"})
        suite.test(!unprotectApiKey(c.apiKeyDpapi,c.provider,origin),L"Origin mismatch / "+Str(origin));
    suite.test(!unprotectApiKey(c.apiKeyDpapi,RemotePlamo,c.apiKeyOrigin) &&
        !unprotectApiKey(L"!@#$",c.provider,c.apiKeyOrigin) &&
        !unprotectApiKey(c.apiKeyDpapi.substr(0,c.apiKeyDpapi.size()-8),c.provider,c.apiKeyOrigin) &&
        !attempt([&]{protectApiKey(L"foo\r\nBad: header",c.provider,c.apiKeyOrigin);}),L"Provider, corrupt blob and header rejection");
    auto file=suite.scratch/L"external-settings.json";
    c.save(file);Config next;next.load(file);
    suite.test(next.sameTranslation(c) && !readFile(file).contains(secret) && !managedEndpoint(next),
               L"Saved config contains ciphertext only");
    next.externalEndpoint=L"https://another.example";
    next.apiKeyOrigin=translationEndpoint(next).origin;
    suite.test(!next.sameTranslation(c) && !Server(next).isConfiguredReady(),L"Changed endpoint and origin cannot reuse key");
    saveFile(file,L"{}");next.load(file);
    suite.test(next.sameTranslation(Config{}) && managedEndpoint(next),L"Legacy configuration defaults to local");
    saveFile(file,LR"({"translation_provider":"openai_compat","external_endpoint":"https://example.com"})");
    next.load(file);
    suite.test(next.provider==OpenAiCompat && next.externalEndpoint==L"https://example.com" &&
               next.externalModel==L"qwen/qwen3-30b-a3b-instruct-2507",L"Missing model preserves custom endpoint");
    saveFile(file,LR"({"translation_provider":"openai_compat"})");
    next.load(file);
    suite.test(next.externalEndpoint==L"https://openrouter.ai/api/v1" && next.externalModel==defaultChatModel,
               L"OpenRouter default");
    saveFile(file,LR"({"translation_provider":"openai_compat","external_endpoint":"https://api.openai.com","external_model":"gpt-4o-mini"})");
    next.load(file);next.save(file);next.load(file);
    suite.test(next.externalEndpoint==L"https://api.openai.com" && next.externalModel==L"gpt-4o-mini",
               L"Existing model and endpoint remain unchanged");
    c.apiKeyDpapi.clear();c.apiKeyOrigin.clear();
    suite.test(!Server(c).isConfiguredReady(),L"Public OpenAI endpoint needs a key");
    c.provider=DeepL;c.externalEndpoint.clear();
    suite.test(!Server(c).isConfiguredReady(),L"DeepL needs a key");
}
Config cloudConfig(TranslateProvider provider,Str region={}){
    Config cfg;cfg.provider=provider;cfg.azureRegion=std::move(region);
    cfg.apiKeyOrigin=translationEndpoint(cfg).origin;
    cfg.apiKeyDpapi=protectApiKey(secret,provider,cfg.apiKeyOrigin);
    return cfg;
}
void cloudSettings(TestSuite& suite){
    auto directory=suite.scratch/L"cloud";
    fs::create_directories(directory);
    auto file=directory/L"config.json";
    for(auto cfg:{cloudConfig(AzureTranslator),cloudConfig(AzureTranslator,L"koreacentral"),cloudConfig(GoogleTranslate)}){
        const bool azure=cfg.provider==AzureTranslator;
        cfg.save(file);
        auto json=JsonObject::Parse(readFile(file));
        Config loaded;loaded.load(file);
        Config copied;copied.copyTranslation(loaded);
        suite.test(str(json,L"translation_provider")== (azure?L"azure_translator":L"google_translate") &&
            json.HasKey(L"azure_region")==!cfg.azureRegion.empty() && !readFile(file).contains(secret) &&
            loaded.sameTranslation(cfg) && copied.sameTranslation(cfg) && Server(loaded).isConfiguredReady(),
            L"Cloud config round trip with ciphertext and optional region");
        applyLocalOverride(copied,{},18082);copied.save(file);loaded.load(file);
        suite.test(loaded.sameTranslation(cfg),L"Cloud settings survive local override");
        auto plain=unprotectApiKey(cfg.apiKeyDpapi,cfg.provider,cfg.apiKeyOrigin);
        suite.test(plain && plain->view()==secret &&
            !unprotectApiKey(cfg.apiKeyDpapi,azure?GoogleTranslate:AzureTranslator,cfg.apiKeyOrigin) &&
            !unprotectApiKey(cfg.apiKeyDpapi,cfg.provider,L"https://example.com:443"),L"Cloud DPAPI binding");
        cfg.apiKeyDpapi.clear();
        suite.test(!Server(cfg).isConfiguredReady() && !attempt([&]{authorization(cfg.provider,L"");}),
                   L"Cloud key mandatory");
    }
    suite.test(authorization(AzureTranslator,secret).view()==L"Ocp-Apim-Subscription-Key: mock-api-key-A926\r\n" &&
        authorization(AzureTranslator,secret,L"east-us2").view()==
            L"Ocp-Apim-Subscription-Key: mock-api-key-A926\r\nOcp-Apim-Subscription-Region: east-us2\r\n" &&
        authorization(GoogleTranslate,secret).view()==L"X-Goog-Api-Key: mock-api-key-A926\r\n",L"Cloud auth headers");
    auto cfg=cloudConfig(AzureTranslator);
    auto other=cfg;other.azureRegion=Str(32,L'a');
    suite.test(!cfg.sameTranslation(other) && Server(other).isConfiguredReady(),L"Region change and 32-character boundary");
    for(auto region:{L" ",L"us west",L"korea ",L"KoreaCentral",L"\tus",L"a\r\nX: value",L"us_east",L"한",
                     L"123456789012345678901234567890123"}){
        other.azureRegion=region;
        JsonObject invalid;put(invalid,L"azure_region",region);saveFile(file,invalid.Stringify());
        Config bad;bad.load(file);
        suite.test(!bad.translationIssue.empty() && !Server(bad).isConfiguredReady() && !attempt([&]{other.save(file);}) &&
            !attempt([&]{authorization(AzureTranslator,secret,region);}) && !Server(other).isConfiguredReady(),
            L"Reject invalid Azure region before storage or headers");
    }
}
void recovery(TestSuite& suite){
    auto file=suite.scratch/L"cloud/config.json";
    for(auto raw:{LR"({"translation_provider":"future","auto_start_server":true,"future_data":[1,2]})",
                  LR"({"translation_provider":"azure_translator","azure_region":"us\r\nBad: value"})",
                  LR"({"translation_provider":"azure_translator","azure_region":123})"}){
        saveFile(file,raw);
        Config cfg;cfg.load(file);
        applyLocalOverride(cfg,{},{});
        Server server(cfg);
        Status status;
        suite.test(!managedEndpoint(cfg) && !server.isConfiguredReady() && server.failure().suspended() &&
            !cfg.translationIssue.empty() && status.serverName(cfg).contains(L"확인") && !server.healthy() &&
            !attempt([&]{cfg.save(file);}) && readFile(file)==raw,L"Damaged translation settings stay offline and unchanged");
        auto local=cfg;applyLocalOverride(local,{},18082);
        suite.test(!attempt([&]{local.save(file);}) && readFile(file)==raw,L"Local override preserves pending repair");
        ExternalWindow dialog;
        dialog.createHidden(GetModuleHandleW(nullptr),nullptr,cfg,[&](const Config& next){
            cfg.copyTranslation(next);cfg.save(file);
        });
        auto h=dialog.handle();
        if(cfg.provider==Unconfigured){
            SendMessageW(h,WM_COMMAND,IDOK,0);
            suite.test(dialog.handle()==h && readFile(file)==raw,L"Unknown provider requires explicit selection");
        }
        SendMessageW(FindWindowExW(h,nullptr,L"BUTTON",L"로컬 서버"),BM_CLICK,0,0);
        SendDlgItemMessageW(h,IDOK,BM_CLICK,0,0);
        Config restored;restored.load(file);
        suite.test(!dialog.handle() && restored.translationIssue.empty() && managedEndpoint(restored),
                   L"Explicit selection repairs startup settings");
    }
}
void overrides(TestSuite& suite){
    Config c;c.provider=OpenAiCompat;c.externalEndpoint=L"https://example.com";c.externalModel=L"saved";
    c.apiKeyOrigin=translationEndpoint(c).origin;c.apiKeyDpapi=protectApiKey(secret,c.provider,c.apiKeyOrigin);
    c.savedEndpoint=c.host;c.savedPort=c.managedPort;
    auto file=suite.scratch/L"override.json";
    c.save(file);
    for(bool portOnly:{false,true}){
        auto local=c;
        if(portOnly)applyLocalOverride(local,{},18082);
        else applyLocalOverride(local,Str(localUrl),{});
        suite.test(local.provider==Local && local.apiKeyDpapi.empty() && local.apiKeyOrigin.empty() &&
            local.host==localUrl && local.savedEndpoint==c.savedEndpoint && local.savedPort==c.savedPort,
            portOnly?L"Port forces session-only local mode":L"Endpoint forces session-only local mode");
        ExternalWindow dialog;
        bool applied=false;
        dialog.createHidden(GetModuleHandleW(nullptr),nullptr,local,[&](const Config& update){
            applied=true;
            local.copyTranslation(update);
            local.save(file);
        });
        SendDlgItemMessageW(dialog.handle(),IDOK,BM_CLICK,0,0);
        Config check;check.load(file);
        suite.test(!dialog.handle() && !applied && local.localOverride && check.sameTranslation(c),
                   L"Saving an unchanged local override preserves the saved external account");
        local.story=false;
        local.save(file);
        Config loaded;loaded.load(file);
        suite.test(loaded.sameTranslation(c) && !loaded.story,L"Unrelated save preserves external settings during local override");
    }
    auto invalid=attempt([&]{cli({L"--labels",L"unused.json",L"--translate"},c);});
    suite.test(!invalid && invalid.error().message==L"Manual preview cannot use --translate",L"Bad labels/live combination rejected before loading input");
    auto emptyLive=attempt([&]{cli({L"--labels",L"",L"--translate"},c);});
    auto empty=attempt([&]{cli({L"--labels",L""},c);});
    suite.test(!emptyLive && emptyLive.error().message==L"Manual preview cannot use --translate" &&
               !empty && empty.error().message==L"Empty --labels path",L"Reject empty label paths before image loading");
    ServerIntent pending;
    pending.queue(ServerIntent::Action::start,8);
    pending.finish(7);
    suite.test(pending.busy() && pending.forSnapshot(7)==ServerIntent::Action::idle &&
               pending.forSnapshot(8)==ServerIntent::Action::start,L"Stale external snapshot cannot consume a newer local start");
    pending.finish(9);
    suite.test(!pending.busy(),L"Focus changes still permit completion of earlier local action");
}
void isolation(TestSuite& suite){
    Mock a({{200,"{}",{}}}),b({{200,"{}",{}}});
    auto config=a.config(OpenAiCompat);
    Server client(config);
    auto first=client.cacheKeys();
    suite.test(first.ui==L"ext|openai_compat|"+a.url+L"/v1/chat/completions|model-id|ui|",L"Canonical external cache key");
    Cache cache(suite.scratch/L"isolated.json");
    TranslationKeys local;
    suite.test(local.ui==L"ui|" && local.story==L"story|",L"Legacy local cache keys unchanged");
    auto run=[&](const TranslationKeys& keys,const Str& expected,bool hit){
        Blocks uiRows={{BlockKind::Ui,{},L"手紙",{}}};
        Blocks rows={{BlockKind::Dialogue,{},L"大切な手紙",{}},{BlockKind::EpisodeTitle,{},L"第二章",{}}};
        History history;
        PendingWrites staged;
        std::atomic_int calls{};
        auto request=[&](const auto&...){++calls;return expected;};
        auto ui=translateUi(uiRows,cache,request,running,{},1,false,keys);
        auto story=translateStory(rows,request,cache,history,4,running,&staged,keys);
        bool correct=ui && story && calls==(hit?0:3) && rows[0].ko==expected && rows[1].ko==expected &&
            uiRows[0].ko==expected && cache.get(keys.ui+L"手紙")==expected && staged.size()==(hit?0u:2u);
        for(auto& [key,value]:staged){
            correct&=key==keys.story+L"大切な手紙" || key==keys.ui+L"第二章";
            cache.set(key,value);
        }
        suite.test(correct,L"Story, staged titles and UI cache / "+expected);
    };
    run(local,L"로컬",false);
    run(first,L"첫 모델",false);
    for(auto cfg:{cloudConfig(DeepL),cloudConfig(AzureTranslator),cloudConfig(AzureTranslator,L"koreacentral"),
                  cloudConfig(GoogleTranslate),cloudConfig(PfnPlamo)}){
        client.configure(cfg);
        run(client.cacheKeys(),Str(providerKey(cfg.provider))+cfg.azureRegion,false);
    }
    auto team=config;
    team.externalEndpoint=a.url+L"/team-a/v1";
    client.configure(team);run(client.cacheKeys(),L"팀 A",false);
    team.externalEndpoint=a.url+L"/team-b/v1";
    client.configure(team);run(client.cacheKeys(),L"팀 B",false);
    team.externalEndpoint=a.url+L"/team-a/v1/chat/completions";
    client.configure(team);run(client.cacheKeys(),L"팀 A",true);
    config.externalModel=L"other";client.configure(config);
    run(client.cacheKeys(),L"다른 모델",false);
    client.configure(b.config(OpenAiCompat));
    run(client.cacheKeys(),L"다른 서버",false);
    auto remote=a.config(RemotePlamo);remote.externalModel=L"model-id";
    client.configure(remote);
    run(client.cacheKeys(),L"다른 서비스",false);
    remote.externalModel.clear();client.configure(remote);
    suite.test(client.cacheKeys().story.ends_with(L"|plamo-3-translate|story|"),L"Remote effective default model");
    run(first,L"첫 모델",true);
    run(local,L"로컬",true);
}
void failures(TestSuite& suite){
    Reply success{200,R"({"choices":[{"message":{"content":"성공"}}]})",{}};
    Mock auth({{401,utf(secret),{}},success});
    auto config=auth.config(OpenAiCompat);
    auto policyTime=Clock::now();
    Server server(config,[&]{return policyTime;});
    Cache cache(suite.scratch/L"failures.json");
    Blocks ui={{BlockKind::Ui,{},L"東京",{}},{BlockKind::Ui,{},L"大阪",{}},{BlockKind::Ui,{},L"京都",{}}};
    auto ask=[&](auto& text,auto& cancel){return server.translate(text,{},cancel,true);};
    auto result=translateUi(ui,cache,ask,running,{},1,false,server.cacheKeys());
    auto failure=server.failure();
    suite.test(!result && failure.kind==FailureKind::Auth && failure.suspended() &&
        failure.notice.contains(L"인증 실패") && !server.healthy() && auth.count==1,L"401 suspends external UI queue immediately");
    History history;
    auto story=translate(ui,server,cache,history,3,running);
    suite.test(!story && auth.count==1,L"Suspension blocks queued story requests too");
    config.externalModel=L"replacement";
    server.configure(config);
    suite.test(server.translate(source,{},running)==L"성공" && auth.count==2 && !server.failure().suspended(),
               L"Reconfiguring resets provider suspension");
    Mock limited({{429,"",{}},success});
    server.configure(limited.config(OpenAiCompat));
    auto start=policyTime;
    auto call=[&]{return attempt([&]{return server.translate(source,{},running);});};
    auto rejected=call();
    failure=server.failure();
    suite.test(!rejected && failure.kind==FailureKind::RateLimit && failure.retryAt==start+2s &&
               !call() && limited.count==1,L"429 blocks calls during initial two-second backoff");
    TranslationGate gate;
    TranslationFailure unavailable(FailureKind::Transient,"temporary");
    for(auto interval:{2s,4s,8s,16s,30s,30s}){
        gate.failed(unavailable,start);
        gate.failed(unavailable,start);
        gate.succeeded(start);
        auto state=gate.snapshot();
        suite.test(state.retryAt==start+interval && state.blocked(start) && state.blocked(start+interval-1ms) &&
                   !state.blocked(start+interval) && !state.blocked(start+interval+1ms),
                   L"Bounded backoff and late parallel replies / "+std::to_wstring(interval.count()));
        start=state.retryAt;
    }
    gate.succeeded(start);
    gate.failed(unavailable,start);
    suite.test(gate.snapshot().retryAt==start+2s,L"Successful retry resets backoff");
    policyTime+=2s-1ms;
    suite.test(!server.healthy() && !call() && limited.count==1,L"429 still blocked one millisecond before retry");
    policyTime+=1ms;
    suite.test(server.healthy(),L"429 allows retries at the exact deadline");
    policyTime+=10ms;
    suite.test(call().value_or(L"")==L"성공" && limited.count==2 && server.failure().kind==FailureKind::None,
               L"Rate-limited mock recovers after deadline");
}
void partialAndProtocol(TestSuite& suite){
    Reply good{200,R"({"choices":[{"message":{"content":"성공"}}]})",{}};
    {
        auto now=Clock::now();
        TranslationGate gate([&]{return now;});
        Blocks screen{{BlockKind::Ui,{},L"説明",{}},{BlockKind::Ui,{},L"時計",{}}};
        gate.observe(L"first",&screen);
        gate.labelFailed(L"説明",TranslationFailure(FailureKind::Protocol,"bad reply"));
        screen[1].ja=L"時刻";
        gate.observe(L"second",&screen);
        suite.test(!attempt([&]{gate.checkLabel(L"説明");}) && attempt([&]{gate.checkLabel(L"時刻");}) &&
                   !gate.snapshot().blocked(now) && gate.labelRetry()==now+2s,
                   L"Unrelated changes preserve individual cooldown without blocking the scene");
        now+=2s;
        gate.labelFailed(L"説明",TranslationFailure(FailureKind::Protocol,"bad reply"));
        gate.observe(L"third",&screen);
        now+=24h;
        suite.test(!attempt([&]{gate.checkLabel(L"説明");}),L"Second failure remains suppressed across sibling changes");
        screen.erase(screen.begin());
        gate.observe(L"fourth",&screen);
        suite.test(bool(attempt([&]{gate.checkLabel(L"説明");})),L"Retire missing label failure");
    }
    for(int code:{400,200}){
        Reply bad{code,"{}",{}};
        Mock mock({bad,bad,good,bad,bad});
        auto now=Clock::now();
        Server client(mock.config(OpenAiCompat),[&]{return now;});
        Cache cache;
        Blocks requestsUi={{BlockKind::Ui,{},L"一番長い手紙",{}},{BlockKind::Ui,{},L"二番目",{}},{BlockKind::Ui,{},L"次へ",{}}};
        auto run=[&]{
            auto batch=client.beginBatch(requestsUi);
            return translateUi(requestsUi,cache,[&](const Str& text,const Cancel& cancel){
                return client.translate(text,{},cancel,true,batch);
            },running,{},1,false,client.cacheKeys());
        };
        bool isolated=!run() && mock.count==3 && requestsUi[2].ko==L"성공" && !client.failure().blocked(now) &&
                      !run() && mock.count==3;
        now+=3s;
        int expected=code==400?3:5;
        suite.test(isolated && !run() && mock.count==expected && !run() && mock.count==expected &&
                   client.labelRetry()==Clock::time_point::max(),L"UI failures isolated per input / "+std::to_wstring(code));
    }
    for(auto code:{429,503,401,456}){
        Mock mock({good,{code,"",{}},good});
        Server client(mock.config(OpenAiCompat));
        Cache cache(suite.scratch/(L"partial-"+std::to_wstring(code)+L".json"));
        Blocks rows={{BlockKind::Ui,{},L"一番長い手紙",{}},{BlockKind::Ui,{},L"二番目",{}},{BlockKind::Ui,{},L"次へ",{}}},rendered;
        const auto batch=client.beginBatch(rows);
        auto result=translateUi(rows,cache,[&](auto& text,auto& cancel){
            return client.translate(text,{},cancel,true,batch);
        },running,[&](const Blocks& visible){rendered=visible;},1,code==503 || code==456,client.cacheKeys());
        const auto failure=client.failure();
        const auto& prefix=client.cacheKeys().ui;
        suite.test(!result && result.error().message==failure.notice && mock.count==2 &&
            failure.blocked(Clock::now()) && failure.suspended()==(code==401 || code==456) &&
            rows[0].ko==L"성공" && rows[1].ko.empty() && rows[2].ko.empty() &&
            rendered.size()==1 && rendered[0].ko==rows[0].ko &&
            cache.get(prefix+rows[0].ja)==rows[0].ko && cache.get(prefix+rows[1].ja).empty(),
            L"Partial UI retained, rendered and cached / "+std::to_wstring(code));
    }
    // An already completed slot may post its reply after a sibling fails.
    Blocks parallel={{BlockKind::Ui,{},L"先頭",{}},{BlockKind::Ui,{},L"後続",{}}};
    Cache drained(suite.scratch/L"drained.json");
    std::barrier sync(2);
    auto result=translateUi(parallel,drained,[&](const Str& text,const Cancel& cancel){
        sync.arrive_and_wait();
        if(text==L"後続")throw TranslationFailure(FailureKind::RateLimit,"limited");
        auto until=Clock::now()+1s;
        while(!cancel() && Clock::now()<until)Sleep(1);
        return Str(L"완료");
    },running,{},2);
    suite.test(!result && parallel[0].ko==L"완료" && drained.get(L"ui|先頭")==L"완료",
               L"Drain successful slot even after failure signal");

    Reply cut{200,R"({"choices":[{"finish_reason":"length","message":{"content":"일부"}}]})",{}};
    Mock broken({cut,cut,good,{200,"invalid",{}},good,{200,R"({"choices":[{"message":{"content":""}}]})",{}},good});
    auto c=broken.config(OpenAiCompat);
    auto policyTime=Clock::now();
    auto timeSource=[&]{return policyTime;};
    Server client(c,timeSource);
    auto ask=[&](const Str& text){return attempt([&]{return client.translate(text,{},running);});};
    auto start=policyTime;
    auto first=ask(source);
    auto state=client.failure();
    suite.test(!first && state.kind==FailureKind::Protocol && state.retryAt==start+2s &&
               !state.waitingForInput() && !ask(source) && broken.count==1,
               L"Truncated 200 enters backoff without duplicate requests");
    policyTime+=2s-1ms;
    suite.test(!ask(source) && broken.count==1,L"Truncated reply still blocked one millisecond before retry");
    policyTime+=1ms;
    suite.test(client.healthy(),L"Protocol retry allowed at deadline");
    policyTime+=5ms;
    suite.test(!ask(source) && client.failure().waitingForInput() && !ask(source) && broken.count==2,
               L"Repeated bad completion waits for changed input");
    suite.test(ask(L"新しい文").value_or(L"")==L"성공" && client.failure().kind==FailureKind::None,
               L"Changed input releases protocol suppression");
    suite.test(!ask(source) && client.failure().kind==FailureKind::Protocol &&
               ask(L"別の文").value_or(L"")==L"성공",L"Malformed JSON throttled per input");
    suite.test(!ask(source) && client.failure().kind==FailureKind::Protocol,L"Empty translation enters protocol backoff");
    c.externalModel=L"updated";client.configure(c);
    suite.test(ask(source).value_or(L"")==L"성공" && broken.count==7,L"Configuration change releases protocol suppression");

    // Speaker-only story replies strip to empty and must enter protocol backoff + suppression.
    Reply speakerOnly{200,R"({"choices":[{"finish_reason":"stop","message":{"content":"まどか："}}]})",{}};
    bool rejected=false;
    try{stripSpeaker(L"まどか：",L"まどか：",L"注意：ここだよ",L"마도카");}
    catch(const TranslationFailure& error){rejected=error.kind==FailureKind::Protocol;}
    suite.test(rejected && stripSpeaker(L"마도카：주의：여기야",L"まどか：",L"注意：ここだよ",L"마도카")==L"마도카：주의：여기야",
               L"Speaker-only reply rejected for a labeled source while nonempty labels are preserved");

    // Keep the Japanese batch identity constant. Initially the title already
    // has a translation, so only the dialogue can trigger the failure.
    Mock retry({speakerOnly,good,good});
    Server retryServer(retry.config(OpenAiCompat),timeSource);
    Cache retryCache(suite.scratch/L"dialogue-title-retry.json");
    History retryHistory;
    Blocks rows={{BlockKind::Speaker,{},L"まどか",{}},{BlockKind::Dialogue,{},L"また明日",{}},{BlockKind::EpisodeTitle,{},L"第二章",L"제2장"}};
    auto initial=translate(rows,retryServer,retryCache,retryHistory,4,running);
    auto initialState=retryServer.failure();
    suite.test(!initial && initialState.kind==FailureKind::Protocol && retry.count==1 && retryHistory.empty(),
               L"Only the dialogue fails before the title needs translation");
    rows.back().ko.clear();

    Mock echo({speakerOnly,speakerOnly,good});
    Server echoServer(echo.config(OpenAiCompat),timeSource);
    Cache echoCache(suite.scratch/L"speaker-only.json");
    History echoHistory;
    auto runStory=[&](Str line){
        Blocks blocks={{BlockKind::Speaker,{0,0,100,30},L"まどか",{}},{BlockKind::Dialogue,{0,40,300,30},std::move(line),{}}};
        return translate(blocks,echoServer,echoCache,echoHistory,4,running);
    };
    auto echoStart=policyTime;
    auto echoFirst=runStory(L"こんにちは");
    auto echoState=echoServer.failure();
    suite.test(!echoFirst && echoState.kind==FailureKind::Protocol && echoState.retryAt==echoStart+2s &&
               !echoState.waitingForInput() && !runStory(L"こんにちは") && echo.count==1,
               L"Speaker-only reply enters protocol backoff without immediate retries");
    policyTime+=2s-1ms;
    suite.test(initialState.retryAt==echoState.retryAt && !retryServer.healthy() &&
               !runStory(L"こんにちは") && echo.count==1,L"Both story gates block until the exact deadline");
    policyTime+=1ms;
    suite.test(retryServer.healthy() && echoServer.healthy(),L"Both story gates open at the deadline");
    policyTime+=5ms;
    auto retried=translate(rows,retryServer,retryCache,retryHistory,4,running);
    suite.test(retried && retry.count==3 && rows[1].ko==L"성공" && rows[2].ko==L"성공" &&
               retryServer.failure().kind==FailureKind::None,
               L"Successful dialogue retry clears the gate even with a pending episode title");
    suite.test(!runStory(L"こんにちは") && echoServer.failure().waitingForInput() && !runStory(L"こんにちは") && echo.count==2,
               L"Repeated speaker-only reply suppresses unchanged story input");
    suite.test(bool(runStory(L"別の台詞")) && echoServer.failure().kind==FailureKind::None && echo.count==3,
               L"Changed story input clears speaker-only protocol suppression");

    StoryTracker tracker;
    Blocks center={{BlockKind::Dialogue,{480,400,960,48},L"物語の始まり",{}}};
    center.front().narration=true;
    auto now=Clock::now();
    tracker.observeStory({},now,true);
    tracker.acceptStoryRead(center,true,NarrationScan::Confirmed,now);
    tracker.retryTranslation(true,now);
    suite.test(tracker.storyPass(now+2s,210,false)==NarrationScan::Confirmed,
               L"Backoff retry re-reads unchanged centered narration");
}
void checkResponses(TestSuite& suite){
    const Reply health{200,R"({"status":"ok"})",{}};
    const Reply fallback{404,"",{}};
    Mock local({health,{200,"",{}},{204,"",{}},{200,"<html>login</html>",{}},
                {200,R"({"status":"loading"})",{}},{200,R"({"ok":true})",{}}});
    Server localServer(Config{});
    ServerTestAccess::loopback(localServer,local.url);
    suite.test(localServer.healthy(),L"Local status ok is ready");
    for(int i=0;i<4;++i)suite.test(!localServer.healthy(),L"Local non-ready 2xx rejected / "+std::to_wstring(i));
    suite.test(localServer.healthy() && local.count==6,L"Local probe recovers on explicit ok");
    const Reply valid{200,R"({"choices":[{"finish_reason":"stop","message":{"content":"비밀 마법"}}]})",{}};
    {
        Server modelClient(Config{});
        Mock models({health,{200,R"({"status":"ok","model":"plamo-3-translate-8b-Q4_K_M.gguf"})",{}},
                     {200,R"({"status":"ok","model":"plamo-3-translate-2b-Q4_K_M.gguf"})",{}}});
        ServerTestAccess::loopback(modelClient,models.url);
        ServerTestAccess::managed(modelClient,[]{return translation_detail::JobState::running;});
        auto check=[&]{
            auto result=modelClient.probeModel(SetupBackend::Plamo3Fast,running,Clock::now()+2s);
            return modelClient.confirmModel(result);
        };
        suite.test(!check() && !check() && !attempt([&]{return modelClient.cacheKeys();}) && check() &&
                   modelClient.cacheKeys().ui.contains(L"|2b|"),L"Managed /health requires exact loaded model before cache access");
    }
    {
        bool owned=false;
        Server client(Config{});
        Mock legacy({health,health,{200,R"({"status":"ok","model":""})",{}},
                     {200,R"({"status":"ok","model":"plamo-3-translate-2b-Q4_K_M.gguf"})",{}},
                     {200,R"({"status":"ok","model":"plamo-3-translate-8b-Q4_K_M.gguf"})",{}}});
        ServerTestAccess::loopback(client,legacy.url);
        ServerTestAccess::legacyFast(client,owned);
        auto check=[&]{
            return client.confirmModel(client.probeModel(SetupBackend::Plamo3Fast,running,Clock::now()+2s));
        };
        suite.test(!check() && !attempt([&]{return client.cacheKeys();}),L"Legacy health rejects unowned listener");
        owned=true;
        suite.test(check() && client.cacheKeys().ui.contains(L"|8b|"),L"Owned legacy Fast 8B accepts status-only health");
        suite.test(!check() && !check() && !attempt([&]{return client.cacheKeys();}),
                   L"Owned Fast rejects explicit empty and mismatching model fields");
        suite.test(check() && client.cacheKeys().ui.contains(L"|8b|"),L"Owned Fast accepts matching explicit model");
    }
    Mock replaced({valid,valid});
    ServerTestAccess::loopback(localServer,replaced.url);
    using translation_detail::JobState;
    int samples=0;
    ServerTestAccess::managed(localServer,[&]{return ++samples==1?JobState::running:JobState::unknown;});
    localServer.confirmModel({L"plamo-3-translate-2b-Q4_K_M.gguf",{}});
    auto rejected=attempt([&]{return localServer.translate(source,{},running);});
    suite.test(!rejected && rejected.error().message.contains(L"관리 서버") && replaced.count==1,
               L"Valid loopback response cannot confirm an unknown managed job");
    {
        Cache cache;
        auto state=JobState::unknown;
        ServerTestAccess::managed(localServer,[&]{return state;});
        auto batch=[&]{
            const auto keys=localServer.cacheKeys();
            Blocks rows{{BlockKind::Ui,{},source,{}}};
            return translateUi(rows,cache,[&](const Str& text,const Cancel& cancel){
                return localServer.translate(text,{},cancel,true);
            },running,{},1,false,keys);
        };
        auto blocked=attempt(batch);
        bool deferred=!blocked && replaced.count==1 && cache.size()==0;
        state=JobState::running;
        deferred&=!attempt(batch);
        localServer.confirmModel({L"plamo-3-translate-2b-Q4_K_M.gguf",{}});
        suite.test(deferred && batch() && replaced.count==2 && cache.get(Str(L"ui|")+source).empty() &&
                   cache.get(localServer.cacheKeys().ui+source)==translated,
                   L"Unknown to running retries only in the managed cache namespace");
    }
    Mock remote({health,{200,R"({"ok":true})",{}},{200,"{}",{}},{200,R"({"status":"loading model"})",{}},
                 {200,R"({"status":"error"})",{}},{200,R"({"error":"offline","ok":true})",{}},
                 {200,R"({"status":"ok","ok":false})",{}},{200,R"({"data":[{"id":"m"}]})",{}}});
    Server server(remote.config(RemotePlamo));
    suite.test(server.healthy() && server.healthy(),L"Recognize explicit healthy PLaMo responses");
    for(int i=0;i<6;++i)suite.test(!server.healthy(),L"Reject missing, negative or conflicting remote health");
    for(auto malformed:{R"({"data":[{"id":"model-id"},{}]})",R"({"data":[1]})",R"({"data":[{"id":" "}]})",
                        R"({"data":[{"id":123}]})",R"({"data":[{"id":""}]})",R"({"data":{}})"}){
        Reply invalid{200,malformed,{}};
        Mock models({invalid,fallback,invalid});
        server.configure(models.config(OpenAiCompat));
        suite.test(!attempt([&]{server.testConnection();}),L"Reject malformed OpenAI model entry");
        server.configure(models.config(RemotePlamo));
        suite.test(!server.healthy() && models.count==3,L"Reject malformed PLaMo fallback models");
    }
}
void healthRecovery(TestSuite& suite){
    for(int code:{400,413,422}){
        Mock invalid({{code,"",{}},{200,R"({"ok":true})",{}}});
        Server client(invalid.config(RemotePlamo));
        bool transient=false;
        try{client.testConnection();}catch(const TranslationFailure& error){transient=error.kind==FailureKind::Transient;}
        TranslationGate gate;
        auto time=Clock::now();
        gate.failed(TranslationFailure(FailureKind::Input,"health"),time);
        suite.test(transient && gate.snapshot().retryAt==time+2s && client.healthy(),
                   L"Remote health has no input to suspend / HTTP "+std::to_wstring(code));
    }
    Mock mock({{200,"malformed",{}},{200,"{}",{}},{200,R"({"status":"ok"})",{}}});
    auto config=mock.config(RemotePlamo);
    auto now=Clock::now();
    Server server(config,[&]{return now;});
    ConnectionProbe probe;
    for(unsigned i=0;i<3;++i){
        require(!server.failure().blocked(now),"Remote health polling stalled");
        probe.start(config,1);
        std::optional<ConnectionProbe::Outcome> outcome;
        auto deadline=Clock::now()+3s;
        while(!outcome && Clock::now()<deadline){Sleep(5);outcome=probe.take(1);}
        require(outcome.has_value(),"Remote health probe timed out");
        if(outcome->failure)server.reportFailure(*outcome->failure);
        auto state=server.failure();
        if(i<2){
            suite.test(!outcome->online && state.kind==FailureKind::Protocol && state.blocked(now) &&
                !state.waitingForInput() && state.retryAt==now+2s,L"Malformed remote health stays on timed retry");
            now+=2s;
        }else suite.test(outcome->online && !outcome->failure && !state.blocked(now) && mock.count==3 &&
            std::ranges::all_of(mock.requests,[](auto& request){return request.starts_with("GET /health ");}),
            L"Remote health recovers after two malformed responses without input changes");
    }
}
void connections(TestSuite& suite){
    Reply html{200,"<html>login</html>",{}};
    Mock mock({html,html,{200,"{}",{}},{200,R"({"data":[{"id":"another"}]})",{}},
               {404,"",{}},html});
    Server server(mock.config(RemotePlamo));
    suite.test(!attempt([&]{server.testConnection();}),L"Reject HTML health response");
    server.configure(mock.config(OpenAiCompat));
    suite.test(!attempt([&]{server.testConnection();}) && !attempt([&]{server.testConnection();}),
               L"Reject HTML and missing models array");
    suite.test(server.testConnection()==L"연결 성공 · 모델 목록에서 미확인",L"Reachable server without exact model ID");
    server.configure(mock.config(RemotePlamo));
    suite.test(!attempt([&]{server.testConnection();}),L"Reject HTML models fallback");
    Config secure;secure.provider=OpenAiCompat;secure.externalEndpoint=L"https"+mock.url.substr(4);secure.externalModel=L"m";
    suite.test(Server(secure).isConfiguredReady(),L"HTTPS session accepts restricted TLS protocol flags");
    Mock slow({{404,"",{},1100ms},{200,"{}",{},2200ms}});
    ConnectionProbe probe;
    auto start=Clock::now();
    probe.start(slow.config(RemotePlamo),4);
    suite.test(ms(start)<500 && probe.running(),L"Remote probe returns without waiting for HTTP");
    std::optional<ConnectionProbe::Outcome> outcome;
    while(!outcome && ms(start)<3200){Sleep(10);outcome=probe.take(4);}
    suite.test(outcome && !outcome->online && outcome->failure && slow.count==2 && ms(start)<3200,
               L"Health and fallback share a 2.5-second deadline");
    Mock stale({{200,R"({"status":"ok"})",{}},{200,R"({"status":"ok"})",{},2000ms}});
    probe.start(stale.config(RemotePlamo),5);
    auto until=Clock::now()+1s;
    bool ignored=true;
    while(probe.running() && Clock::now()<until){Sleep(5);ignored&=!probe.take(6);}
    suite.test(ignored && !probe.running(),L"Discard results from old translation generation");
    probe.start(stale.config(RemotePlamo),6);
    until=Clock::now()+1s;
    while(stale.count<2 && Clock::now()<until)Sleep(5);
    start=Clock::now();probe.cancel();
    suite.test(stale.count==2 && !probe.running() && ms(start)<500,L"Cancel and join outstanding remote probe");
}
void deepL(TestSuite& suite,const History& h){
    for(auto invalid:{LR"({"character_count":1.1,"character_limit":2})",LR"({"character_count":1,"character_limit":2.3})",
                       L"{}",LR"({"character_count":1})",LR"({"character_limit":2,"character_count":-1})",
                       LR"({"character_count":2,"character_limit":"3"})",L"<html>hello</html>"})
        suite.test(!attempt([&]{deepLUsage(JsonObject::Parse(invalid));}),L"Reject invalid DeepL usage");
    for(auto prefix:{L"마도카：",L"まどか："})suite.test(
        stripSpeaker(Str(prefix)+L"오전 10:30에 만나자",L"まどか：",L"午前10:30に会おう",L"마도카")==L"오전 10:30에 만나자",
        L"Strip verified speaker before a timestamp");
    auto ep=parseEndpoint(DeepL,deepLUrl(false));
    auto auth=authorization(DeepL,secret);
    auto body=deepLPayload(source,h,false);
    suite.test(ep.chatRoute==L"/v2/translate" && ep.testRoute==L"/v2/usage" &&
        auth.view()==L"Authorization: DeepL-Auth-Key mock-api-key-A926\r\n" &&
        !Str(body.Stringify()).contains(secret),L"DeepL header and fixed routes");
    suite.test(body.GetNamedArray(L"text").GetStringAt(0)==source && str(body,L"source_lang")==L"JA" &&
        str(body,L"target_lang")==L"KO" && str(body,L"context")==L"昨日\n今日" &&
        !deepLPayload(source,h,true).HasKey(L"context"),L"DeepL story context and UI isolation");
    auto reply=parseDeepL(JsonObject::Parse(LR"({"translations":[{"text":"마도카： 안녕"}]})"));
    suite.test(stripSpeaker(reply,L"まどか：",L"こんにちは",L"마도카")==L"안녕" &&
        stripSpeaker(L"まどか：안녕",L"まどか：",L"こんにちは")==L"안녕",L"DeepL speaker echo in either language");
    suite.test(deepLUsage(JsonObject::Parse(LR"({"character_count":7,"character_limit":500})")).contains(L"7 / 500"),
               L"DeepL usage counts");
}
void providerProbes(TestSuite& suite,const History& h){
    Config cfg;cfg.provider=OpenAiCompat;cfg.externalEndpoint=defaultChatUrl;cfg.externalModel=defaultChatModel;
    auto ep=translationEndpoint(cfg);
    cfg.apiKeyOrigin=ep.origin;cfg.apiKeyDpapi=protectApiKey(secret,cfg.provider,ep.origin);
    suite.test(ep.openRouter && ep.testRoute==L"/api/v1/key" &&
        parseEndpoint(OpenAiCompat,L"https://OPENROUTER.ai:443/api/v1/chat/completions").openRouter &&
        !parseEndpoint(OpenAiCompat,L"https://example.com/api/v1").openRouter &&
        !parseEndpoint(OpenAiCompat,L"https://openrouter.ai:444/api/v1").openRouter,L"Canonical OpenRouter key probe only");
    for(auto model:{L"owner/..",L"owner/model?token=x",L"owner/slug/other",L"owner/%2e",L"owner/slug:free"})
        suite.test(openRouterModelRoute(model).empty(),L"Unsafe or variant model stays out of probe URL");
    Reply key{200,R"({"data":{"label":"example","usage":0}})",{}};
    Mock router({key,{200,R"({"data":{"id":"qwen/qwen3-30b-a3b-instruct-2507"}})",{}},key,{404,"",{}},
                 {200,R"({"data":{}})",{}}});
    Server server(cfg);ServerTestAccess::loopback(server,router.url);
    suite.test(server.testConnection()==L"연결 성공 · API 키와 모델 확인됨" && router.count==2 &&
        router.requests[0].starts_with("GET /api/v1/key ") &&
        router.requests[0].contains("Authorization: Bearer mock-api-key-A926\r\n") &&
        router.requests[1].starts_with("GET /api/v1/model/qwen/qwen3-30b-a3b-instruct-2507 "),
        L"OpenRouter validates credentials before a single model lookup");
    suite.test(server.testConnection().contains(L"모델 미확인") && !attempt([&]{server.testConnection();}) &&
        router.count==5,L"Model 404 is distinct from missing key metadata");
    for(auto [code,kind]:{std::pair{401,FailureKind::Auth},std::pair{402,FailureKind::Quota},std::pair{429,FailureKind::RateLimit}}){
        Mock rejected({{code,utf(secret),{}}});
        server.configure(cfg);ServerTestAccess::loopback(server,rejected.url);
        suite.test(!attempt([&]{server.testConnection();}) && server.failure().kind==kind &&
            server.failure().suspended()==(code!=429) && !server.healthy() && rejected.count==1,
            L"OpenRouter key failure / "+std::to_wstring(code));
    }
    for(bool pro:{false,true}){
        Config tier;tier.provider=DeepL;tier.deepLPro=pro;
        tier.apiKeyOrigin=translationEndpoint(tier).origin;
        tier.apiKeyDpapi=protectApiKey(secret,DeepL,tier.apiKeyOrigin);
        Mock mock({{200,R"({"translations":[{"text":"비밀 마법"}]})",{}},
                   {200,R"({"character_count":7,"character_limit":500})",{}}});
        server.configure(tier);ServerTestAccess::loopback(server,mock.url);
        suite.test(tier.apiKeyOrigin==Str(deepLUrl(pro))+L":443" && server.healthy() && !mock.count &&
            server.translate(source,h,running)==translated && server.testConnection().contains(L"7 / 500") &&
            mock.count==2 && mock.requests[0].starts_with("POST /v2/translate ") &&
            mock.requests[0].ends_with(utf(deepLPayload(source,h,false).Stringify())) &&
            mock.requests[1].starts_with("GET /v2/usage ") &&
            std::ranges::all_of(mock.requests,[](auto& r){return r.contains("Authorization: DeepL-Auth-Key mock-api-key-A926\r\n");}),
            L"DeepL tier transport / "+tier.apiKeyOrigin);
    }
}
void serviceErrors(TestSuite& suite){
    using enum FailureKind;
    auto check=[&](TranslateProvider provider,int code,std::string data,FailureKind expected){
        auto now=Clock::now();
        Mock mock({{code,std::move(data),{}},{200,"{}",{}}});
        Server server(cloudConfig(provider),[&]{return now;});
        ServerTestAccess::loopback(server,mock.url);
        auto call=[&]{server.translate(source,{},running);};
        auto result=attempt(call);
        auto state=server.failure();
        suite.test(!result && !result.error().message.contains(secret) && state.kind==expected &&
            state.suspended()==(expected==Auth || expected==Quota) && !server.healthy() && !attempt(call) &&
            mock.count==1,L"Structured error classification / "+Str(providerKey(provider))+L" / "+std::to_wstring(code));
        now+=60s;
        if(expected==RateLimit)suite.test(server.healthy(),L"Temporary rate limit expires");
        if(expected==Input){
            suite.test(state.waitingForInput() && !attempt(call) && mock.count==1,L"Bad input waits indefinitely");
            (void)attempt([&]{server.translate(L"別の文",{},running);});
            suite.test(mock.count==2,L"Changed input resumes after deterministic failure");
        }
    };
    for(auto reason:{"userRateLimitExceeded","rateLimitExceeded","dailyLimitExceeded","quotaExceeded","billingNotEnabled",
                     "forbidden","accessNotConfigured","keyInvalid","badRequest"}){
        std::string_view value=reason;
        auto expected=value.ends_with("LimitExceeded") && value!="dailyLimitExceeded"?RateLimit:
            value=="dailyLimitExceeded" || value=="quotaExceeded" || value=="billingNotEnabled"?Quota:Auth;
        check(GoogleTranslate,value=="badRequest"?400:403,
            R"({"error":{"message":"mock-api-key-A926","errors":[{},{"reason":")"+std::string(reason)+R"("}]}})",expected);
    }
    check(GoogleTranslate,400,R"({"error":{"status":"API_KEY_INVALID"}})",Auth);
    check(GoogleTranslate,403,R"({"error":{"status":"RESOURCE_EXHAUSTED","message":"User Rate Limit Exceeded"}})",RateLimit);
    check(GoogleTranslate,403,R"({"error":{"status":"RESOURCE_EXHAUSTED"}})",Quota);
    check(GoogleTranslate,403,R"({"error":{"message":"User Rate Limit Exceeded"}})",RateLimit);
    check(GoogleTranslate,403,R"({"error":{"message":"Daily Limit Exceeded"}})",Quota);
    check(GoogleTranslate,403,R"({"error":{"message":"fake rateLimitExceeded mock-api-key-A926"}})",Auth);
    check(GoogleTranslate,403,std::string(17000,' ')+R"({"error":{"message":"User Rate Limit Exceeded"}})",Auth);
    check(AzureTranslator,403,R"({"error":{"code":403000}})",Auth);
    check(AzureTranslator,403,R"({"error":{"code":403001}})",Quota);
    for(int code:{400035,400036,400050,400074,401000,401001,401015,403002,403003,429000,429001,429002}){
        check(AzureTranslator,code/1000==403?403:400,
            R"({"error":{"code":)"+std::to_string(code)+R"(,"message":"mock-api-key-A926"}})",
            code<401000?Input:code<403000?Auth:code<429000?Quota:RateLimit);
    }
    check(AzureTranslator,429,"{}",RateLimit);
    check(AzureTranslator,400,R"({"error":{"code":"403001"}})",Input);
}
void cloudTransport(TestSuite& suite,const History& h){
    providerProbes(suite,h);
    serviceErrors(suite);
    constexpr auto azureReply=R"([{"translations":[{"text":" 비밀 마법 "}]}])";
    constexpr auto googleReply=R"({"data":{"translations":[{"translatedText":" 비밀 마법 "}]}})";
    auto a=azurePayload(source);
    auto g=googlePayload(source);
    suite.test(a.Size()==1 && a.GetObjectAt(0).Size()==1 && str(a.GetObjectAt(0),L"Text")==source &&
               parseAzure(wide(azureReply))==translated,L"Azure array payload and trimmed translation");
    suite.test(g.Size()==4 && g.GetNamedArray(L"q").Size()==1 && g.GetNamedArray(L"q").GetStringAt(0)==source &&
        str(g,L"source")==L"ja" && str(g,L"target")==L"ko" && str(g,L"format")==L"text" &&
        parseGoogle(JsonObject::Parse(wide(googleReply)))==translated,L"Google v2 text payload and trimmed translation");
    auto protocol=[](auto fn){
        try{fn();}catch(const TranslationFailure& failure){return failure.kind==FailureKind::Protocol;}
        return false;
    };
    for(auto data:{L"not JSON",L"{}",L"[]",L"[{}]",LR"([{"translations":[]}])",
                   LR"([{"translations":[{"text":"가"}]},{}])",LR"([{"translations":[{"text":"가"},{"text":"나"}]}])",
                   LR"([{"translations":[{"text":"　"}]}])",LR"([{"translations":[{"text":123}]}])"})
        suite.test(protocol([&]{parseAzure(data);}),L"Reject malformed Azure response");
    for(auto data:{L"{}",LR"({"data":{"translations":[]}})",LR"({"data":{"translations":[{}]}})",
                   LR"({"data":{"translations":[{"translatedText":"가"},{}]}})",
                   LR"({"data":{"translations":[{"translatedText":false}]}})",
                   LR"({"data":{"translations":[{"translatedText":" \n"}]}})"})
        suite.test(protocol([&]{parseGoogle(JsonObject::Parse(data));}),L"Reject malformed Google response");
    for(auto provider:{AzureTranslator,GoogleTranslate}){
        bool azure=provider==AzureTranslator;
        auto cfg=cloudConfig(provider,azure?L"koreacentral":L"");
        Mock idle({{200,"{}",{}}});
        Server capped(cfg);ServerTestAccess::loopback(capped,idle.url);
        Str large(azure?50001:33333,L'あ');
        suite.test(!attempt([&]{capped.translate(large,h,running);}) && capped.failure().waitingForInput() &&
            !idle.count,L"Reject oversized request before transmission including UTF-8 envelope");
        for(auto bad:{R"(\uD800)",R"(\uDFFF)",R"(\u0000)","\xc0\xaf"}){
            auto response=std::string(azure?R"([{"translations":[{"text":"a)":R"({"data":{"translations":[{"translatedText":"a)")+
                          bad+(azure?R"(b"}]}])":R"(b"}]}})");
            Mock corrupt({{200,response,{}}});
            Server client(cfg);ServerTestAccess::loopback(client,corrupt.url);
            suite.test(protocol([&]{client.translate(source,h,running);}),L"Reject malformed Unicode in translation");
        }
        auto ep=translationEndpoint(cfg);
        suite.test(ep.chatRoute==(azure?L"/translate?api-version=3.0&from=ja&to=ko":L"/language/translate/v2") &&
            ep.testRoute==(azure?ep.chatRoute:L"/language/translate/v2/languages?target=ko"),L"Fixed cloud routes");
        Mock mock({{200,azure?azureReply:googleReply,{}},
                   {200,azure?R"([{"translations":[{"text":"아"}]}])":R"({"data":{"languages":[{"language":"ko"}]}})",{}},
                   {200,azure?R"([{"translations":[{"text":"あ"}]}])":R"({"data":{"languages":[]}})",{}},
                   {200,azure?"[]":R"({"data":{"languages":[{"language":"ja"},{}]}})",{}},
                   {200,"malformed",{}}});
        Server server(cfg);
        ServerTestAccess::loopback(server,mock.url);
        suite.test(server.healthy() && server.healthy() && !mock.count,L"Cloud ready without polling");
        suite.test(server.translate(L"魔法",{},running,true)==L"마법" && !mock.count,L"Exact UI terms stay local");
        suite.test(server.translate(source,h,running)==translated && server.testConnection()==
            (azure?L"연결 성공 · Azure 번역 확인됨":L"연결 성공 · Google 번역 확인됨"),L"Cloud translation and test probe");
        auto header=authorization(provider,secret,cfg.azureRegion);
        auto& post=mock.requests[0];
        auto& probe=mock.requests[1];
        suite.test(mock.count==2 && post.starts_with("POST "+utf(ep.chatRoute)+" ") &&
            post.ends_with(azure?utf(a.Stringify()):utf(g.Stringify())) &&
            probe.starts_with((azure?"POST ":"GET ")+utf(ep.testRoute)+" ") &&
            probe.ends_with(azure?utf(azurePayload(L"あ").Stringify()):"\r\n\r\n") &&
            post.contains(utf(header.view())) && probe.contains(utf(header.view())) &&
            !post.contains("key=") && !probe.contains("key="),L"Cloud header-only key and exact wire requests");
        suite.test(protocol([&]{server.testConnection();}) && protocol([&]{server.testConnection();}),
                   L"Require Korean probe or valid nonempty languages");
        suite.test(protocol([&]{server.translate(source,h,running);}) && !server.healthy() &&
            server.failure().kind==FailureKind::Protocol && mock.count==5,L"Bad cloud JSON triggers backoff");
        for(int code:{400,401,403}){
            if(azure && code==400)continue;
            Mock error({{code,utf(secret),{}},{200,"{}",{}}});
            server.configure(cfg);ServerTestAccess::loopback(server,error.url);
            auto translate=[&]{server.translate(source,h,running);};
            auto answer=attempt(translate);
            suite.test(!answer && answer.error().message==(azure?L"인증 실패: API 키·리전을 확인하세요":
                L"인증 실패 또는 API 설정 오류: API 키·Translation API 활성화를 확인하세요") &&
                server.failure().kind==FailureKind::Auth && server.failure().suspended() &&
                !server.healthy() && !attempt(translate) && error.count==1,L"Cloud auth suspension / "+std::to_wstring(code));
            Mock rejected({{code,utf(secret),{}},{200,"{}",{}}});
            server.configure(cfg);ServerTestAccess::loopback(server,rejected.url);
            suite.test(!attempt([&]{server.testConnection();}) && server.failure().suspended() &&
                !attempt([&]{server.testConnection();}) && !attempt(translate) && rejected.count==1,
                L"Failed cloud probe suspends this client / "+std::to_wstring(code));
        }
    }
    diag::stop();
    auto log=readFile(suite.scratch/L"logs/overlay.log");
    suite.test(log.contains(L"/translate HTTP=") && log.contains(L"/language/translate/v2/languages HTTP=") &&
        !log.contains(L"?api-version") && !log.contains(L"?target=") && !log.contains(secret) &&
        !log.contains(source) && !log.contains(translated) && !log.contains(L"Ocp-Apim-") && !log.contains(L"X-Goog-"),
        L"Cloud logs exclude keys, headers, queries and text");
}
void pfnTransport(TestSuite& suite,const History& h){
    auto file=suite.scratch/L"pfn.json";
    saveFile(file,LR"({"translation_provider":"pfn_plamo"})");
    Config cfg;cfg.load(file);
    suite.test(cfg.provider==PfnPlamo && cfg.externalEndpoint==pfnPlamoUrl &&
        cfg.externalModel==L"plamo-3.0-translate-trial" && !Server(cfg).isConfiguredReady() &&
        !attempt([]{authorization(PfnPlamo,L"");}),L"PFN defaults and mandatory API key");
    cfg.apiKeyOrigin=translationEndpoint(cfg).origin;
    cfg.apiKeyDpapi=protectApiKey(secret,cfg.provider,cfg.apiKeyOrigin);
    cfg.externalModel=L"plamo-3.0-translate";
    cfg.save(file);
    Config saved;saved.load(file);
    auto key=unprotectApiKey(saved.apiKeyDpapi,PfnPlamo,saved.apiKeyOrigin);
    suite.test(saved.sameTranslation(cfg) && key && key->view()==secret && !readFile(file).contains(secret) &&
        !unprotectApiKey(saved.apiKeyDpapi,OpenAiCompat,saved.apiKeyOrigin) &&
        !unprotectApiKey(saved.apiKeyDpapi,PfnPlamo,L"https://other.example:443"),
        L"PFN model and ciphertext round trip, isolated by origin and provider");
    const Reply ok{200,R"({"choices":[{"message":{"content":"비밀 마법"},"finish_reason":"stop"}]})",{}};
    Mock mock({ok,ok,ok,{200,R"({"choices":[{"message":{"content":"こんにちは。"},"finish_reason":"stop"}]})",{}},
               {401,utf(secret),{}}});
    Server server(saved);
    ServerTestAccess::loopback(server,mock.url);
    suite.test(server.healthy() && mock.count==0 && server.cacheKeys().story.ends_with(L"|plamo-3.0-translate|story|"),
               L"PFN health is passive and cache includes selected model");
    suite.test(server.translate(source,h,running)==translated,L"PFN story completion");
    auto body=mock.body();
    auto messages=body.GetNamedArray(L"messages");
    auto languages=body.GetNamedObject(L"chat_template_kwargs");
    auto entries=languages.GetNamedArray(L"glossary");
    const wchar_t* expected[]={L"昨日",L"어제",L"今日",L"오늘",source};
    bool ordered=messages.Size()==std::size(expected);
    for(unsigned i=0;ordered && i<messages.Size();++i){
        auto item=messages.GetObjectAt(i);
        ordered=item.Size()==2 && str(item,L"role")==((i%2)?L"assistant":L"user") && str(item,L"content")==expected[i];
    }
    suite.test(ordered && body.Size()==4 && str(body,L"model")==saved.externalModel &&
        body.GetNamedNumber(L"temperature")==0 && !body.HasKey(L"max_tokens") &&
        languages.Size()==3 && str(languages,L"source_lang")==L"ja" && str(languages,L"target_lang")==L"ko" &&
        entries.Size()==2 && str(entries.GetObjectAt(0),L"source")==L"魔法" &&
        str(entries.GetObjectAt(0),L"target")==L"마법" && str(entries.GetObjectAt(1),L"source")==L"昨日",
        L"PFN pairs and final user only, template languages and matched glossary without local options");
    auto trial=cloudConfig(PfnPlamo);
    server.configure(trial);ServerTestAccess::loopback(server,mock.url);
    const Str longUi=L"あまどか"+Str(512,L'文');
    suite.test(server.translate(longUi,h,running,true)==translated &&
               server.testConnection().contains(L"PFN PLaMo"),L"PFN UI and explicit translation probe");
    for(size_t i:{1u,2u}){
        auto request=mock.body(i);
        auto inputs=request.GetNamedArray(L"messages");
        auto args=request.GetNamedObject(L"chat_template_kwargs");
        suite.test(str(request,L"model")==pfnPlamoModel && inputs.Size()==1 &&
            str(inputs.GetObjectAt(0),L"role")==L"user" &&
            str(inputs.GetObjectAt(0),L"content")== (i==1?longUi:L"こんにちは。") &&
            (i==1?!request.HasKey(L"max_tokens"):request.GetNamedNumber(L"max_tokens")==32) &&
            args.Size()==2 && str(args,L"source_lang")==L"ja" && str(args,L"target_lang")==L"ko" &&
            !args.HasKey(L"glossary"),L"PFN UI/probe omit history and unmatched kana substring");
    }
    suite.test(!attempt([&]{server.testConnection();}) && !attempt([&]{server.testConnection();}) &&
        server.failure().suspended() && mock.count==5 && std::ranges::all_of(mock.requests,[](const auto& r){
            return r.starts_with("POST /v1/chat/completions ") && r.contains("Content-Type: application/json\r\n") &&
                   r.contains("Authorization: Bearer mock-api-key-A926\r\n");
        }),L"PFN authenticated POST only, reject echo and suspend on failed authentication");
    for(auto data:{R"({"choices":[{"message":{"content":"미완성"}}]})",
                   R"({"choices":[{"finish_reason":"","message":{"content":"미완성"}}]})",
                   R"({"choices":[{"finish_reason":"length","message":{"content":"미완성"}}]})"}){
        Reply bad{200,data,{}};
        Mock malformed({bad,bad});
        server.configure(trial);ServerTestAccess::loopback(server,malformed.url);
        Cache cache;
        History history;
        Blocks rows{{BlockKind::Dialogue,{},source,{}}};
        suite.test(!attempt([&]{server.testConnection();}) && !translate(rows,server,cache,history,4,running) &&
            server.failure().kind==FailureKind::Protocol && malformed.count==2 && !cache.size() &&
            history.empty() && rows.front().ko.empty(),L"PFN probe and story require stop before cache or history commit");
    }
    Mock invalid({{400,R"({"detail":"Provide source/translation pairs followed by one user message."})",{}},ok});
    auto now=Clock::now();
    Server gated(trial,[&]{return now;});
    ServerTestAccess::loopback(gated,invalid.url);
    auto ask=[&](const Str& text){return attempt([&]{return gated.translate(text,h,running);});};
    suite.test(!ask(source) && gated.failure().kind==FailureKind::Input && gated.failure().waitingForInput(),
               L"PFN 400 immediately blocks this input");
    now+=24h;
    suite.test(!ask(source) && invalid.count==1 && ask(L"次の文").value_or(L"")==translated &&
               invalid.count==2 && gated.failure().kind==FailureKind::None,
               L"PFN 400 cannot retry on a timer and changed input releases the gate");
    diag::stop();
    auto log=readFile(suite.scratch/L"logs/overlay.log");
    suite.test(log.contains(L"pfn_plamo") && !log.contains(secret) && !log.contains(saved.apiKeyDpapi) &&
        !log.contains(trial.apiKeyDpapi) && !log.contains(L"Authorization") && !log.contains(source) &&
        !log.contains(translated),L"PFN logs exclude credentials, headers, requests and replies");
}
void transport(TestSuite& suite,const History& h){
    Reply ok{200,R"({"choices":[{"message":{"content":"비밀 마법"},"finish_reason":"stop"}]})",{}};
    Reply models{200,R"({"data":[{"id":"model-id"}]})",{}};
    {
        auto malformed=ok;
        malformed.data.insert(malformed.data.find("비밀"),1,'\xff');
        Mock local({malformed,ok});
        Server client(Config{});
        ServerTestAccess::loopback(client,local.url);
        suite.test(!attempt([&]{return client.translate(source,h,running);}) && local.count==1 &&
                   client.translate(source,h,running)==translated && local.count==2,
                   L"Local PLaMo rejects malformed UTF-8 in JSON and accepts the next valid reply");
    }
    {
        // One slot forces the sibling to be claimed after the malformed reply.
        Mock local({{200,R"({"choices":[{"message":{"content":"잘린"},"finish_reason":"length"}]})",{}},ok});
        Server client(Config{});
        ServerTestAccess::loopback(client,local.url);
        Cache cache;
        Blocks labelsToTranslate{{BlockKind::Ui,{},L"最初の項目",{}},{BlockKind::Ui,{},L"次", {}}};
        auto result=translateUi(labelsToTranslate,cache,[&](const Str& label,const Cancel& cancel){
            return client.translate(label,{},cancel,true);
        },running,{},1);
        suite.test(!result && local.count==2 && client.failure().kind==FailureKind::None &&
            labelsToTranslate[0].ko.empty() && labelsToTranslate[1].ko==translated &&
            cache.get(L"ui|最初の項目").empty() && cache.get(L"ui|次")==translated,
            L"Malformed local PLaMo label preserves later UI requests and caches only successful replies");
    }
    Mock chat({ok,models});
    auto c=chat.config(OpenAiCompat);
    Server server(c);
    suite.test(server.healthy() && chat.count==0,L"No OpenAI background requests");
    suite.test(server.translate(source,h,running)==translated && server.testConnection()==L"연결 성공 · 모델 확인됨",
               L"OpenAI end to end");
    auto body=chat.body();
    auto messages=body.GetNamedArray(L"messages");
    suite.test(chat.count==2 && chat.requests[0].starts_with("POST /v1/chat/completions ") &&
        chat.requests[1].starts_with("GET /v1/models ") &&
        std::ranges::all_of(chat.requests,[](auto& r){return r.contains("Authorization: Bearer mock-api-key-A926\r\n");}),
        L"OpenAI routes and bearer token");
    auto prompt=str(messages.GetObjectAt(0),L"content");
    suite.test(str(body,L"model")==L"model-id" && body.GetNamedNumber(L"temperature")==0 &&
        !body.GetNamedBoolean(L"stream") && body.GetNamedNumber(L"max_tokens")>0 && messages.Size()==6 &&
        str(messages.GetObjectAt(0),L"role")==L"system" && prompt.contains(L"Glossary:") &&
        prompt.contains(L"魔法 => 마법") && prompt.contains(L"昨日 => 어제") &&
        str(messages.GetObjectAt(1),L"role")==L"user" && str(messages.GetObjectAt(2),L"role")==L"assistant" &&
        str(messages.GetObjectAt(4),L"content")==L"오늘" && str(messages.GetObjectAt(5),L"content")==source,
        L"OpenAI prompt, matching terms and alternating story history");
    suite.test(openAiPayload(source,h,true,L"x").GetNamedArray(L"messages").Size()==2 &&
        parseOpenAi(JsonObject::Parse(LR"({"choices":[{"message":{"content":"내용"}}]})"))==L"내용" &&
        parseOpenAi(JsonObject::Parse(LR"({"choices":[{"finish_reason":"","message":{"content":"내용"}}]})"))==L"내용" &&
        !attempt([]{parseOpenAi(JsonObject::Parse(LR"({"choices":[{"message":{"content":" "}}]})"));}),
        L"OpenAI UI prompt and nonempty response policy");
    for(auto reason:{L"length",L"content_filter",L"tool_calls",L"other"}){
        auto response=JsonObject::Parse(LR"({"choices":[{"message":{"content":"일부"}}]})");
        put(response.GetNamedArray(L"choices").GetObjectAt(0),L"finish_reason",reason);
        suite.test(!attempt([&]{parseOpenAi(response);}),L"Reject non-stop finish / "+Str(reason));
    }
    Mock remote({ok,{404,"",{}},models});
    auto next=remote.config(RemotePlamo);
    next.externalEndpoint+=L"/v1/";
    server.configure(next);
    suite.test(server.translate(source,h,running)==translated && server.healthy() && remote.count==3 &&
        remote.requests[0].starts_with("POST /v1/chat/completions ") &&
        remote.requests[0].contains("Authorization: Bearer mock-api-key-A926\r\n") &&
        remote.requests[1].starts_with("GET /health ") && remote.requests[2].starts_with("GET /v1/models "),
        L"Hot switch to remote PLaMo and 404 fallback");
    diag::stop();
    suite.test(!readFile(suite.scratch/L"logs/overlay.log").contains(L"/health HTTP=404"),L"Expected health fallback is quiet");
    diag::start(suite.scratch);
    body=remote.body();
    auto langs=body.GetNamedObject(L"chat_template_kwargs");
    suite.test(str(body,L"model")==L"plamo-3-translate" && str(langs,L"source_lang")==L"ja" &&
        str(langs,L"target_lang")==L"ko" && langs.GetNamedArray(L"glossary").Size()==2,L"Remote PLaMo template and glossary");
    Mock plain({ok,{200,R"({"status":"ok"})",{}}});
    next.externalEndpoint=plain.url;next.apiKeyOrigin.clear();next.apiKeyDpapi.clear();next.externalModel=L"remote-model";
    server.configure(next);
    suite.test(server.translate(source,h,running)==translated && plain.count.load()==1 &&
        !plain.requests[0].contains("Authorization:") &&
        str(plain.body(),L"model")==L"remote-model" && server.testConnection()==L"연결 성공" &&
        plain.count.load()==2 && plain.requests[1].starts_with("GET /health "),L"Keyless remote and model override");
    Mock strict({{200,R"({"choices":[{"message":{"content":"잘린"},"finish_reason":"length"}]})",{}}});
    next.externalEndpoint=strict.url;
    server.configure(next);
    suite.test(!attempt([&]{return server.translate(source,h,running);}),L"Remote PLaMo rejects truncated completions");
    Mock target({models});
    Mock bad({{302,"","Location: "+utf(target.url)+"/evil\r\n"},
              {200,std::string(512*1024+1,'x'),{}},{401,utf(secret),{}},{403,utf(source),{}},
              {404,utf(secret),{}},{429,utf(secret),{}},{456,utf(translated),{}},{503,utf(secret),{}}});
    auto unsafe=bad.config(OpenAiCompat);
    for(auto expected:{L"서버 요청 실패",L"서버 응답 크기 제한 초과",L"인증 실패: API 키를 확인하세요",
                       L"인증 실패: API 키를 확인하세요",L"엔드포인트 또는 모델 경로를 확인하세요",
                       L"요청 한도 초과",L"DeepL 번역 한도 초과",L"외부 서버 오류"}){
        server.configure(unsafe);
        auto answer=attempt([&]{return server.translate(source,h,running);});
        suite.test(!answer && answer.error().message==expected,Str(L"Safe failure / ")+expected);
        if(std::wstring_view(expected)==L"서버 응답 크기 제한 초과")
            suite.test(server.failure().kind==FailureKind::Protocol,L"Oversized HTTP 200 also triggers protocol backoff");
    }
    unsafe.externalEndpoint=target.url;
    unsafe.apiKeyOrigin=translationEndpoint(unsafe).origin;
    server.configure(unsafe);
    suite.test(!attempt([&]{server.testConnection();}) && target.count==0,L"Redirect and key replay target gets zero requests");
    diag::stop();
    auto log=readFile(suite.scratch/L"logs/overlay.log");
    suite.test(log.contains(L"[http]") && !log.contains(secret) && !log.contains(source) && !log.contains(translated) &&
        !log.contains(L"Authorization") && !log.contains(c.apiKeyDpapi),L"No secrets, headers, source or reply in log");
}
LRESULT CALLBACK observeClear(HWND child,UINT message,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
    if(message==WM_NCDESTROY)RemoveWindowSubclass(child,observeClear,id);
    auto result=DefSubclassProc(child,message,wp,lp);
    if(message==EM_EMPTYUNDOBUFFER)
        *reinterpret_cast<bool*>(data)=!GetWindowTextLengthW(child) && !SendMessageW(child,EM_CANUNDO,0,0);
    return result;
}
void providerFields(TestSuite& suite){
    ExternalWindow dialog;
    Config saved;
    dialog.createHidden(GetModuleHandleW(nullptr),nullptr,Config{},[&](const Config& cfg){saved=cfg;});
    auto h=dialog.handle();
    auto url=FindWindowExW(h,nullptr,L"EDIT",nullptr);
    auto model=FindWindowExW(h,url,L"EDIT",nullptr);
    auto key=FindWindowExW(h,model,L"EDIT",nullptr);
    auto button=[&](const wchar_t* title){return FindWindowExW(h,nullptr,L"BUTTON",title);};
    auto click=[&](const wchar_t* title){SendMessageW(winrt::check_pointer(button(title)),BM_CLICK,0,0);};
    auto visible=[&](const wchar_t* title){return (GetWindowLongW(button(title),GWL_STYLE)&WS_VISIBLE)!=0;};
    auto shown=[](HWND child){return (GetWindowLongW(child,GWL_STYLE)&WS_VISIBLE)!=0;};
    suite.test(url && model && key && !IsWindowEnabled(url) && !IsWindowEnabled(model) &&
        !IsWindowEnabled(key) && (GetWindowLongW(key,GWL_STYLE)&ES_PASSWORD),L"Local fields disabled");
    click(L"OpenAI 호환");
    suite.test(IsWindowEnabled(url) && IsWindowEnabled(model) && IsWindowEnabled(key) &&
        fieldText(url)==L"https://openrouter.ai/api/v1" && fieldText(model)==L"qwen/qwen3-30b-a3b-instruct-2507" &&
        !GetWindowTextLengthW(key) && !IsWindowEnabled(button(L"키 삭제")),L"New OpenAI-compatible preset");
    click(L"원격 PLaMo-3");
    suite.test(IsWindowEnabled(url) && IsWindowEnabled(model) && !GetWindowTextLengthW(model) &&
        IsWindowEnabled(key),L"Remote URL, optional model and key");
    click(L"DeepL API");
    suite.test(visible(L"Developer / Free") && visible(L"Growth / Pro") && fieldText(url)==deepLUrl(false) &&
        !IsWindowEnabled(url) && !IsWindowEnabled(model) && IsWindowEnabled(key),L"DeepL plans and pinned Free host");
    click(L"Growth / Pro");suite.test(fieldText(url)==deepLUrl(true),L"DeepL Growth host");
    click(L"Developer / Free");suite.test(fieldText(url)==deepLUrl(false),L"DeepL Developer host");
    click(L"Google 번역");
    suite.test(!visible(L"Developer / Free") && !visible(L"Growth / Pro") && fieldText(url)==googleUrl &&
        !shown(url) && !shown(model) && shown(key) && !IsWindowEnabled(url) && !IsWindowEnabled(model) &&
        IsWindowEnabled(key) && !IsWindowEnabled(button(L"키 삭제")),L"Google key only");
    SetWindowTextW(key,secret);
    click(L"Azure 번역");
    suite.test(!shown(url) && shown(model) && shown(key) && !IsWindowEnabled(url) && IsWindowEnabled(model) &&
        SendMessageW(model,EM_GETLIMITTEXT,0,0)==32 && IsWindowEnabled(key) && !GetWindowTextLengthW(key),
        L"Azure region field and cleared password");
    SetWindowTextW(key,secret);SetWindowTextW(model,L"bad region");
    SendDlgItemMessageW(h,IDOK,BM_CLICK,0,0);
    suite.test(dialog.handle()==h && saved.provider==Local,L"Region whitespace blocks save");
    SetWindowTextW(model,L"KoreaCentral");SendDlgItemMessageW(h,IDOK,BM_CLICK,0,0);
    Status info;
    suite.test(!dialog.handle() && saved.provider==AzureTranslator && saved.azureRegion==L"koreacentral" &&
        saved.externalModel.empty() && Server(saved).isConfiguredReady() && info.serverName(saved)==L"Azure 번역" &&
        info.serverName(cloudConfig(GoogleTranslate))==L"Google 번역",L"Normalize typed region and show cloud status");
    dialog.createHidden(GetModuleHandleW(nullptr),nullptr,saved);
    h=dialog.handle();
    url=FindWindowExW(h,nullptr,L"EDIT",nullptr);
    model=FindWindowExW(h,url,L"EDIT",nullptr);
    key=FindWindowExW(h,model,L"EDIT",nullptr);
    suite.test(fieldText(model)==L"koreacentral" && !GetWindowTextLengthW(key) &&
        IsWindowEnabled(button(L"키 삭제")),L"Restore region without populating password");
    click(L"Google 번역");
    auto remove=button(L"키 삭제");
    SendMessageW(h,WM_COMMAND,GetDlgCtrlID(remove),0);
    SendDlgItemMessageW(h,IDOK,BM_CLICK,0,0);
    suite.test(dialog.handle()==h && !IsWindowEnabled(remove) && saved.provider==AzureTranslator &&
        !saved.apiKeyDpapi.empty(),L"Cannot delete a different provider key or bypass required key");
    click(L"Azure 번역");click(L"키 삭제");
    suite.test(!IsWindowEnabled(remove),L"Disable delete after clearing stored key");
    click(L"OpenAI 호환");
    suite.test(SendMessageW(model,EM_GETLIMITTEXT,0,0)==256 && fieldText(model)==defaultChatModel,
               L"Restore model limit after Azure");
    SendDlgItemMessageW(h,IDOK,BM_CLICK,0,0);
    suite.test(dialog.handle()==h && !IsWindowEnabled(remove),L"Deletion permission cannot cross providers");
    dialog.createHidden(GetModuleHandleW(nullptr),nullptr,cloudConfig(DeepL));
    h=dialog.handle();remove=button(L"키 삭제");
    click(L"Growth / Pro");
    suite.test(!IsWindowEnabled(remove),L"Deletion blocked after tier origin change");
    click(L"Developer / Free");
    suite.test(IsWindowEnabled(remove),L"Deletion enabled on original DeepL host");
    Config chat;chat.provider=OpenAiCompat;chat.externalEndpoint=defaultChatUrl;chat.externalModel=defaultChatModel;
    chat.apiKeyOrigin=translationEndpoint(chat).origin;chat.apiKeyDpapi=protectApiKey(secret,OpenAiCompat,chat.apiKeyOrigin);
    dialog.createHidden(GetModuleHandleW(nullptr),nullptr,chat,[&](const Config& update){saved=update;});
    h=dialog.handle();url=FindWindowExW(h,nullptr,L"EDIT",nullptr);remove=button(L"키 삭제");
    SetWindowTextW(url,L"https://example.com");
    suite.test(!IsWindowEnabled(remove),L"Deletion disabled on changed editable host");
    SetWindowTextW(url,defaultChatUrl);click(L"키 삭제");
    SetWindowTextW(url,L"https://example.com");SendDlgItemMessageW(h,IDOK,BM_CLICK,0,0);
    suite.test(dialog.handle()==h,L"Cannot save required-key service at another origin after delete");
    SetWindowTextW(url,defaultChatUrl);SendDlgItemMessageW(h,IDOK,BM_CLICK,0,0);
    suite.test(!dialog.handle() && saved.provider==OpenAiCompat && saved.apiKeyDpapi.empty() &&
        saved.apiKeyOrigin.empty() && !Server(saved).isConfiguredReady(),L"Delete only original stored credential");
    chat.apiKeyDpapi=protectApiKey(secret,GoogleTranslate,chat.apiKeyOrigin);
    dialog.createHidden(GetModuleHandleW(nullptr),nullptr,chat);h=dialog.handle();
    suite.test(!IsWindowEnabled(button(L"키 삭제")),L"Provider-mismatched DPAPI key is not deletable");
    dialog.createHidden(GetModuleHandleW(nullptr),nullptr,Config{},[&](const Config& update){saved=update;});
    h=dialog.handle();click(L"PFN PLaMo API");
    url=FindWindowExW(h,nullptr,L"EDIT",nullptr);
    model=FindWindowExW(h,url,L"EDIT",nullptr);
    key=FindWindowExW(h,model,L"EDIT",nullptr);
    SendDlgItemMessageW(h,IDOK,BM_CLICK,0,0);
    suite.test(dialog.handle()==h && fieldText(url)==pfnPlamoUrl && fieldText(model)==pfnPlamoModel &&
        IsWindowEnabled(url) && IsWindowEnabled(model) && IsWindowEnabled(key),L"PFN editable preset blocks keyless save");
    SetWindowTextW(model,L"plamo-3.0-translate");SetWindowTextW(key,secret);
    SendDlgItemMessageW(h,IDOK,BM_CLICK,0,0);
    suite.test(!dialog.handle() && saved.provider==PfnPlamo && saved.externalModel==L"plamo-3.0-translate" &&
        saved.apiKeyOrigin==translationEndpoint(saved).origin && Server(saved).isConfiguredReady() &&
        info.serverName(saved).starts_with(L"PFN PLaMo API"),L"PFN editor applies model and protected key");
}
void anonymousSwitch(TestSuite& suite){
    Config account;account.provider=OpenAiCompat;account.externalEndpoint=defaultChatUrl;account.externalModel=defaultChatModel;
    account.apiKeyOrigin=translationEndpoint(account).origin;
    account.apiKeyDpapi=protectApiKey(secret,account.provider,account.apiKeyOrigin);
    for(auto provider:{OpenAiCompat,RemotePlamo}){
        Mock target({{200,provider==OpenAiCompat?R"({"data":[{"id":"qwen/qwen3-30b-a3b-instruct-2507"}]})":
                                               R"({"status":"ok"})",{}}});
        Config applied;
        ExternalWindow dialog;
        dialog.createHidden(GetModuleHandleW(nullptr),nullptr,account,[&](const Config& next){applied=next;});
        auto h=dialog.handle();
        auto button=[&](const wchar_t* title){return winrt::check_pointer(FindWindowExW(h,nullptr,L"BUTTON",title));};
        if(provider==RemotePlamo)SendMessageW(button(L"원격 PLaMo-3"),BM_CLICK,0,0);
        auto url=FindWindowExW(h,nullptr,L"EDIT",nullptr);
        SetWindowTextW(url,target.url.c_str());
        auto connect=button(L"연결 테스트");
        SendMessageW(connect,BM_CLICK,0,0);
        auto deadline=Clock::now()+3s;
        while(!IsWindowEnabled(connect) && Clock::now()<deadline){Sleep(10);SendMessageW(h,WM_TIMER,1,0);}
        suite.test(IsWindowEnabled(connect) && !IsWindowEnabled(button(L"키 삭제")) && target.count==1 &&
            target.requests.front().starts_with(provider==OpenAiCompat?"GET /v1/models ":"GET /health ") &&
            !target.requests.front().contains("Authorization:") && !target.requests.front().contains(utf(secret)),
            L"Anonymous private connection test excludes previous key / "+Str(providerKey(provider)));
        if(provider==OpenAiCompat){
            SetWindowTextW(url,defaultChatUrl);
            suite.test(IsWindowEnabled(button(L"키 삭제")),L"Testing another origin leaves original stored key intact");
            SetWindowTextW(url,L"https://another.example");
            SendDlgItemMessageW(h,IDOK,BM_CLICK,0,0);
            suite.test(dialog.handle()==h && applied.provider==Local,L"New public origin still requires a key");
        }
        constexpr auto lan=L"http://192.168.1.50:18082";
        SetWindowTextW(url,lan);
        SendDlgItemMessageW(h,IDOK,BM_CLICK,0,0);
        suite.test(!dialog.handle() && applied.provider==provider && applied.externalEndpoint==lan &&
            applied.apiKeyOrigin.empty() && applied.apiKeyDpapi.empty() && Server(applied).isConfiguredReady(),
            L"Anonymous LAN save excludes previous key / "+Str(providerKey(provider)));
    }
}
void windows(TestSuite& suite){
    anonymousSwitch(suite);
    providerFields(suite);
    bool wiped=false;
    Config c;c.provider=RemotePlamo;c.host=L"no-port";c.externalEndpoint=L"http://192.168.1.50:1234/private";
    c.apiKeyOrigin=translationEndpoint(c).origin;
    c.apiKeyDpapi=protectApiKey(secret,c.provider,c.apiKeyOrigin);
    Status info;info.online=true;
    SettingsWindow settings(c,info);
    suite.test(info.serverName(c)==L"원격 PLaMo · 192.168.1.50:1234",L"Status excludes path");
    ExternalWindow dialog;
    dialog.createHidden(GetModuleHandleW(nullptr),nullptr,c);
    HWND hwnd=dialog.handle();
    DWORD affinity{};
    suite.test(GetWindowDisplayAffinity(hwnd,&affinity) && affinity==WDA_EXCLUDEFROMCAPTURE,L"External window WDA 0x11");
    auto width=[&]{RECT r{};GetClientRect(hwnd,&r);return r.right;};
    for(auto event:{WM_DISPLAYCHANGE,WM_SETTINGCHANGE}){
        dialog.layout(96);
        const auto normal=width();
        dialog.displayEvent(event,event==WM_SETTINGCHANGE?SPI_SETWORKAREA:0,true,60);
        dialog.displayEvent(WM_SIZE,SIZE_MINIMIZED,true,60);
        bool deferred=width()==normal;
        dialog.displayEvent(WM_SIZE,event==WM_DISPLAYCHANGE?SIZE_RESTORED:SIZE_MAXIMIZED,false,60);
        const auto compact=width();
        dialog.displayEvent(WM_SIZE,SIZE_RESTORED,false,96);
        dialog.displayEvent(WM_SETTINGCHANGE,SPI_SETBEEP,false,96);
        suite.test(deferred && compact<normal && width()==compact,L"External relayout deferred and consumed once");
        SendMessageW(hwnd,event,event==WM_SETTINGCHANGE?SPI_SETWORKAREA:0,0);
        suite.test(width()>compact,L"External window handles display and work area changes");
    }
    for(unsigned dpi:{96u,120u,144u,168u,192u})
        settings.preview(suite.scratch/(L"external-"+std::to_wstring(dpi)+L".png"),dpi);
    Config pfn;pfn.provider=PfnPlamo;
    auto badge=info.serverName(pfn);
    pfn.externalEndpoint=L"https://proxy.example/v1";
    suite.test(badge==L"PFN PLaMo API" && info.serverName(pfn)==badge+L" · proxy.example",
               L"Only the official PFN origin uses the short label");
    for(unsigned dpi:{96u,120u,144u}){
        auto dc=CreateCompatibleDC(nullptr);
        auto font=CreateFontW(-MulDiv(12,dpi,96),0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,
                              0,0,CLEARTYPE_QUALITY,0,L"Malgun Gothic");
        auto old=SelectObject(dc,font);
        SIZE extent{};
        auto available=MulDiv(578+221-4,dpi,96)-MulDiv(578+26,dpi,96);
        bool fits=old && GetTextExtentPoint32W(dc,badge.c_str(),int(badge.size()),&extent) &&
                  extent.cx>0 && extent.cx<available;
        SelectObject(dc,old);DeleteObject(font);DeleteDC(dc);
        suite.test(fits,std::format(L"PFN status badge at {} DPI fits without ellipsis, {} of {} px",dpi,extent.cx,available));
    }
    constexpr auto grid=std::array{L"로컬 서버",L"원격 PLaMo-3",L"PFN PLaMo API",L"OpenAI 호환",L"Azure 번역",L"Google 번역",L"DeepL API"};
    for(auto choice:grid)
    for(unsigned dpi:{96u,120u,144u,168u,192u})for(RECT work:{RECT{0,0,1920,1080},RECT{0,0,1366,728},RECT{0,0,1366,672}}){
        SendMessageW(FindWindowExW(hwnd,nullptr,L"BUTTON",choice),BM_CLICK,0,0);
        dialog.layout(dpi,nullptr,&work);
        RECT bounds{},outer{};GetClientRect(hwnd,&bounds);GetWindowRect(hwnd,&outer);
        std::vector<RECT> rects;
        bool fits=outer.left>=0 && outer.top>=0 && outer.right<=work.right && outer.bottom<=work.bottom,password=false;
        auto dc=CreateCompatibleDC(nullptr);
        auto font=CreateFontW(-MulDiv(13,bounds.right,596),0,0,0,FW_BOLD,0,0,0,DEFAULT_CHARSET,
                              0,0,CLEARTYPE_QUALITY,0,L"Malgun Gothic");
        auto priorFont=SelectObject(dc,font);
        for(auto child=GetWindow(hwnd,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)){
            if(!(GetWindowLongW(child,GWL_STYLE)&WS_VISIBLE))continue;
            RECT box{};GetWindowRect(child,&box);
            MapWindowPoints(nullptr,hwnd,reinterpret_cast<POINT*>(&box),2);
            fits&=box.left>=0 && box.top>=0 && box.right<=bounds.right && box.bottom<=bounds.bottom;
            for(auto& prior:rects){RECT overlap{};fits&=!IntersectRect(&overlap,&prior,&box);}
            rects.push_back(box);
            wchar_t type[16]{};GetClassNameW(child,type,16);
            if(!_wcsicmp(type,L"EDIT") && (GetWindowLongW(child,GWL_STYLE)&ES_PASSWORD))
                password=GetWindowTextLengthW(child)==0;
            if(!_wcsicmp(type,L"BUTTON")){
                auto title=fieldText(child);SIZE extent{};
                fits&=GetTextExtentPoint32W(dc,title.c_str(),int(title.size()),&extent) &&
                      extent.cx+4<=box.right-box.left && extent.cy<=box.bottom-box.top;
            }
        }
        SelectObject(dc,priorFont);DeleteObject(font);
        auto scale=MulDiv(96,bounds.right,596);
        for(auto [size,title]:{std::pair{13,L":fx 키(신규 Developer 총 100만 자 · 기존 Free 월 50만 자)는 Developer / Free 선택"},
                              std::pair{14,L"인증 실패 또는 API 설정 오류: API 키·Translation API 활성화를 확인하세요"},
                              std::pair{14,L"API 키 저장됨 (변경 시 새로 입력)  ·  Ocp-Apim-Subscription-Key"}}){
            auto face=CreateFontW(-MulDiv(size,scale,96),0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,
                                  0,0,CLEARTYPE_QUALITY,0,L"Malgun Gothic");
            SelectObject(dc,face);
            SIZE extent{};
            fits&=GetTextExtentPoint32W(dc,title,lstrlenW(title),&extent) && extent.cx<=MulDiv(548,scale,96);
            SelectObject(dc,priorFont);DeleteObject(face);
        }
        DeleteDC(dc);
        int i=0;
        for(auto name:grid){
            RECT box{};
            fits&=GetWindowRect(FindWindowExW(hwnd,nullptr,L"BUTTON",name),&box)!=0;
            MapWindowPoints(nullptr,hwnd,reinterpret_cast<POINT*>(&box),2);
            fits&=box.left==MulDiv(24+(i<4?139*i:186*(i-4)),scale,96) && box.top==MulDiv(i<4?54:96,scale,96);
            fits&=box.top==rects.at(i<4?0:4).top && box.left==rects.at(i).left;
            ++i;
        }
        std::wstring_view providerName=choice;
        int hidden=providerName==L"Azure 번역"?1:providerName==L"Google 번역"?2:0;
        auto expected=providerName==L"DeepL API"?16u:14u-hidden;
        fits&=bounds.bottom==MulDiv(496-64*hidden,scale,96);
        suite.test(fits && password && rects.size()==expected,
            std::format(L"External grid and text fit / {} / {} DPI / {}x{}",choice,dpi,work.right,work.bottom));
    }
    SendMessageW(hwnd,WM_CLOSE,0,0);
    suite.test(!dialog.handle() && !IsWindow(hwnd),L"External close and destroy");

    Mock delayed({{200,R"({"data":[]})",{},2000ms}});
    int saves=0;
    dialog.createHidden(GetModuleHandleW(nullptr),nullptr,delayed.config(OpenAiCompat),[&](const Config&){++saves;});
    hwnd=dialog.handle();
    auto start=FindWindowExW(hwnd,nullptr,L"BUTTON",L"연결 테스트");
    require(start!=nullptr,"Missing test action");
    EnableWindow(hwnd,FALSE);
    SendMessageW(hwnd,WM_COMMAND,IDOK,0);
    suite.test(!saves && dialog.handle()==hwnd,L"Disabled modeless window ignores apply");
    EnableWindow(hwnd,TRUE);
    SendMessageW(start,BM_CLICK,0,0);
    auto until=Clock::now()+1s;
    while(!delayed.count && Clock::now()<until)Sleep(5);
    SendMessageW(hwnd,WM_COMMAND,GetDlgCtrlID(start),0);
    SendMessageW(hwnd,WM_COMMAND,IDOK,0);
    suite.test(delayed.count==1 && !saves && !IsWindowEnabled(start) && !IsWindowEnabled(GetDlgItem(hwnd,IDOK)),
               L"Repeated test clicks ignored and Save disabled during active request");
    auto began=Clock::now();
    SendMessageW(hwnd,WM_CLOSE,0,0);
    suite.test(!dialog.handle() && !IsWindow(hwnd) && ms(began)<500,L"Close and join mid-test without waiting for delayed reply");

    Mock destroyed({{200,R"({"data":[]})",{},2000ms}});
    dialog.createHidden(GetModuleHandleW(nullptr),nullptr,destroyed.config(OpenAiCompat));
    hwnd=dialog.handle();
    auto password=FindWindowExW(hwnd,nullptr,L"EDIT",nullptr);
    while(password && !(GetWindowLongW(password,GWL_STYLE)&ES_PASSWORD))
        password=FindWindowExW(hwnd,password,L"EDIT",nullptr);
    require(password && SetWindowSubclass(password,observeClear,2,reinterpret_cast<DWORD_PTR>(&wiped)),"Password probe");
    SendMessageW(password,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(secret));
    SendMessageW(FindWindowExW(hwnd,nullptr,L"BUTTON",L"연결 테스트"),BM_CLICK,0,0);
    until=Clock::now()+1s;
    while(!destroyed.count && Clock::now()<until)Sleep(5);
    began=Clock::now();
    DestroyWindow(hwnd);
    suite.test(wiped,L"Direct destruction clears the API key field and undo history");
    suite.test(destroyed.count==1 && !dialog.handle() && ms(began)<500,L"Direct destruction cancels pending test");
    Mock mock({{200,R"({"data":[]})",{},100ms}});
    auto next=mock.config(OpenAiCompat);
    Config applied;
    dialog.createHidden(GetModuleHandleW(nullptr),nullptr,next,[&](const Config& update){applied=update;});
    hwnd=dialog.handle();
    auto connect=FindWindowExW(hwnd,nullptr,L"BUTTON",L"연결 테스트");
    auto removeKey=FindWindowExW(hwnd,nullptr,L"BUTTON",L"키 삭제");
    require(connect && removeKey,"Missing external actions");
    SendMessageW(connect,BM_CLICK,0,0);
    auto deadline=Clock::now()+3s;
    while(!IsWindowEnabled(connect) && Clock::now()<deadline){
        Sleep(10);
        SendMessageW(hwnd,WM_TIMER,1,0);
    }
    suite.test(IsWindowEnabled(connect) && mock.count==1 && mock.requests[0].starts_with("GET /v1/models ") &&
               mock.requests[0].contains("Authorization: Bearer mock-api-key-A926\r\n"),L"Hidden asynchronous test uses stored key");
    SendMessageW(removeKey,BM_CLICK,0,0);
    SendDlgItemMessageW(hwnd,IDOK,BM_CLICK,0,0);
    suite.test(!dialog.handle() && applied.provider==OpenAiCompat && applied.apiKeyOrigin.empty() &&
               applied.apiKeyDpapi.empty() && Server(applied).isConfiguredReady(),L"Delete key and apply anonymous loopback config");
}
}
void TestSuite::external(){
    Scope scope;
    auto terms=scratch/L"external-glossary.txt";
    saveFile(terms,L"まどか => 마도카\n魔法 => 마법\n昨日 => 어제\n");
    setConfiguredGlossary(terms);
    rubyGuards();
    overrides(*this);
    policy(*this);
    isolation(*this);
    failures(*this);
    healthRecovery(*this);
    connections(*this);
    checkResponses(*this);
    partialAndProtocol(*this);
    credentials(*this);
    cloudSettings(*this);
    recovery(*this);
    History h{{L"昨日",L"어제"},{L"今日",L"오늘"}};
    deepL(*this,h);
    diag::start(scratch);
    cloudTransport(*this,h);
    diag::start(scratch);
    pfnTransport(*this,h);
    diag::start(scratch);
    transport(*this,h);
    windows(*this);
}
}
