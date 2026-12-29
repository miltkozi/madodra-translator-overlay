#pragma once
#include "block.h"

namespace md {
class GlossaryMatcher{
    friend bool knownUiTerm(const Str&);
    friend Str glossaryLabel(const Str&);
    struct Term{Str source,folded;bool properName;};
    std::vector<Term> terms;
    std::map<Str,Str> labels;
    std::vector<Str> speakers;
    std::unordered_map<wchar_t,std::vector<size_t>> starts;
public:
    explicit GlossaryMatcher(const Str& text={});
    Str speakerMatch(const Str&,bool* ambiguous=nullptr)const;
    Str normalize(Str text,bool shortLabel,bool speaker=false)const;
};
void normalizeGlossary(Blocks&);
Str glossaryLabel(const Str&);
Str fuzzySpeakerMatch(const Str&);
bool knownUiTerm(const Str&);
}
