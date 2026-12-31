#pragma once
// The digest covers the phase, count and complete canonical record stream.
// No live directory or file is mutated until "applying" is durable.
Str update::journalText(View phase,View entries){
    auto body=std::format(L"phase={}\ncount={}\n{}",phase,std::ranges::count(entries,L'\n'),entries);
    return L"replace-v3\nsha256="+setup::sha256(utf(body))+L"\n"+body;
}
namespace {
constexpr auto journalName=L"replacing.txt";
struct RestoreEntry {wchar_t kind;Path relative;Str stamp;bool swapped;};
struct Plan {
    Path container;
    Str phase,records;
    std::vector<RestoreEntry> entries;
    size_t imageSlot=Str::npos;
    bool finalizing()const{return phase==L"finalizing";}
};
Str fingerprint(const Path& file){
    require(existsPlain(file,false),"복구할 파일이 누락되었습니다.");
    return std::to_wstring(fs::file_size(file))+L":"+setup::fileSha256(file);
}
void verifyFile(const Path& file,const Str& stamp){
    require(fingerprint(file)==stamp,"업데이트 백업의 크기 또는 SHA-256이 일치하지 않습니다.");
}
void verifyRestored(const Path& base,const Plan& plan,bool includeImage){
    for(const auto& entry:plan.entries){
        if(!entry.swapped || (!includeImage && entry.relative==exeName))continue;
        if(entry.kind=='R')verifyFile(base/entry.relative,entry.stamp);
        else require(!existsPlain(base/entry.relative,entry.kind=='D'),"업데이트 추가 파일 복구가 불완전합니다.");
    }
}
void publishPlan(const Path& backup,View phase,View entries){
    auto tmp=backup/L"plan.tmp";
    auto data=update::journalText(phase,entries);
    require(data.size()<=(16u<<20),"업데이트 기록 크기 초과");
    if(existsPlain(tmp,false))winrt::check_bool(DeleteFileW(tmp.c_str()));
    writeNew(tmp,data);
    winrt::check_bool(MoveFileExW(tmp.c_str(),(backup/journalName).c_str(),
                                 MOVEFILE_WRITE_THROUGH|MOVEFILE_REPLACE_EXISTING));
}
Plan readPlan(const Path& base,const Path& backup){
    auto journal=backup/journalName;
    require(existsPlain(journal,false) && fs::file_size(journal)<=16u<<20,"업데이트 복구 기록 오류");
    auto text=readFile(journal);
    auto start=text.find(L"\nphase=");
    auto count=text.find(L"\ncount=");
    require(start!=Str::npos && count!=Str::npos && text.ends_with('\n'),"업데이트 복구 기록 형식 오류");
    auto records=text.find(L'\n',count+1);
    Plan plan;
    plan.container=backup;
    plan.phase=text.substr(start+7,count-start-7);
    const bool preparing=plan.phase==L"preparing";
    plan.records=text.substr(records+1);
    require((preparing || plan.phase==L"applying" || plan.finalizing()) &&
            text==update::journalText(plan.phase,plan.records) && fs::file_size(journal)==text.size(),
            "업데이트 기록 무결성 오류");
    std::wistringstream input(plan.records);
    auto& entries=plan.entries;
    std::set<Str> recordedPaths,previous,ready;
    size_t index=0;
    bool pending=false;
    // Finalization freezes the move evidence under the journal checksum.
    // Older journals without this record still have their original slots.
    Str mask;
    if(plan.finalizing() && plan.records.starts_with(L"S ")){
        std::getline(input,mask);
        mask.erase(0,2);
        require(!mask.empty() && mask.find_first_not_of(L"01")==Str::npos,"업데이트 교체 목록 오류");
    }
    auto frozen=[&](bool consumed){
        if(mask.empty())return consumed;
        require(entries.size()<mask.size() && (consumed || mask[entries.size()]=='0'),"업데이트 교체 상태 오류");
        return mask[entries.size()]=='1';
    };
    if(!preparing)require(existsPlain(backup/L"new",true) || !mask.empty(),"업데이트 준비 폴더 누락");
    existsPlain(backup/L"dirs",true);
    for(Str line;std::getline(input,line);){
        require(line.size()>2 && line[1]==' ' && View(L"DRA").contains(line[0]),"업데이트 기록 형식 오류");
        auto name=line.substr(2);
        Str stamp;
        if(line[0]=='R' && !preparing){
            auto split=name.find(' ');
            require(split!=Str::npos,"백업 파일 검증 정보 누락");
            stamp=name.substr(split+1);
            name.resize(split);
        }
        Path path(name);
        bool directory=line[0]=='D';
        require(!path.has_root_path() && name==path.generic_wstring() && recordedPaths.insert(name).second &&
                (directory || bundled(name) || name==L"glossaries/madoka_exedra.conflicts.txt" ||
                 name==L"runtime/plamo3-fast/glossaries/madoka_exedra.conflicts.txt"),"업데이트 복구 대상 오류");
        Path prefix;
        for(auto& part:path){
            require(safeName(part.native()),"업데이트 복구 경로 오류");
            prefix/=part;
            if(directory || prefix!=path){
                existsPlain(base/prefix,true);
                existsPlain(backup/prefix,true);
            }
        }
        bool swapped=false;
        if(directory){
            require(!index,"업데이트 폴더 순서 오류");
            if(!preparing)swapped=frozen(!existsPlain(backup/L"dirs"/std::to_wstring(entries.size()),true));
        }else{
            bool replaced=line[0]=='R';
            if(name==exeName && replaced)plan.imageSlot=index;
            if(replaced)previous.insert(name);
            if(!preparing){
                require(existsPlain(backup/path,false)==replaced,"업데이트 백업과 교체 목록이 다릅니다.");
                if(replaced)verifyFile(backup/path,stamp);
                auto slot=L"new/"+std::to_wstring(index);
                bool unmoved=existsPlain(backup/slot,false);
                swapped=frozen(!unmoved);
                require(!pending || !swapped,"업데이트 교체 순서 오류");
                if(swapped)existsPlain(base/path,false);
                if(unmoved)ready.insert(slot);
                pending=!swapped;
            }
            ++index;
        }
        entries.push_back({line[0],path,std::move(stamp),swapped});
    }
    require(mask.empty() || mask.size()==entries.size(),"업데이트 교체 항목 수 오류");
    // Older journals moved the image last. Preserve their slot mapping
    // during recovery, but new transactions always require slot zero.
    require(index && (plan.imageSlot==0 || plan.imageSlot==index-1),"업데이트 기록이 불완전합니다.");
    for(auto& entry:entries)if(entry.kind=='D'){
        auto prefix=entry.relative.generic_wstring()+L"/";
        auto it=recordedPaths.lower_bound(prefix);
        require(it!=recordedPaths.end() && it->starts_with(prefix),"업데이트 복구 폴더 오류");
    }
    // Check both directions before the first deletion. Even a recomputed
    // checksum cannot turn a backed-up file into an addition or omit it.
    for(const auto& entry:fs::recursive_directory_iterator(backup)){
        auto path=entry.path();
        auto flags=GetFileAttributesW(path.c_str());
        require(flags!=INVALID_FILE_ATTRIBUTES && !(flags&FILE_ATTRIBUTE_REPARSE_POINT),"업데이트 백업 경로 오류");
        if(flags&FILE_ATTRIBUTE_DIRECTORY)continue;
        auto name=path.lexically_relative(backup).generic_wstring();
        if(name==markerTmp || name==marker || name==journalName || name==L"plan.tmp" || name==L"old/0" || name==L"log.tmp" ||
           (!preparing && (name==approvalFence || name==L"restore.log" || name==L"restore.tmp")))continue;
        if(preparing && name.starts_with(L"new/"))continue;
        require(previous.erase(name) || ready.erase(name),"교체 목록에 없는 업데이트 백업입니다.");
    }
    require(preparing || (previous.empty() && ready.empty()),"업데이트 백업이 누락되었습니다.");
    if(plan.finalizing()){
        require(existsPlain(backup/L"old",true),"복구 실행 파일 폴더가 없습니다.");
        auto image=std::ranges::find(entries,Path(exeName),&RestoreEntry::relative);
        require(image->swapped,"복구 실행 파일 교체 기록 누락");
        auto pendingImage=backup/L"old/0";
        bool moved=!existsPlain(pendingImage,false);
        if(!moved)verifyFile(pendingImage,image->stamp);
        verifyRestored(base,plan,moved);
    }
    return plan;
}

template<class Operation>
DWORD retryRestore(Operation op){
    for(unsigned retry=0;;++retry){
        if(op())return ERROR_SUCCESS;
        auto error=GetLastError();
        if(retry>=20 || (error!=ERROR_SHARING_VIOLATION && error!=ERROR_LOCK_VIOLATION &&
                         error!=ERROR_ACCESS_DENIED))return error;
        Sleep(100);
    }
}

void writeReport(const Path& backup,View report){
    auto tmp=backup/L"log.tmp";
    if(existsPlain(tmp,false))winrt::check_bool(DeleteFileW(tmp.c_str()));
    writeNew(tmp,report);
    winrt::check_bool(MoveFileExW(tmp.c_str(),(backup/L"restore.log").c_str(),
                                 MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH));
}
void finishImage(const Path& base,Path backup,const Plan& plan){
    auto original=base/backupName;
    auto stage=base/stageName;
    // After a successful rollback a pre-journal executable only knows
    // how to clean staging. Leave no blocking backup in its install root
    // if power is lost between the final rename and the completion marker.
    if(backup==original && existsPlain(stage,true) && ownedStage(stage)){
        auto staged=stage/transactionName;
        winrt::check_bool(MoveFileExW(backup.c_str(),staged.c_str(),MOVEFILE_WRITE_THROUGH));
        backup=staged;
    }
    auto old=backup/L"old/0";
    DWORD error{};
    if(existsPlain(old,false)){
        error=retryRestore([&]{return MoveFileExW(old.c_str(),(base/exeName).c_str(),
                                                  MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);});
    }
    auto log=backup/L"restore.log";
    auto report=existsPlain(log,false)?readFile(log):Str{};
    writeReport(backup,report+std::format(L"{}\t{}\n",error,exeName));
    if(error)reportBackup(backup);
    verifyRestored(base,plan,true);
    completeRollback(backup);
    // Pre-journal executables can only remove an empty stage ownership
    // flag. Leave the completed transaction nested inside that stage.
    if(backup!=original && !legacyStage(stage) && !MoveFileExW(backup.c_str(),original.c_str(),MOVEFILE_WRITE_THROUGH))
        diag::warn(L"update",L"Completed rollback retained in staging");
}
void restoreTransaction(const Path& base,const Path& backup,const Plan& plan){
    // Never mutate the live tree while a stale marker cannot be retired.
    // The still-present fence prevents cleanup even if deletion is denied.
    if(existsPlain(backup/marker,false)){
        require(!completeTransaction(backup),"이미 완료된 업데이트입니다.");
        winrt::check_bool(DeleteFileW((backup/marker).c_str()));
    }
    if(plan.finalizing())return finishImage(base,backup,plan);
    require(plan.phase==L"applying","복구할 거래가 없습니다.");
    Str report;
    bool success=true;
    auto restore=[&](const RestoreEntry& entry){
        auto file=base/entry.relative;
        if(entry.kind=='D')return retryRestore([&]{return RemoveDirectoryW(file.c_str());});
        if(entry.kind=='A')return retryRestore([&]{return DeleteFileW(file.c_str());});
        auto copy=backup/L"restore.tmp";
        if(existsPlain(copy,false))winrt::check_bool(DeleteFileW(copy.c_str()));
        auto error=retryRestore([&]{return CopyFileW((backup/entry.relative).c_str(),copy.c_str(),TRUE);});
        if(!error){
            verifyFile(copy,entry.stamp);
            error=retryRestore([&]{return MoveFileExW(copy.c_str(),file.c_str(),
                                                      MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);});
        }
        if(error)retryRestore([&]{return DeleteFileW(copy.c_str());});
        return error;
    };
    const RestoreEntry* image=nullptr;
    for(auto it=plan.entries.rbegin();it!=plan.entries.rend();++it){
        if(!it->swapped)continue;
        if(it->relative==exeName){image=&*it;continue;}
        auto error=restore(*it);
        if(it->kind!='R' && (error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND))error=0;
        if(error)success=false;
        report+=std::format(L"{}\t{}\n",error,it->relative.generic_wstring());
    }
    writeReport(backup,report);
    if(!success)reportBackup(backup);
    if(!image){completeRollback(backup);return;}
    verifyRestored(base,plan,false);
    // Preserve the named backups for diagnostics. old/0 is consumed by
    // the final atomic rename, so its absence is meaningful on re-entry.
    if(!existsPlain(backup/L"old",true))createPrivateDirectory(backup/L"old");
    auto old=backup/L"old/0";
    if(existsPlain(old,false))winrt::check_bool(DeleteFileW(old.c_str()));
    winrt::check_bool(CopyFileW((backup/exeName).c_str(),old.c_str(),TRUE));
    verifyFile(old,image->stamp);
    Str mask=L"S ";
    for(const auto& entry:plan.entries)mask+=entry.swapped?L'1':L'0';
    publishPlan(backup,L"finalizing",mask+L"\n"+plan.records);
    finishImage(base,backup,readPlan(base,backup));
}
}
