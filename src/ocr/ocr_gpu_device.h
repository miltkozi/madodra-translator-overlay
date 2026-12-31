#pragma once
#include "../ocr_gpu/madodra_ocr_gpu.h"
#include <bit>
#include <dxgi1_2.h>

namespace md {
namespace ocr_detail {
bool usableAutoGpu(const madodra_ocr_adapter_t& adapter){
    return adapter.index>=0 && adapter.vram_mib>=3072;
}
madodra_ocr_adapter_t chooseOcrAdapter(std::wstring_view backend,madodra_ocr_adapter_t selected,
                                      std::span<const madodra_ocr_adapter_t> adapters){
    // Preserve the runtime's secondary GPU preference if it meets our budget.
    // A smaller secondary must not hide an eligible primary.
    if(backend==L"auto"){
        if(usableAutoGpu(selected))return selected;
        for(const auto& adapter:adapters)if(usableAutoGpu(adapter))return adapter;
    }else if(backend!=L"cpu"){
        require(selected.index>=0,"No matching GPU");
        return selected;
    }
    madodra_ocr_adapter_t cpu{};
    cpu.index=-1;
    return cpu;
}
}
namespace {
struct Api {
    struct Library {
        HMODULE handle;
        ~Library(){if(handle)FreeLibrary(handle);}
    } library;
    template<class T>T resolve(const char* name){
        auto p=GetProcAddress(library.handle,name);
        require(p!=nullptr,"Incomplete OCR library");
        return std::bit_cast<T>(p);
    }
#define OCR_ENTRY(name) decltype(&madodra_ocr_##name) name=resolve<decltype(name)>("madodra_ocr_" #name)
    OCR_ENTRY(list_adapters);
    OCR_ENTRY(select_adapter);
    OCR_ENTRY(create);
    OCR_ENTRY(destroy);
    OCR_ENTRY(info);
    OCR_ENTRY(last_timing);
    OCR_ENTRY(detect_and_rec);
#undef OCR_ENTRY
    static HMODULE load(const Path& dir){
        const auto dll=fs::absolute(dir)/L"madodra_ocr_gpu.dll";
        auto module=LoadLibraryExW(dll.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        require(module!=nullptr,"Missing OCR runtime");
        return module;
    }
    explicit Api(const Path& dir):library{load(dir)}{}
    Api(const Api&)=delete;
    std::vector<madodra_ocr_adapter_t> adapters()const{
        int count=list_adapters(nullptr,0);
        if(count<=0)return {};
        std::vector<madodra_ocr_adapter_t> items(static_cast<size_t>(count));
        int n=list_adapters(items.data(),count);
        items.resize(size_t(std::clamp(n,0,count)));
        return items;
    }
};
madodra_ocr_adapter_t selectDevice(Api& api,const Str& backend,madodra_ocr_config_t& cfg,
                                   const std::vector<madodra_ocr_adapter_t>* catalog=nullptr){
    madodra_ocr_adapter_t selected{};
    if(api.select_adapter(&cfg,&selected)!=0)selected.index=-1;
    std::vector<madodra_ocr_adapter_t> alternatives;
    if(!catalog && backend==L"auto" && !ocr_detail::usableAutoGpu(selected))alternatives=api.adapters();
    selected=ocr_detail::chooseOcrAdapter(backend,selected,catalog?*catalog:alternatives);
    if(selected.index<0)cfg.adapter_hint="cpu";
    // Pin model retries to this device, including explicit low-VRAM GPUs.
    cfg.adapter_index=selected.index;
    return selected;
}
Str shortName(Str name){
    for(std::wstring_view prefix:{L"NVIDIA GeForce ",L"NVIDIA ",L"AMD Radeon ",L"Intel(R) "})
        if(name.starts_with(prefix))return name.substr(prefix.size());
    return name;
}
constexpr OcrModel modelChoices[]{
    {L"auto",L"자동",L"",L""},
    {L"v6m",L"v6 Medium",L"models_v6_medium",L"v6M"},
    {L"5s",L"Hybrid 5S",L"models_5s",L"5S"},
    {L"v6s",L"v6 Small",L"models_v6_small",L"v6S"},
    {L"v5",L"v5 Mobile",L"models",L"v5"}
};
Str modelTier(const Path& folder){
    auto name=folder.filename().wstring();
    for(const auto& model:modelChoices)if(model.folder==name)return Str(model.tier);
    return {};
}
const OcrChoice& cpuChoice(){
    static const OcrChoice cpu{L"cpu",L"ONNX (CPU)",-1,modelTier(ocrModels(root/L"ocr_gpu",-1,0))};
    return cpu;
}
struct Catalog {
    std::vector<OcrChoice> entries{{L"auto",L"자동 (Windows OCR)"}};
    std::map<Str,Str> aliases;
};
Catalog options(){
    Catalog catalog;
    auto& result=catalog.entries;
    (void)attempt([&]{
        Api api(root/L"ocr_gpu");
        madodra_ocr_config_t cfg=MADODRA_OCR_CONFIG_INIT;
        cfg.adapter_hint="auto";
        auto adapters=api.adapters();
        auto chosen=selectDevice(api,L"auto",cfg,&adapters);
        auto previewTier=[](const madodra_ocr_adapter_t& a){
            return modelTier(ocrModels(root/L"ocr_gpu",a.index,a.vram_mib));
        };
        result[0].label=chosen.index<0?L"자동 (ONNX CPU)":L"자동 ("+shortName(wide(chosen.name))+L")";
        result[0].index=chosen.index;
        result[0].previewTier=previewTier(chosen);
        com_ptr<IDXGIFactory1> factory;
        CreateDXGIFactory1(__uuidof(IDXGIFactory1),factory.put_void());
        std::map<uint64_t,Str> physical;
        for(const auto& a:adapters){
            Str name=wide(a.name),value=L"gpu:"+name;
            if(a.index<0 || name.empty())continue;
            Str key=L"gpu#"+std::to_wstring(a.index);
            com_ptr<IDXGIAdapter1> item;DXGI_ADAPTER_DESC1 desc{};
            uint64_t luid=0;
            if(factory && SUCCEEDED(factory->EnumAdapters1(UINT(a.index),item.put())) &&
               SUCCEEDED(item->GetDesc1(&desc)))luid=std::bit_cast<uint64_t>(desc.AdapterLuid);
            if(luid && physical.contains(luid)){catalog.aliases.emplace(key,physical.at(luid));continue;}
            bool duplicateName=std::ranges::find(result,value,&OcrChoice::value)!=result.end();
            Str label=L"GPU · "+shortName(name);
            if(duplicateName){value=key;label+=L" #"+std::to_wstring(a.index);}
            if(luid)physical.emplace(luid,value);
            catalog.aliases.emplace(key,value);
            result.push_back({value,label,a.index,previewTier(a)});
        }
        result.push_back(cpuChoice());
    });
    result.push_back({L"winrt",L"Windows OCR (CPU)"});
    return catalog;
}
const Catalog& devices(){static const auto catalog=options();return catalog;}
}
bool validBackend(const Str& b){
    return b==L"auto" || b==L"winrt" || b==L"cpu" ||
        (b.starts_with(L"gpu:") && !trim(b.substr(4)).empty()) ||
        (b.starts_with(L"gpu#") && b.size()>4 && b.size()<14 && b.find_first_not_of(L"0123456789",4)==b.npos);
}
const std::vector<OcrChoice>& ocrChoices(){
    return devices().entries;
}
const OcrChoice& ocrChoice(const Str& current,int step){
    static const OcrChoice missing{L"",L"GPU 연결 확인"};
    auto& choices=ocrChoices();
    auto& aliases=devices().aliases;
    auto& value=aliases.contains(current)?aliases.at(current):current;
    int n=int(choices.size());
    for(int i=0;i<n;++i){
        auto& c=choices[i];
        if(value==c.value)
            return choices[(i+step+n)%n];
    }
    if(step)return step>0?choices.front():choices.back();
    return current==L"cpu"?cpuChoice():missing;
}

const OcrModel& ocrModelChoice(std::wstring_view value,int step){
    constexpr int count=int(std::size(modelChoices));
    for(int i=0;i<count;++i)
        if(modelChoices[i].value==value)return modelChoices[(i+count+step%count)%count];
    return modelChoices[0];
}
Path ocrModels(const Path& directory,int adapterIndex,uint64_t vramMiB,std::wstring_view model){
    auto value=ocrModelChoice(model).value;
    if(value==L"auto")value=adapterIndex>=0 && vramMiB>=8192?L"v6m":L"5s";
    auto folder=directory/ocrModelChoice(value).folder;
    std::error_code ec;
    for(auto file:{L"det.onnx",L"rec.onnx",L"dict.txt"})
        if(!fs::is_regular_file(folder/file,ec))return directory/L"models";
    return folder;
}

Str previewOcrTier(const Config& cfg,const Path& directory){
    if(cfg.ocrBackend==L"winrt" || !fs::exists(directory/L"madodra_ocr_gpu.dll"))return {};
    const auto& device=ocrChoice(cfg.ocrBackend);
    if(device.value.empty())return {};
    auto model=cfg.ocrModel;
    if(model==L"auto" && device.value!=L"cpu"){
        for(const auto& choice:modelChoices)if(choice.tier==device.previewTier)model=choice.value;
    }
    auto folder=ocrModels(directory,device.index,0,model);
    for(auto file:{L"det.onnx",L"rec.onnx",L"dict.txt"})
        if(!fs::is_regular_file(folder/file))return {};
    return modelTier(folder);
}

}
