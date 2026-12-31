#include "translation.h"
#include "portable/translation_protocol.h"

namespace md {
Server::Server(const Str& address){
    Config local;local.host=address;
    configure(local);
}
void Server::configure(const Config& cfg){
    shutdown();disconnect();speed=0;
    configureProvider(cfg);
}
void translation_detail::ProviderConnection::configureProvider(const Config& cfg){
    gate.reset();
    provider=cfg.provider;
    keys=provider==TranslateProvider::Local?TranslationKeys{}:TranslationKeys(L"ext|invalid|");
    encryptedKey.clear();configurationError.clear();endpoint={};
    model=trim(cfg.externalModel);
    using enum TranslateProvider;
    azureRegion=provider==AzureTranslator?cfg.azureRegion:Str{};
    if(!cfg.translationIssue.empty()){
        configurationError=cfg.translationIssue;
        gate.failed(TranslationFailure(FailureKind::Endpoint,utf(configurationError).c_str()));
        return;
    }
    try{
        endpoint=translationEndpoint(cfg);
        if(provider==OpenAiCompat)require(!model.empty(),"모델 이름을 입력하세요.");
        if(provider!=Local){
            if(provider==RemotePlamo && model.empty())model=protocol::plamoModel;
            if(provider==PfnPlamo && model.empty())model=pfnPlamoModel;
            if(!editableChat(provider))model.clear();
            Str escaped;
            for(auto ch:model){
                if(ch==L'|')escaped+=L"%7C";
                else if(ch==L'%')escaped+=L"%25";
                else escaped+=ch;
            }
            keys=TranslationKeys(L"ext|"+Str(providerKey(provider))+L"|"+endpoint.origin+endpoint.chatRoute+L"|"+
                                 (provider==AzureTranslator?azureRegion:escaped)+L"|");
            if(!cfg.apiKeyDpapi.empty()){
                require(cfg.apiKeyOrigin==endpoint.origin,"서버 주소가 변경되었습니다. API 키를 다시 입력하세요.");
                encryptedKey=cfg.apiKeyDpapi;
                (void)headers();
            }else require(!requiresKey(provider,endpoint),"API 키를 입력하세요.");
        }
    }catch(...){
        if(provider==Local)throw;
        configurationError=errorText();
        gate.failed(TranslationFailure(FailureKind::Endpoint,utf(configurationError).c_str()));
        return;
    }
    retryInitialization();
}
void translation_detail::ProviderConnection::retryInitialization(){
    if(connection || gate.snapshot().blocked(gate.current()))return;
    try{
        connect();
        configurationError.clear();
        gate.succeeded();
    }catch(...){
        disconnect();
        if(provider==TranslateProvider::Local)throw;
        configurationError=errorText();
        gate.failed(TranslationFailure(FailureKind::Transient,utf(configurationError).c_str()));
    }
}
void Server::launchAfterFailedProbe(const Config& cfg,Cancel stop){
    require(managedEndpoint(cfg) && provider==TranslateProvider::Local && isConfiguredReady(),"외부 주소는 연결만 가능합니다");
    launch(cfg,stop);
}

Str Server::beginBatch(const Blocks& blocks){
    if(provider==TranslateProvider::Local){requireLiveLaunch();return {};}
    // Give all parallel slots one identity. Ignore translations, geometry
    // and arrival order of replies when matching a later OCR pass.
    Str batch;
    for(const auto& b:blocks){
        batch+=std::to_wstring(int(b.kind))+L":"+std::to_wstring(b.ja.size())+L":"+b.ja;
    }
    gate.observe(batch);
    return batch;
}
void Server::acknowledge(std::wstring_view item){
    if(provider!=TranslateProvider::Local)gate.succeeded(gate.current(),item);
}
void Server::reportProtocolFailure(std::wstring_view batch,std::wstring_view item){
    if(provider==TranslateProvider::Local)return;
    gate.failed(TranslationFailure(FailureKind::Protocol,"번역 응답이 비어 있거나 올바르지 않습니다."),
                gate.current(),batch.empty()?item:batch,item);
}
Str Server::translate(const Str& ja,const History& h,Cancel cancel,bool ui,std::wstring_view batch,bool deferAck)try{
    using enum TranslateProvider;
    if(ui && (provider==AzureTranslator || provider==GoogleTranslate || provider==DeepL)){
        auto label=glossaryLabel(ja);
        if(!label.empty())return label;
    }
    if(provider!=TranslateProvider::Local){
        if(batch.empty())gate.observe(ja);
        gate.check();
    }
    // Use a single confirmed ownership sample to select the request terms.
    requireLiveLaunch();
    auto terms=editableChat(provider) || (provider==Local && launched==SetupBackend::LlamaCppVulkan)
        ?currentGlossary():nullptr;
    auto task=protocol::snapshot(ja,h,ui,terms.get());
    auto reply=request(protocol::translation(provider,endpoint,model,task),cancel);
    // A translation may span a child exit and a replacement on the same
    // port. Never return that response to a plan holding the managed keys.
    requireLiveLaunch();
    auto result=protocol::parse(provider,reply);
    if((provider==Local || provider==RemotePlamo) && result.speed)speed=*result.speed;
    if(provider!=Local && !deferAck)gate.succeeded(gate.current(),ja);
    return result.text;
}catch(const TranslationFailure& error){
    // The UI queue stops on provider failures. A malformed local completion
    // belongs to just this label, like other local server errors.
    if(provider==TranslateProvider::Local && error.kind==FailureKind::Protocol)
        throw std::runtime_error(error.what());
    if(provider!=TranslateProvider::Local)gate.failed(error,gate.current(),batch.empty()?std::wstring_view(ja):batch,ja);
    throw;
}
}
