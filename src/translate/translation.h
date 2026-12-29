#pragma once
#include "block.h"
#include "config.h"
#include "cache.h"

namespace md {
using History=std::deque<std::pair<Str,Str>>;
class GlossaryMatcher;
JsonObject payload(const Str&,const History&,bool ui=false,const GlossaryMatcher* terms=nullptr);
bool managedEndpoint(const Config&);
Path glossaryPath(const Path& base,const Path& launcher,SetupBackend backend);
Path configuredGlossaryPath(const Path& base,const Config&);
Str serverArguments(const Config&);
struct FastLaunch {
    Path terms;
    Str commandLine;
};
FastLaunch fastLaunchCommand(const Path& base,const Config&,const Path& legacy=runtime);
Str parseResponse(const JsonObject&);
Str stripSpeaker(Str,std::wstring_view prefix,std::wstring_view body,std::wstring_view translatedName={});
class Server{
    HINTERNET session{},connection{};
    Str host;
    winrt::handle job,launcher;
    std::optional<SetupBackend> launched;
    Path launchedGlossary;
    std::string request(const wchar_t*,std::string_view,Cancel);
public:
    explicit Server(const Str&);
    Server(const Server&)=delete;
    ~Server();
    std::atomic<double> speed=0;
    bool healthy(Cancel stop=[]{return false;});
    void launch(const Config&,Cancel);
    void reportExit();
    void shutdown();
    bool ownsJob()const;
    std::optional<SetupBackend> activeBackend()const{return ownsJob()?launched:std::nullopt;}
    const Path& activeGlossary()const{return launchedGlossary;}
    Str translate(const Str&,const History&,Cancel,bool ui=false);
};
using Progress=std::function<void(const Blocks&)>;
using LabelRequest=std::function<Str(const Str&,const Cancel&)>;
using StoryRequest=std::function<Str(const Str&,const History&,const Cancel&,bool)>;
using PendingWrites=std::vector<std::pair<Str,Str>>;
Result<void> translateUi(Blocks&,Cache&,LabelRequest,Cancel,Progress={},unsigned slots=4,bool replacing=false);
Result<void> translateStory(Blocks&,const StoryRequest&,Cache&,History&,int,Cancel,PendingWrites* staged=nullptr);
Result<void> translate(Blocks&,Server&,Cache&,History&,int,Cancel,PendingWrites* staged=nullptr);
}
