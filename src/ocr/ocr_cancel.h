#pragma once
#include "ocr.h"

namespace md {
// OCR and its nested recrops are synchronous on one worker. Standalone
// tools and replay tests have no generation to cancel.
namespace ocr_detail {
inline thread_local const Cancel* currentCancel=nullptr;
struct CancelScope {
    Cancel callback;
    const Cancel* previous;
    explicit CancelScope(Cancel stop):callback(std::move(stop)),previous(std::exchange(currentCancel,&callback)){}
    CancelScope(const CancelScope&)=delete;
    ~CancelScope(){currentCancel=previous;}
};
inline bool cancelled(){return currentCancel && (*currentCancel)();}
inline void checkpoint(){require(!cancelled(),"OCR cancelled");}
}

}
