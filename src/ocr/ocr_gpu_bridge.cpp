#include "frame_observations.h"
#include "config.h"
#include "core/log.h"
#include "scene_router.h"
#include "ui_text_detail.h"
#include "../ocr_gpu/madodra_ocr_gpu.h"
#include <bit>
#include <dxgi1_2.h>

namespace md {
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
};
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
struct Catalog {
    std::vector<OcrChoice> entries{{L"auto",L"GPU 자동"}};
    std::map<Str,Str> aliases;
};
Catalog options(){
    Catalog catalog;
    auto& result=catalog.entries;
    (void)attempt([&]{
        Api api(root/L"ocr_gpu");
        madodra_ocr_config_t cfg=MADODRA_OCR_CONFIG_INIT;
        cfg.adapter_hint="auto";
        madodra_ocr_adapter_t chosen{};
        auto previewTier=[](const madodra_ocr_adapter_t& a){
            return modelTier(ocrModels(root/L"ocr_gpu",a.index,a.vram_mib));
        };
        if(api.select_adapter(&cfg,&chosen)==0 && chosen.index>=0){
            result[0].label+=L" ("+shortName(wide(chosen.name))+L")";
            result[0].previewTier=previewTier(chosen);
        }
        int count=api.list_adapters(nullptr,0);
        if(count<=0)return;
        std::vector<madodra_ocr_adapter_t> adapters(static_cast<size_t>(count));
        int n=api.list_adapters(adapters.data(),count);
        com_ptr<IDXGIFactory1> factory;
        CreateDXGIFactory1(__uuidof(IDXGIFactory1),factory.put_void());
        std::map<uint64_t,Str> physical;
        for(int i=0;i<std::min(n,count);++i){
            auto& a=adapters[i];Str name=wide(a.name),value=L"gpu:"+name;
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
    static const OcrChoice cpu{L"cpu",L"ONNX (CPU)",-1,L"v5"},missing{L"",L"GPU 연결 확인"};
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
    return current==L"cpu"?cpu:missing;
}

const OcrModel& ocrModelChoice(std::wstring_view value,int step){
    constexpr int count=int(std::size(modelChoices));
    for(int i=0;i<count;++i)
        if(modelChoices[i].value==value)return modelChoices[(i+count+step%count)%count];
    return modelChoices[0];
}
Path ocrModels(const Path& directory,int adapterIndex,uint64_t vramMiB,std::wstring_view model){
    auto value=ocrModelChoice(model).value;
    if(value==L"auto")value=adapterIndex<0?L"v5":vramMiB>=8192?L"v6m":L"5s";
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
    if(model==L"auto"){
        for(const auto& choice:modelChoices)if(choice.tier==device.previewTier)model=choice.value;
    }
    auto folder=ocrModels(directory,device.index,0,model);
    for(auto file:{L"det.onnx",L"rec.onnx",L"dict.txt"})
        if(!fs::is_regular_file(folder/file))return {};
    return modelTier(folder);
}

class OcrGpu {
    Api api;
    madodra_ocr_t* context{};
    std::vector<madodra_ocr_box_t> boxes;
    std::vector<char> text;
public:
    explicit OcrGpu(const Path& directory):api(directory),boxes(256),text(65536){}
    ~OcrGpu(){if(context)api.destroy(context);}
    Str start(const Str& backend,const Path& directory,const Str& model,Str& tier,const Cancel& cancelled){
        auto hint=utf(backend.starts_with(L"gpu:")?backend.substr(4):backend);
        madodra_ocr_config_t cfg=MADODRA_OCR_CONFIG_INIT;
        cfg.adapter_hint=hint.c_str();cfg.reuse_batches=1;
        if(backend.starts_with(L"gpu#"))cfg.adapter_index=std::stoi(backend.substr(4));
        madodra_ocr_adapter_t selected{};
        require(api.select_adapter(&cfg,&selected)==0 && (backend==L"cpu" || selected.index>=0),"No matching GPU");
        // Keep retries on the adapter selected above. Never switch GPUs on failure.
        cfg.adapter_index=selected.index;
        auto base=fs::absolute(directory);
        auto models=ocrModels(base,selected.index,selected.vram_mib,model);
        auto open=[&](const Path& folder){
            require(!cancelled(),"OCR initialization cancelled");
            auto path=utf(folder.wstring());
            auto config=cfg;config.model_dir=path.c_str();
            char error[1024]{},name[256]{};int isGpu=0;
            std::unique_ptr<madodra_ocr_t,decltype(api.destroy)> session(
                api.create(&config,error,sizeof(error)),api.destroy);
            require(bool(session),error);
            require(!cancelled(),"OCR initialization cancelled");
            require(api.info(session.get(),name,sizeof(name),&isGpu)==0 && (backend==L"cpu" || isGpu),"GPU session unavailable");
            Str device=isGpu?wide(name):L"ONNX (CPU)";
            tier=modelTier(folder);
            context=session.release();
            return device;
        };
        if(models.filename()!=L"models"){
            auto preferred=attempt([&]{return open(models);});
            if(preferred)return std::move(*preferred);
            if(!cancelled())diag::warn(L"ocr",L"Preferred model failed, retry v5: {}",diag::detail(preferred.error().message));
        }
        return open(base/L"models");
    }
    Blocks read(const Frame& frame,Rect roi,bool full,Ocr& stats,bool ui=false,bool battle=false){
        return detect(frame,roi,stats,full,full || ui,battle);
    }
    // Request the wide recognizer without menu filtering. Short cues and
    // punctuation still go through the normal story/subtitle validation.
    Blocks wideStory(const Frame& frame,Rect roi,Ocr& stats){
        return detect(frame,roi,stats,true,false,false);
    }
private:
    Blocks detect(const Frame& frame,Rect roi,Ocr& stats,bool wideInput,bool ui,bool battle){
        if(roi.w<8 || roi.h<8)return {};
        require(roi.x>=0 && roi.y>=0 && roi.right()<=frame.w && roi.bottom()<=frame.h,"Invalid OCR bounds");
        auto pixels=reinterpret_cast<const uint8_t*>(frame.pixels().data()+size_t(roi.y)*frame.w+roi.x);
        char error[1024]{};int count;
        for(;;){
            count=api.detect_and_rec(context,pixels,roi.w,roi.h,frame.w*4,wideInput?1:0,boxes.data(),int(boxes.size()),
                text.data(),text.size(),error,sizeof(error));
            if(count!=-2 || boxes.size()>=4096)break;
            boxes.resize(boxes.size()*2);text.resize(text.size()*2);
        }
        require(count>=0 && size_t(count)<=boxes.size(),error);
        madodra_ocr_timing_t t{};
        if(api.last_timing(context,&t)==0){stats.inferenceMs+=t.total_ms;stats.reused+=t.reused_batches;}
        Blocks lines;
        for(int i=0;i<count;++i){
            auto& b=boxes[i];
            require(size_t(b.text_offset)+b.text_length<=text.size(),"Invalid OCR output");
            if(b.confidence<.52f || b.w<=0 || b.h<=0 || b.x<0 || b.y<0 || b.x>roi.w-b.w || b.y>roi.h-b.h)continue;
            auto s=trim(wide({text.data()+b.text_offset,b.text_length}));
            // The hybrid recognizer occasionally returns a huge Latin
            // background box below the skill description. It cannot be a
            // ruby base for the smaller, valid Japanese lines above it.
            if(ui && b.h>frame.h/5 && !japanese(s))continue;
            Rect r{roi.x+b.x,roi.y+b.y,b.w,b.h};
            Block line{ui?3:1,r,std::move(s),{},{r}};
            line.confidence=b.confidence;
            // Keep the complete icon cell available for pixel measurement
            // before the generic prefix cleanup estimates a glyph advance.
            if(ui)ui_detail::measurePartyPrefix(frame,line);
            if(!line.ja.empty() && (!ui || cleanUiLine(line,b.confidence,viewport(frame.w,frame.h),battle)))lines.push_back(std::move(line));
        }
        std::ranges::sort(lines,{},[](auto& b){return b.box.y*2+b.box.h;});
        removeRuby(lines);
        return lines;
    }
public:
    void recoverRubyBase(const Frame& f,Rect band,Blocks& rows,Ocr& stats){
        recoverRubyKana(f,band,rows,[&](const Frame& frame,Rect r){return wideStory(frame,r,stats);});
        // Recognition can split the base on either side of a large ruby
        // span, dropping punctuation in the gap. Retry the wider detector
        // only for split lines and require one box spanning both fragments.
        for(size_t i=1;i<rows.size();++i){
            const auto& a=rows[i-1];
            const auto& b=rows[i];
            if(a.ruby.empty() && b.ruby.empty())continue;
            if(abs(a.box.y-b.box.y)>std::max(a.box.h,b.box.h)/3)continue;
            auto line=united(a.box,b.box);
            auto wider=wideStory(f,band,stats);
            auto match=std::ranges::find_if(wider,[&](const Block& row){
                return !row.ruby.empty() && inside(row.box,line) && row.box.w>=line.w*9/10 &&
                       row.ja.size()>=a.ja.size()+b.ja.size();
            });
            if(match!=wider.end()){
                rows[i-1]=std::move(*match);
                rows.erase(rows.begin()+i);
            }
            break;
        }
    }

    // At tiny sizes a dakuten can be a single source pixel. Check a
    // magnified copy, accepting only a single added voicing mark in an
    // otherwise identical long reading. Keep the original detector bounds.
    void checkTinyKana(const Frame& f,Rect crop,Block& row,Ocr& stats){
        if(crop.h>32 || row.ja.size()<10 || row.confidence>=.94f)return;
        Frame large(4*crop.w,4*crop.h);
        for(int y=0;y<large.h;++y)for(int x=0;x<large.w;++x)
            large.data[size_t(y)*large.w+x]=f.pixels()[size_t(crop.y+y/4)*f.w+crop.x+x/4];
        auto retry=read(large,large.rect(),false,stats,true);
        if(retry.size()!=1 || retry[0].confidence<.85f)return;
        auto& reading=row.ja;
        const auto& alt=retry[0].ja;
        auto end=reading.find_last_not_of(L"・．…")+1;
        if(end!=alt.find_last_not_of(L"・．…")+1)return;
        size_t pos=std::mismatch(reading.begin(),reading.begin()+end,alt.begin()).first-reading.begin();
        if(pos<end && alt[pos]==reading[pos]+1 &&
           std::wstring_view(L"かきくけこさしすせそたちつてとはひふへほ").contains(reading[pos]) &&
           reading.compare(pos+1,end-pos-1,alt,pos+1,end-pos-1)==0)reading[pos]=alt[pos];
    }

    void recoverExchangeCells(const Frame& f,Rect v,Blocks& rows,Ocr& stats){
        // Glow across the card gutters can join neighboring item names.
        // Re-read both cells separately before grouping names and counts.
        for(int y:{494,1400})for(int col:{0,1}){
            int x=1620+col*738;
            // Leave space on the mascot side of the grid. When the glow
            // overlaps that margin the detector can miss the first kana.
            auto left=col?hudBox(v,x,y,x+710,y+172):hudBox(v,x-10,y-20,x+710,y+180);
            auto right=hudBox(v,x+738,y,x+1448,y+172);
            auto spans=[&](const Block& b){
                auto r=b.box;
                return r.y>=left.y && r.bottom()<=left.bottom() &&
                       r.x<left.right()-left.w/4 && r.right()>right.x+right.w/4;
            };
            if(!std::ranges::any_of(rows,spans))continue;
            Blocks split;
            for(auto cell:{left,right}){
                auto item=wideStory(f,cell,stats);
                if(item.size()!=1 || !uiLabel(item.front().ja))break;
                item.front().kind=3;
                split.push_back(std::move(item.front()));
            }
            if(split.size()!=2)continue;
            std::erase_if(rows,[&](const Block& b){
                return spans(b) || inside(b.box,left) || inside(b.box,right);
            });
            rows.append_range(split);
            std::ranges::sort(rows,{},[](const Block& b){return 2*b.box.y+b.box.h;});
        }
        // Full-screen detection may omit either end after a scroll.
        // Only promote a matched, longer glossary entry from that cell.
        for(int y:{596,1500})for(int x:{1968,2706,3446}){
            auto cell=hudBox(v,x-350,y-102,x+350,y+70);
            auto countBand=hudBox(v,x-48,y+108,x+48,y+140);
            bool paired=std::ranges::any_of(rows,[&](const Block& b){
                return inside(b.box,countBand) && remainingCount(b.ja);
            });
            if(paired && std::ranges::none_of(rows,[&](const Block& b){return inside(b.box,cell);})){
                // Small recognition input often preserves the first kana on
                // a textured card where full-page detection finds no name.
                auto items=read(f,cell,false,stats);
                for(auto& item:items){
                    auto r=item.box;
                    if(!uiLabel(item.ja) || item.confidence<.8f || r.h<cell.h/4 ||
                       abs(2*r.x+r.w-2*cell.x-cell.w)>cell.w/5)continue;
                    item.kind=3;
                    rows.push_back(std::move(item));
                    break;
                }
            }
            for(auto& row:rows){
                if(!inside(row.box,cell) || knownUiTerm(row.ja) || row.ja.size()<4)continue;
                auto result=wideStory(f,cell,stats);
                if(result.size()!=1)continue;
                const auto& fullName=result.front().ja;
                if(!knownUiTerm(fullName) || fullName.size()<=row.ja.size() ||
                   (!fullName.ends_with(row.ja) && !fullName.starts_with(row.ja)))continue;
                row=std::move(result.front());
                row.kind=3;
            }
        }
    }

    Blocks readNotice(const Frame& f,Rect r,Ocr& stats){
        // Suppress Home artwork under the translucent mask.
        Frame mask(r.w,r.h);
        for(int y=0;y<r.h;++y)for(int x=0;x<r.w;++x){
            int lum=luminance(f.pixels()[size_t(r.y+y)*f.w+r.x+x]);
            auto value=std::clamp((lum-104)*2,0,255);
            mask.data[size_t(y)*r.w+x]=0xff000000u|UINT32(value)*0x010101u;
        }
        auto rows=read(mask,mask.rect(),false,stats,true);
        // A quest requirement with a chapter AND character can exceed
        // the recognizer's line length. Split only a wide bottom line,
        // at the widest inter-glyph gap near the middle.
        Rect band{0,r.h/2,r.w,r.h*7/20};
        int gap=0,best=0,split=0,first=r.w,last=0;
        for(int x=0;x<r.w;++x){
            int ink=0;
            for(int y=band.y;y<band.bottom();++y)
                ink+=(mask.data[size_t(y)*r.w+x]&255)>155;
            if(ink>r.h/100){
                first=std::min(first,x);
                last=x;
                gap=0;
            }else if(++gap>best && x>r.w*44/100 && x<r.w*56/100){
                best=gap;split=x-gap/2;
            }
        }
        if(last-first>r.w*4/5 && best>=r.h/30 && split>0){
            auto left=read(mask,{0,band.y,split,band.h},false,stats,true);
            auto right=read(mask,{split,band.y,r.w-split,band.h},false,stats,true);
            if(left.size()==1 && right.size()==1){
                auto& row=left.front();
                row.ja+=right.front().ja;
                row.box=united(row.box,right.front().box);
                std::erase_if(rows,[&](const Block& old){return inside(old.box,band);});
                rows.push_back(std::move(row));
            }
        }
        for(auto& b:rows){
            b.box.x+=r.x;b.box.y+=r.y;b.lines={b.box};
        }
        return rows;
    }

};
Ocr::Ocr()=default;
Ocr::~Ocr()=default;
void Ocr::fallback(){
    gpu.reset();clearTitle();tier.clear();adapter=L"Windows OCR (CPU)";
    notice=L"OCR 엔진 오류 · Windows OCR 사용 중";
}
void Ocr::prepare(const Str& backend,const Path& directory,const Str& model,Cancel cancelled){
    if(cancelled())return;
    requested=backend;requestedModel=model;gpu.reset();clearTitle();tier.clear();engine=nullptr;failures={};notice.clear();
    adapter=L"Windows OCR (CPU)";
    if(backend!=L"winrt"){
        auto initialized=attempt([&]{
            gpu=std::make_unique<OcrGpu>(directory);
            adapter=gpu->start(backend,directory,model,tier,cancelled);
        });
        if(cancelled()){gpu.reset();requested.clear();requestedModel.clear();tier.clear();return;}
        if(!initialized){
            diag::warn(L"ocr",L"Initialization failed, falling back to WinRT: {}",diag::detail(initialized.error().message));
            fallback();return;
        }
    }
    diag::info(L"ocr",L"Selected adapter={} model={}",adapter,tier.empty()?L"WinRT ja":tier.c_str());
    notice=L"OCR 준비됨 · "+shortName(adapter);
    if(!tier.empty())notice+=L" ("+tier+L")";
}
namespace {
void join(Block& a,const Block& b){
    auto& last=a.lines.back();
    auto r=b.box;
    int height=std::max(last.h,r.h);
    // Ruby can split the base line into two detections. Preserve their
    // reading order and a single baseline when the centers coincide.
    if(abs(2*(last.y-r.y)+last.h-r.h)<height/2 &&
       std::max(last.x-r.right(),r.x-last.right())<height*3){
        if(r.x<last.x){
            auto begin=a.ja.rfind(L'\n');
            a.ja.insert(begin==Str::npos?0:begin+1,b.ja+L"　");
        }else a.ja+=L"　"+b.ja;
        last=united(last,r);
    }else{
        a.ja+=L"\n"+b.ja;
        a.lines.push_back(r);
    }
    a.box=united(a.box,r);
    a.ruby.append_range(b.ruby);
}
void replaceOnce(Str& s,std::wstring_view from,std::wstring_view to){
    auto i=s.find(from);
    if(i!=s.npos)s.replace(i,from.size(),to);
}
void normalizeLabel(Block& line,int height){
    auto& s=line.ja;
    // Only remove leading accelerator glyphs when followed by a Japanese control.
    for(std::wstring_view key:{L"BSIESC M",L"BSIESC",L"BS ESC",L"Enter",L"Tab",L"QE",L"T",L"M",L"*",L"9"}){
        if(!s.starts_with(key))continue;
        if(key==L"9" && s!=L"9スキップ")continue;
        auto rest=trim(s.substr(key.size()));
        if(rest.empty() || !japanese(std::wstring_view(rest).substr(0,1)))continue;
        // The final small kana of the footer prompt can be lost at the frame edge.
        if(key==L"Enter" && rest==L"次" && line.box.y>height*94/100 && line.box.w>line.box.h*3)rest+=L"へ";
        int pitch=line.box.y>height*94/100?height*26/1000:line.box.h;
        int inset=std::max(0,line.box.w-int(rest.size())*std::max(1,pitch));
        line.box.x+=inset;line.box.w-=inset;line.lines={line.box};
        s=rest;break;
    }
    // Common CTC omissions in fixed system prompts and mixed-script labels.
    replaceOnce(s,L"タップて次へ",L"タップして次へ");
    replaceOnce(s,L"盛リ",L"盛り");
    if(s.ends_with(L"RankUP") || s.ends_with(L"Rank UP")){
        s=trim(s.substr(0,s.rfind(L"Rank")))+L" Rank UP";
    }

}
// Only narrow the default cinematic band if the outer margins have no white
// lettering. A long line, custom ROI or bright background keeps the wide pass.
Rect cinematicBand(const Frame& f,Rect view,Rect band){
    Rect center=Roi{.295,.661333,.410,.220445}.pixels(view);
    const auto defaults=Config{}.layout(true).regions;
    if(band!=united(defaults[0].pixels(view),defaults[1].pixels(view)))return band;
    auto pixels=f.pixels();
    int pad=std::max(1,view.h/25);
    for(int y=band.y;y<band.bottom();y+=2){
        auto row=pixels.data()+size_t(y)*f.w;
        auto white=[&](int start,int end){
            for(int x=start;x<end;x+=2){
                auto rgb=row[x];
                if((rgb&255)>190 && (rgb>>8&255)>190 && (rgb>>16&255)>190)return true;
            }
            return false;
        };
        if(white(band.x,center.x+pad) || white(center.right()-pad,band.right()))return band;
    }
    return center;
}
}
Blocks Ocr::scanGpu(const Frame& f,Rect view,const Config& cfg,bool ui,bool skills,NarrationScan mode){
    if(ui){
        Blocks lines;
        if(skills){
            for(auto roi:skillAreas){
                auto rows=gpu->read(f,roi.pixels(view),false,*this,true);
                for(auto& b:rows){b.kind=3;lines.push_back(std::move(b));}
            }
        }else{
            auto modal=foreground(f,view);
            if(!modal.toast && guideLayout(f,view)==GuideLayout::Corridor && !f.speechPanel(view).w){
                std::optional<MapHud> scratch;
                const auto& hud=FrameAnalysis::mapFor(f,view,scratch);
                // Exclude the moving portal, the counter and all icons from
                // detection. Keep the native strip even on an empty read.
                for(int i=0;i<3;++i)if(hud.pickups&(1u<<i)){
                    int y=300+155*i;
                    auto r=hudBox(view,170,y-61,1060,y+61);
                    auto rows=gpu->read(f,r,false,*this,true);
                    for(auto& b:rows)if(uiLabel(b.ja))lines.push_back(std::move(b));
                }
                if(hud.bubble){
                    // Preserve small diacritics across a long single-line bubble.
                    auto crop=pathBubble.pixels(view);
                    auto rows=gpu->read(f,crop,tier==L"v6M" && crop.w>8*crop.h,*this,true);
                    if(tier==L"v5" && rows.size()==1)gpu->checkTinyKana(f,crop,rows.front(),*this);
                    for(auto& b:rows)if(uiLabel(b.ja))lines.push_back(std::move(b));
                }
                return lines;
            }
            auto active=modal.close || modal.bounds.w || gachaMenu(f,view)?Rect{}:f.dualBubble(view);
            if(active.w){
                lines=gpu->read(f,active,false,*this,true);
                lines.append_range(gpu->read(f,bubbleGuide(view),false,*this,true));
            }else if(modal.toast && modal.reward!=RewardPanel::None){
                lines=gpu->read(f,modal.bounds,true,*this,true);
                auto stones=stoneBand.pixels(view);
                std::erase_if(lines,[&](const Block& b){return inside(b.box,stones);});
                lines.append_range(gpu->read(f,stones,false,*this,true));
            }else if(modal.toast && !rewardToast(f,view)){
                lines=gpu->readNotice(f,modal.bounds,*this);
            }else{
                auto hud=SceneRouter::anchors(f,view);
                bool battle=!modal.bounds.w && !modal.close &&
                    (hud==SceneKind::BattleCommand || hud==SceneKind::BattleAction);
                lines=gpu->read(f,modal.toast?modal.bounds:f.rect(),!modal.toast,*this,true,battle);
            }
            // A bright hub background often hides the small shop caption
            // in the downscaled detection pass. Recover it from native pixels.
            auto has=[&](std::wstring_view name){
                return std::ranges::any_of(lines,[&](auto& line){return line.ja==name;});
            };
            auto header=[&](std::wstring_view suffix){
                return std::ranges::any_of(lines,[&](const Block& b){
                    return b.box.y<view.y+view.h*9/100 && b.box.x<view.x+view.w/4 && b.ja.ends_with(suffix);
                });
            };
            if(header(L"メインクエスト")){
                // Keep Latin text for identification only. The carousel filter
                // removes the probe rows before any translation is requested.
                auto logo=Roi{.28,.22,.44,.23}.pixels(view);
                auto identified=[&](const Block& b){
                    return inside(b.box,logo) && (b.ja.contains(L"MADOKA") || b.ja.contains(L"SORANA"));
                };
                if(std::ranges::none_of(lines,identified)){
                    // The medium detector can group the Latin lines with the
                    // much taller stylized glyphs, even in the full logo crop.
                    auto latin=Roi{.305,.315,.105,.095}.pixels(view);
                    auto probe=gpu->read(f,latin,false,*this);
                    if(std::ranges::none_of(probe,identified))probe=gpu->read(f,logo,false,*this);
                    lines.append_range(std::move(probe));
                }
            }
            if(has(L"交換所") && has(L"まとめて交換") && !modal.bounds.w && !modal.close)
                gpu->recoverExchangeCells(f,view,lines,*this);
            if(has(L"光の間") && has(L"ユニオン") && !has(L"ショップ")){
                auto shop=Roi{.445,.885,.11,.06}.pixels(view);
                for(auto& b:gpu->read(f,shop,false,*this,true)){
                    if(b.ja!=L"ショップ")continue;
                    std::erase_if(lines,[&](auto& old){return inside(old.box,shop);});
                    lines.push_back(std::move(b));
                    break;
                }
            }
            // Re-read small text at native resolution without including
            // the chest/book/portrait, or an adjacent countdown tile.
            auto recover=[&](Rect area,auto accepts){
                auto matches=[&](const Block& b){return inside(b.box,area) && accepts(b.ja);};
                if(std::ranges::any_of(lines,matches))return;
                auto rows=gpu->read(f,area,false,*this,true);
                if(!std::ranges::any_of(rows,matches))return;
                std::erase_if(lines,[&](const Block& b){return inside(b.box,area);});
                for(auto& b:rows)if(matches(b))lines.push_back(std::move(b));
            };
            if(!modal.bounds.w && !modal.close){
                if(header(L"ミッション"))
                    recover(Roi{.048,.131,.096,.069}.pixels(view),[](const Str& s){return s==L"デイリー";});
                if(has(L"編成") && has(L"挑戦"))
                    recover(Roi{.543,.502,.075,.059}.pixels(view),[](const Str& s){return s==L"パーティ";});
                if(guideLayout(f,view)==GuideLayout::Home){
                    for(int x:{476,838})recover(hudBox(view,x,852,x+250,940),[](const Str& s){
                        return s.starts_with(L"あと") && s.ends_with(L"日");
                    });
                    recover(hudBox(view,2780,1894,3168,2020),[](const Str& s){return s==L"パーティ";});
                }
            }
            auto panel=modal.close?Rect{}:f.speechPanel(view);
            if(!active.w && !modal.bounds.w && panel.w && panel.x<view.x+view.w/2 &&
               storyKeyboard(f,view)==GuideLayout::ShortStory){
                auto crop=f.speechInkBounds(panel);
                auto rows=gpu->read(f,crop,false,*this,true);
                if(std::ranges::any_of(rows,[](const Block& row){return uiLabel(row.ja);})){
                    std::erase_if(lines,[&](const Block& b){return inside(b.box,crop);});
                    lines.append_range(std::move(rows));
                }
            }
            if(!active.w && !modal.bounds.w && !gachaMenu(f,view) && panel.w && panel.x>view.x+view.w*7/10){
                auto crop=Roi{.68,.125,.20,.142}.pixels(view);
                auto rows=gpu->read(f,crop,false,*this,true);
                if(std::ranges::any_of(rows,[](auto& row){return uiLabel(row.ja);})){
                    std::erase_if(lines,[&](auto& row){return inside(row.box,crop);});
                    for(auto& row:rows){row.kind=3;lines.push_back(std::move(row));}
                }
            }
        }
        if(!skills)recoverUiRegions(f,view,lines,[&](const Frame& frame,Rect r){
            return gpu->read(frame,r,false,*this);
        },true);
        for(auto& b:lines)if(!guideRow(b.box,view))normalizeLabel(b,view.h);
        arrangeUi(f,view,lines);return lines;
    }
    if(f.speechPanel(view).w)return {};
    auto speaker=cfg.regions[0].pixels(view),dialogue=cfg.regions[1].pixels(view);
    auto band=cfg.subtitles?dialogue:united(speaker,dialogue);
    bool cinematic=cfg.cinematic && !cfg.subtitles && f.cinema(view);
    if(cinematic)band=cinematicBand(f,view,band);
    auto rows=cfg.subtitles?gpu->wideStory(f,band,*this):gpu->read(f,band,false,*this);
    if(!cfg.subtitles){
        gpu->recoverRubyBase(f,band,rows,*this);
        // A long plate extends beyond the configured short-name ROI.
        // Re-read inside the two stars before any character-level cleanup.
        auto plate=speakerCrop(f,view,speaker);
        if(plate.w>speaker.w){
            speaker=plate;
            auto cropped=gpu->read(f,plate,false,*this);
            if(!cropped.empty()){
                std::erase_if(rows,[&](const Block& row){return inside(row.box,speaker);});
                rows.insert(rows.begin(),cropped.begin(),cropped.end());
            }
        }
    }
    std::optional<Block> name,body;
    for(auto& row:rows){
        auto r=row.box;
        if(r.h<view.h/60 || r.h>view.h/12)continue;
        auto& s=row.ja;
        if(!cfg.subtitles && inside(r,speaker) && !name){
            auto first=s.find_first_not_of(L"◇◆+ ー・");
            if(first==s.npos)continue;
            s=s.substr(first,s.find_last_not_of(L"◇◆+ ・")-first+1);
            // Remove plate diamonds before validating the Latin alphabet.
            repairSpeaker(s);
            if(!japanese(s) && !latinSpeaker(s) && !unknownSpeaker(s))continue;
            int width=int(s.size())*r.h*(japanese(s) || unknownSpeaker(s)?85:46)/100;
            int mid=speaker.x+speaker.w/2;
            if(width>0 && width<r.w && mid-width/2>=r.x && mid+width/2<=r.right()){
                row.box={mid-width/2,r.y,width,r.h};row.lines={row.box};
            }
            row.kind=0;name=row;continue;
        }
        if(!inside(r,dialogue) || !japanese(s))continue;
        if(cfg.subtitles && !subtitleCandidate(f,view,row))continue;
        if(floorLabel(s,r,view) || s==L"次へ" || s==L"閉じる")return {};
        if(!cfg.subtitles && r.y>dialogue.bottom()-r.h-1 && r.h<view.h/40)continue;
        std::replace(s.begin(),s.end(),L'~',L'〜');
        if(body)join(*body,row);
        else body=row;
    }
    if(body && !cfg.subtitles && unclosedDialogue(body->ja) && body->lines.size()>=2){
        // The narrow recognizer sometimes loses the end of a long second line.
        auto last=body->ja.rfind(L'\n');
        if(last!=Str::npos)for(auto& row:gpu->wideStory(f,band,*this)){
            auto tail=body->ja.substr(last+1);
            if(!inside(row.box,body->lines.back()) || row.ja.size()<=tail.size() ||
               !row.ja.starts_with(tail.substr(0,std::min<size_t>(5,tail.size()))))continue;
            auto complete=body->ja.substr(0,last+1)+row.ja;
            if(unclosedDialogue(complete))continue;
            body->ja=std::move(complete);
            body->lines.back()=united(body->lines.back(),row.box);
            body->box=united(body->box,row.box);
            break;
        }
    }
    // A short reaction (e.g. あ…) can disappear in the wide detector pass.
    if (!body && name && !cfg.subtitles && dialogue.w > view.w/3) {
        int width = view.w * 3 / 10;
        Rect tight{dialogue.x+(dialogue.w-width)/2, dialogue.y, width, dialogue.h};
        for (auto& row : gpu->read(f,tight,false,*this)) {
            if (!japanese(row.ja) || row.box.h<view.h/60 || row.box.h>view.h/12 ||
                floorLabel(row.ja,row.box,view) || row.ja==L"次へ" || row.ja==L"閉じる") continue;
            if (body) join(*body,row);
            else body=row;
        }
    }
    Blocks result;
    if(cfg.choices){
        auto choices=cfg.regions[2].pixels(view);
        for(auto& row:gpu->read(f,choices,false,*this)){
            if(!uiLabel(row.ja) || (body && body->ja.contains(row.ja)) || (name && name->ja==row.ja))continue;
            row.kind=2;result.push_back(std::move(row));
        }
        if(result.size()<2)result.clear();
    }
    auto appendTitle=[&](bool requireEpisode){
        if(!cfg.episode)return;
        auto box=cfg.regions[3].pixels(view);
        appendHeading(f,box,requireEpisode,result,[&]{
            auto headings=gpu->read(f,box,false,*this);
            auto invalid=[&](const Block& row){
                return !uiLabel(row.ja) || row.box.h<view.h/85 || row.box.h>view.h/20;
            };
            std::erase_if(headings,invalid);
            for(auto& row:headings){
                row.kind=4;
                constexpr std::wstring_view token=L"Episode";
                auto marker=row.ja.find(token);
                if(marker==Str::npos || numberedEpisode(row.ja) ||
                   marker+token.size()+1!=row.ja.size() || iswalnum(row.ja.back()))continue;
                // A bracket-like final glyph may be a misread digit.
                auto r=row.box;
                int pad=r.h/4;
                auto matches=[&](Block& retry){
                    repairEpisode(retry.ja);
                    return numberedEpisode(retry.ja) &&
                           trim(retry.ja.substr(0,retry.ja.find(token)))==trim(row.ja.substr(0,marker));
                };
                // A lone lower baseline can also mean the upper one was
                // missed. Keep the full title height on the wide retry.
                if(headings.size()==1 && r.y-box.y>=r.h*2/3){
                    auto full=box;
                    full.w=std::min(box.right(),r.right()+pad)-box.x;
                    auto pair=gpu->wideStory(f,full,*this);
                    std::erase_if(pair,invalid);
                    if(pair.size()==2 && matches(pair.back()) && inside(pair.back().box,r)){
                        for(auto& line:pair)line.kind=4;
                        return pair;
                    }
                }
                int x=std::max(box.x,r.x-pad),y=std::max(box.y,r.y-pad);
                Rect band{x,y,std::min(box.right(),r.right()+pad)-x,std::min(box.bottom(),r.bottom()+pad)-y};
                for(auto& retry:gpu->read(f,band,false,*this)){
                    if(!matches(retry))continue;
                    row.ja=std::move(retry.ja);
                    break;
                }
            }
            return headings;
        });
    };
    auto recoverSpeaker=[&]{
        // Resolve known cast variants before starting a redundant OCR batch.
        if (name && !knownUiTerm(name->ja)) {
            Blocks corrected{*name};
            normalizeGlossary(corrected);
            if (knownUiTerm(corrected.front().ja)) name->ja=std::move(corrected.front().ja);
        }
        // A pale uniform can defeat the first detector. Re-read just the plate
        // with the near-white lettering isolated; do not replace known names.
        if(!cfg.subtitles && (!name || (japanese(name->ja) && !knownUiTerm(name->ja)))){
            Frame plate(speaker.w,speaker.h);
            for(int y=0;y<speaker.h;++y)for(int x=0;x<speaker.w;++x){
                auto px=f.pixels()[size_t(y+speaker.y)*f.w+speaker.x+x];
                auto value=std::clamp((luminance(px)-172)*4,0,255);
                plate.data[size_t(y)*speaker.w+x]=0xff000000u|UINT32(value)*0x010101u;
            }
            for(auto& line:gpu->read(plate,plate.rect(),false,*this)){
                auto& r=line.box;
                repairSpeaker(line.ja);
                if((!knownUiTerm(line.ja) && line.ja!=L"A-Q") || r.h<view.h/60 || abs(2*r.x+r.w-speaker.w)>speaker.w/3)continue;
                line.kind=0;
                r.x+=speaker.x;r.y+=speaker.y;
                int width=std::min(r.w,int(line.ja.size())*r.h*85/100);
                r.x=speaker.x+(speaker.w-width)/2;r.w=width;line.lines={r};
                name=std::move(line);
                break;
            }
        }
    };
    if(!body){
        if(!cfg.subtitles && storyKeys(f,view) && f.hasAdvanceDiamond(view,cinematic)){
            recoverSpeaker();
            if(name){
                result.insert(result.begin(),std::move(*name));
                appendTitle(false);
                return result;
            }
        }
        if(result.empty() && !name && !cfg.subtitles && allowNarration(mode,f,view))
            result=readNarration(f,view,[&](const Frame& frame,Rect r){return gpu->wideStory(frame,r,*this);});
        if(storyKeys(f,view))appendTitle(true);
        return result;
    }
    recoverSpeaker();
    if(!name && !cinematic && !cfg.subtitles && body->lines.size()==1 && !storyKeys(f,view) &&
       body->ja.find_first_of(L"。、！？」…!?")==Str::npos)return result;
    if(name)result.insert(result.begin(),std::move(*name));
    result.insert(result.begin()+(name?1:0),std::move(*body));
    appendTitle(false);
    return result;
}
}
