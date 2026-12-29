#pragma once
#include "block.h"
#include <map>
#include <unordered_map>

namespace md {
class GlossaryMatcher{
    friend bool knownUiTerm(const Str&);
    friend Str glossaryLabel(const Str&);
    struct Term{Str source,folded;bool properName;};
    std::vector<Term> terms;
    std::map<Str,Str> labels;
    std::vector<Str> speakers;
    std::unordered_map<wchar_t,std::vector<size_t>> starts;
    std::vector<std::pair<Str,Str>> translations;
    std::vector<size_t> longestFirst;
public:
    explicit GlossaryMatcher(const Str& text={});
    std::vector<std::pair<Str,Str>> translationTerms(const Str& context)const;
    Str speakerMatch(const Str&,bool* ambiguous=nullptr)const;
    Str normalize(Str text,bool shortLabel,bool speaker=false)const;
};
using GlossarySnapshot=std::shared_ptr<const GlossaryMatcher>;
GlossarySnapshot currentGlossary();
// Install the desktop file loader at startup, before any worker is started.
void setGlossaryLoader(GlossarySnapshot(*)());
// Synchronous OCR passes bind a snapshot for nested UI helpers on this thread.
class GlossaryScope {
    GlossarySnapshot prior;
public:
    explicit GlossaryScope(GlossarySnapshot);
    ~GlossaryScope();
    GlossaryScope(const GlossaryScope&)=delete;
};
void normalizeGlossary(Blocks&);
Str glossaryLabel(const Str&);
Str fuzzySpeakerMatch(const Str&);
bool knownUiTerm(const Str&);
}
