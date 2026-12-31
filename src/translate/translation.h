#pragma once
#include "block.h"
#include "config.h"
#include "translation_plan.h"
#include "translation_executor.h"
#include "endpoint_policy.h"
#include "secret_store.h"

namespace md {
struct HealthModel {Str model,draft;bool missingFastModel=false;};
class GlossaryMatcher;
namespace setup {class RuntimeLease;}
namespace protocol {struct Request;}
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
std::optional<int> providerSpeed(double) noexcept;
std::optional<int> providerSpeed(const JsonObject&) noexcept;
JsonObject openAiPayload(const Str&,const History&,bool,const Str& model);
JsonObject deepLPayload(const Str&,const History&,bool);
JsonArray azurePayload(const Str&);
JsonObject googlePayload(const Str&);
Str parseAzure(const Str&);
Str parseGoogle(const JsonObject&);
Str parseOpenAi(const JsonObject&);
Str parseDeepL(const JsonObject&);
Str deepLUsage(const JsonObject&);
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
    std::unordered_map<Str,FailureState> labelFailures;
public:
    explicit TranslationGate(Now source=Clock::now):timeSource(std::move(source)){}
    Clock::time_point current()const{return timeSource();}
    FailureState snapshot()const{std::lock_guard guard(lock);return state;}
    void failed(const TranslationFailure& error){failed(error,current());}
    void failed(const TranslationFailure&,Clock::time_point now,
                std::wstring_view batch={},std::wstring_view item={});
    void succeeded(){succeeded(current());}
    void succeeded(Clock::time_point now,std::wstring_view item={});
    void observe(std::wstring_view batch,const Blocks* visible=nullptr);
    void checkLabel(const Str&)const;
    void labelFailed(const Str&,const TranslationFailure&);
    void labelSucceeded(const Str&);
    Clock::time_point labelRetry()const;
    void reset();
    void check()const;
};
namespace translation_detail {
// Private bases keep the existing test seams for substituting a loopback
// connection and sampling child liveness. Neither owner can escape Server.
class HttpTransport {
protected:
    HttpTransport()=default;
    HttpTransport(const HttpTransport&)=delete;
    ~HttpTransport(){disconnect();}
    HINTERNET session{},connection{};
    Endpoint endpoint;
    TranslateProvider provider=TranslateProvider::Local;
    Str azureRegion,encryptedKey,configurationError;
    SecretString headers()const;
    void disconnect();
    void connect();
    std::string send(const TranslationGate&,const protocol::Request&,const Cancel&,bool*,Clock::time_point,bool managedFast=false);
};

class ProviderConnection : protected HttpTransport {
protected:
    TranslationKeys keys;
    TranslationGate gate;
    Str model;
    explicit ProviderConnection(TranslationGate::Now now=Clock::now):gate(std::move(now)){}
    void configureProvider(const Config&);
    void retryInitialization();
    bool isConfiguredReady()const{return connection!=nullptr;}
    std::string request(const protocol::Request& spec,const Cancel& stop,bool* missing=nullptr,
                        Clock::time_point limit=Clock::time_point::max()){
        return send(gate,spec,stop,missing,limit);
    }
    Str testConnection(Cancel,Clock::time_point limit=Clock::time_point::max());
    bool healthy(Cancel);
};

enum class JobState { stopped, running, unknown };
class ManagedServerProcess {
protected:
    ManagedServerProcess()=default;
    ManagedServerProcess(const ManagedServerProcess&)=delete;
    ~ManagedServerProcess()noexcept;
    std::shared_ptr<setup::RuntimeLease> runtimeLease;
    static JobState queryJob(HANDLE group,HANDLE child)noexcept;
    bool leaseRequired()const noexcept{return job && queryJob(job.get(),launcher.get())!=JobState::stopped;}
    void stopManaged(std::chrono::milliseconds timeout);
    winrt::handle job,launcher;
    std::optional<SetupBackend> launched;
    std::optional<TranslationKeys> launchedKeys;
    std::optional<InstalledServer> launchedModel;
    mutable std::atomic_bool modelConfirmed=false;
    bool acceptHealth(const HealthModel&);
    std::function<JobState()> childState;
    std::function<bool()> matchesListener;
    static bool ownsListener(HANDLE,unsigned);
    bool serviceOwned()const{return !matchesListener || matchesListener();}
    void recordLaunch(const Config&,std::function<JobState()>);
    Path launchedGlossary;
    void launch(const Config&,const Cancel&);
    std::optional<SetupBackend> refreshManagedChild();
    void shutdown();
    bool confirmedAlive()const{return childState && childState()==JobState::running;}
    void requireLiveLaunch()const{
        if(!launched)return;
        if(!confirmedAlive() || !serviceOwned())modelConfirmed=false;
        require(modelConfirmed.load(),"관리 서버와 모델을 확인할 수 없어 번역을 취소했습니다.");
    }
};
}

class Server : private translation_detail::ProviderConnection, private translation_detail::ManagedServerProcess {
    friend struct ServerTestAccess;
    friend struct WorkerTestAccess;
public:
    explicit Server(const Str&);
    explicit Server(const Config& cfg,TranslationGate::Now now=Clock::now):ProviderConnection(std::move(now)){configure(cfg);}
    void configure(const Config&);
    void retryInitialization(){ProviderConnection::retryInitialization();}
    bool isConfiguredReady()const{return ProviderConnection::isConfiguredReady();}
    const TranslationKeys& cacheKeys()const{
        // Only refreshManagedChild/shutdown may retire a managed namespace.
        // A failed query between serviceServer and planning must reject the
        // batch, never switch it to the independent server's keys.
        requireLiveLaunch();
        return launchedKeys?*launchedKeys:keys;
    }
    FailureState failure()const{return gate.snapshot();}
    void reportFailure(const TranslationFailure& error){gate.failed(error);}
    Str testConnection(Cancel stop=[]{return false;},Clock::time_point limit=Clock::time_point::max()){return ProviderConnection::testConnection(std::move(stop),limit);}
    Server(const Server&)=delete;
    ~Server()=default;
    std::atomic_int speed=0;
    bool healthy(Cancel stop=[]{return false;}){return ProviderConnection::healthy(std::move(stop));}
    void launchAfterFailedProbe(const Config&,Cancel);
    std::optional<SetupBackend> refreshManagedChild(){return ManagedServerProcess::refreshManagedChild();}
    void shutdown(){ManagedServerProcess::shutdown();}
    HealthModel probeModel(SetupBackend,Cancel,Clock::time_point);
    const std::optional<InstalledServer>& managedModel()const{return launchedModel;}
    bool modelReady()const{return modelConfirmed.load();}
    void invalidateModel(){modelConfirmed=false;}
    bool confirmModel(const HealthModel& identity){return acceptHealth(identity);}
    bool matchesManagedService()const{return launched && serviceOwned();}
    bool ownsJob()const{return confirmedAlive();}
    bool managedLaunchRecorded()const{return launched.has_value();}
    std::optional<SetupBackend> activeBackend()const{return ownsJob()?launched:std::nullopt;}
    const Path& activeGlossary()const{return launchedGlossary;}
    Str beginBatch(const Blocks&,bool coupled=false);
    Clock::time_point labelRetry()const{return gate.labelRetry();}
    void acknowledge(std::wstring_view item={});
    void reportProtocolFailure(std::wstring_view batch,std::wstring_view item);
    Str translate(const Str&,const History&,Cancel,bool ui=false,std::wstring_view batch={},bool deferAck=false);
};
class ConnectionProbe {
public:
    struct Outcome {
        unsigned generation{},launch{};
        bool online{};
        std::optional<TranslationFailure> failure;
        HealthModel identity;
    };
    void start(const Config&,unsigned generation,unsigned launch=0,std::function<void()> wake={},
               Clock::time_point limit=Clock::time_point::max());
    void cancel();
    bool running()const{return thread.joinable();}
    bool ready()const{return complete.load();}
    std::optional<Outcome> take(unsigned generation,unsigned launch=0);
private:
    friend struct WorkerTestAccess;
    using Check=std::function<void(Cancel,Clock::time_point)>;
    static HealthModel testServer(const Config&,Cancel,Clock::time_point);
    std::function<HealthModel(const Config&,Cancel,Clock::time_point)> connect=testServer;
    void dispatch(TranslateProvider,unsigned,unsigned,std::function<void()>,Clock::time_point,Check);
    Outcome result;
    std::atomic_bool complete=false;
    std::jthread thread; // destroyed first, before result and completion flag
};
using Progress=std::function<void(const Blocks&)>;
using LabelRequest=std::function<Str(const Str&,const Cancel&)>;
using StoryRequest=std::function<Str(const Str&,const History&,const Cancel&,bool)>;
Result<void> translateUi(Blocks&,Cache&,LabelRequest,Cancel,Progress={},unsigned slots=4,bool replacing=false,
                         const TranslationKeys& keys={},TranslationCoordinator coordinator={},PendingWrites* staged=nullptr);
Result<void> translateStory(Blocks&,const StoryRequest&,Cache&,History&,int,Cancel,PendingWrites* staged=nullptr,
                            const TranslationKeys& keys={},const ValidationCallback& onValidated={},
                            TranslationCoordinator coordinator={},unsigned slots=4);
Result<void> translate(Blocks&,Server&,Cache&,History&,int,Cancel,PendingWrites* staged=nullptr,
                       TranslationCoordinator coordinator={},unsigned slots=4,bool* translated=nullptr);
}
