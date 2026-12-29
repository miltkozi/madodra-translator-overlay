#pragma once
#include "block.h"
#include "config.h"
#include "cache.h"
#include "endpoint_policy.h"
#include "secret_store.h"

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
JsonObject openAiPayload(const Str&,const History&,bool,const Str& model);
JsonObject deepLPayload(const Str&,const History&,bool);
JsonArray azurePayload(const Str&);
JsonObject googlePayload(const Str&);
Str parseAzure(const Str&);
Str parseGoogle(const JsonObject&);
void validateTranslationText(std::wstring_view);
Str parseOpenAi(const JsonObject&);
Str parseDeepL(const JsonObject&);
Str deepLUsage(const JsonObject&);
Str stripSpeaker(Str,std::wstring_view prefix,std::wstring_view body,std::wstring_view translatedName={});
enum class FailureKind { None, Auth, Quota, Endpoint, RateLimit, Transient, Protocol, Input };
struct TranslationFailure:std::runtime_error {
    FailureKind kind;
    TranslationFailure(FailureKind type,const char* text):std::runtime_error(text),kind(type){}
};
struct FailureState {
    FailureKind kind=FailureKind::None;
    Str notice;
    Clock::time_point retryAt{};
    bool suspended()const{
        return kind==FailureKind::Auth || kind==FailureKind::Quota || kind==FailureKind::Endpoint;
    }
    bool inputSpecific()const{return kind==FailureKind::Protocol || kind==FailureKind::Input;}
    bool waitingForInput()const{return inputSpecific() && retryAt==Clock::time_point::max();}
    bool blocked(Clock::time_point now)const{return suspended() || now<retryAt;}
};
// Shared by the translation slots. Concurrent errors from one batch count as
// one retry, and a late success must never undo another slot's suspension.
class TranslationGate {
public:
    using Now=std::function<Clock::time_point()>;
private:
    const Now timeSource;
    mutable std::mutex lock;
    FailureState state;
    std::chrono::seconds delay{};
    Str failedBatch,failedItem;
public:
    explicit TranslationGate(Now source=Clock::now):timeSource(std::move(source)){}
    Clock::time_point current()const{return timeSource();}
    FailureState snapshot()const{std::lock_guard guard(lock);return state;}
    void failed(const TranslationFailure& error){failed(error,current());}
    void failed(const TranslationFailure&,Clock::time_point now,
                std::wstring_view batch={},std::wstring_view item={});
    void succeeded(){succeeded(current());}
    void succeeded(Clock::time_point now,std::wstring_view item={});
    void observe(std::wstring_view batch);
    void reset();
    void check()const;
};
class Server{
    friend struct ServerTestAccess;
    HINTERNET session{},connection{};
    Endpoint endpoint;
    TranslationKeys keys;
    TranslationGate gate;
    void setSecureProtocols();
    TranslateProvider provider=TranslateProvider::Local;
    Str model,azureRegion,encryptedKey,configurationError;
    SecretString headers()const;
    void disconnect();
    winrt::handle job,launcher;
    std::optional<SetupBackend> launched;
    Path launchedGlossary;
    std::string request(const Str&,std::string_view,const Cancel&,bool* missing=nullptr,
                        Clock::time_point limit=Clock::time_point::max());
public:
    explicit Server(const Str&);
    explicit Server(const Config& cfg,TranslationGate::Now now=Clock::now):gate(std::move(now)){configure(cfg);}
    void configure(const Config&);
    bool isConfiguredReady()const{return connection!=nullptr;}
    const TranslationKeys& cacheKeys()const{return keys;}
    FailureState failure()const{return gate.snapshot();}
    void reportFailure(const TranslationFailure& error){gate.failed(error);}
    Str testConnection(Cancel stop=[]{return false;},Clock::time_point limit=Clock::time_point::max());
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
    Str beginBatch(const Blocks&);
    void acknowledge(std::wstring_view item={});
    void reportProtocolFailure(std::wstring_view batch,std::wstring_view item);
    Str translate(const Str&,const History&,Cancel,bool ui=false,std::wstring_view batch={},bool deferAck=false);
};
class RemoteProbe {
public:
    struct Outcome {
        unsigned generation{};
        bool online{};
        std::optional<TranslationFailure> failure;
    };
    void start(const Config&,unsigned generation);
    void cancel();
    bool running()const{return thread.joinable();}
    std::optional<Outcome> take(unsigned generation);
private:
    Outcome result;
    std::atomic_bool complete=false;
    std::jthread thread; // destroyed first, before result and completion flag
};
using Progress=std::function<void(const Blocks&)>;
using LabelRequest=std::function<Str(const Str&,const Cancel&)>;
using StoryRequest=std::function<Str(const Str&,const History&,const Cancel&,bool)>;
using PendingWrites=std::vector<std::pair<Str,Str>>;
using ValidationCallback=std::function<void(bool,std::wstring_view)>;
Result<void> translateUi(Blocks&,Cache&,LabelRequest,Cancel,Progress={},unsigned slots=4,bool replacing=false,
                         const TranslationKeys& keys={});
Result<void> translateStory(Blocks&,const StoryRequest&,Cache&,History&,int,Cancel,PendingWrites* staged=nullptr,
                            const TranslationKeys& keys={},const ValidationCallback& onValidated={});
Result<void> translate(Blocks&,Server&,Cache&,History&,int,Cancel,PendingWrites* staged=nullptr);
}
