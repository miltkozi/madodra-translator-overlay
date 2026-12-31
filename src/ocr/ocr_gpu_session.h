#pragma once
namespace md {
class OcrGpu {
    static constexpr size_t initialBoxes=256,initialText=65536;
    Api api;
    madodra_ocr_t* context{};
    std::vector<madodra_ocr_box_t> boxes;
    std::vector<char> text;
public:
    explicit OcrGpu(const Path& directory):api(directory),boxes(initialBoxes),text(initialText){}
    ~OcrGpu(){if(context)api.destroy(context);}
    void resetBatches(){
        // The runtime trims each mode's saved tensor list to the number
        // of batches in its last inference. A blank input must leave zero
        // candidates, including any rejected later by the recognizer.
        constexpr uint8_t blank[4]{};
        for(int mode:{0,1}){
            char error[1024]{};
            int count=api.detect_and_rec(context,blank,1,1,4,mode,nullptr,0,nullptr,0,error,sizeof(error));
            require(count>=0,error);
            madodra_ocr_timing_t timing{};
            require(count==0 && api.last_timing(context,&timing)==0 && !timing.candidates &&
                    !timing.batches && !timing.reused_batches,"Failed to clear OCR batch cache");
        }
        // detect() may have grown the outputs and retried an inference.
        // Restore the original limits so retries are sequence-independent.
        boxes.assign(initialBoxes,{});
        text.assign(initialText,0);
    }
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
    // Some UI probes also use the unfiltered detector. Only story reads
    // may turn ruby into text.
    Blocks story(const Frame& frame,Rect roi,Ocr& stats,bool wide=true,Rect speaker={}){
        return detect(frame,roi,stats,wide,false,false,RubyMode::Story,speaker);
    }
    Blocks wideProbe(const Frame& frame,Rect roi,Ocr& stats){
        return detect(frame,roi,stats,true,false,false);
    }
private:
    Blocks detect(const Frame& frame,Rect roi,Ocr& stats,bool wideInput,bool ui,bool battle,
                  RubyMode mode=RubyMode::EraseOnly,Rect speaker={}){
        if(roi.w<8 || roi.h<8)return {};
        require(roi.x>=0 && roi.y>=0 && roi.right()<=frame.w && roi.bottom()<=frame.h,"Invalid OCR bounds");
        auto pixels=reinterpret_cast<const uint8_t*>(frame.pixels().data()+size_t(roi.y)*frame.w+roi.x);
        char error[1024]{};int count;
        for(;;){
            ocr_detail::checkpoint();
            count=api.detect_and_rec(context,pixels,roi.w,roi.h,frame.w*4,wideInput?1:0,boxes.data(),int(boxes.size()),
                text.data(),text.size(),error,sizeof(error));
            ocr_detail::checkpoint();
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
            if(b.w<=0 || b.h<=0 || b.x<0 || b.y<0 || b.x>roi.w-b.w || b.y>roi.h-b.h)continue;
            auto s=trim(utf8ToStr({text.data()+b.text_offset,b.text_length}));
            appendDetection(frame,lines,{roi.x+b.x,roi.y+b.y,b.w,b.h},std::move(s),b.confidence,ui,battle);
        }
        std::ranges::sort(lines,{},[](auto& b){return b.box.y*2+b.box.h;});
        removeRuby(lines,mode,speaker,&frame);
        return lines;
    }
public:
    void recoverRubyBase(const Frame& f,Rect band,Blocks& rows,Ocr& stats,Rect speaker){
        recoverRubyKana(f,band,rows,[&](const Frame& frame,Rect r){return story(frame,r,stats,true,speaker);});
        // Recognition can split the base on either side of a large ruby
        // span, dropping punctuation in the gap. Retry the wider detector
        // only for split lines and require one box spanning both fragments.
        for(size_t i=1;i<rows.size();++i){
            const auto& a=rows[i-1];
            const auto& b=rows[i];
            if(a.ruby.empty() && b.ruby.empty())continue;
            if(abs(a.box.y-b.box.y)>std::max(a.box.h,b.box.h)/3)continue;
            auto wider=story(f,band,stats,true,speaker);
            if(recoverSplitDialogue(rows[i-1],b,wider))rows.erase(rows.begin()+i);
            break;
        }
    }

    // At tiny sizes a dakuten can be a single source pixel. Check a
    // magnified copy, accepting only a single added voicing mark in an
    // otherwise identical long reading. Keep the original detector bounds.
    void checkTinyKana(const Frame& f,Rect crop,Block& row,Ocr& stats){
        if(crop.h>32 || row.ja.size()<10 || row.confidence>=.94f)return;
        OwnedFrame large(4*crop.w,4*crop.h);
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
                auto item=wideProbe(f,cell,stats);
                if(item.size()!=1 || !uiLabel(item.front().ja))break;
                item.front().kind=BlockKind::Ui;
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
        for(int y:hud::productRows)for(int x:hud::productColumns){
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
                    item.kind=BlockKind::Ui;
                    rows.push_back(std::move(item));
                    break;
                }
            }
            for(auto& row:rows){
                if(!inside(row.box,cell) || knownUiTerm(row.ja) || row.ja.size()<4)continue;
                auto result=wideProbe(f,cell,stats);
                if(result.size()!=1)continue;
                const auto& fullName=result.front().ja;
                if(!knownUiTerm(fullName) || fullName.size()<=row.ja.size() ||
                   (!fullName.ends_with(row.ja) && !fullName.starts_with(row.ja)))continue;
                row=std::move(result.front());
                row.kind=BlockKind::Ui;
            }
        }
    }

    Blocks readNotice(const Frame& f,Rect r,Ocr& stats){
        // Suppress Home artwork under the translucent mask.
        OwnedFrame mask(r.w,r.h);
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
}
