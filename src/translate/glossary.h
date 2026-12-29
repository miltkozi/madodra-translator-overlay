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
    std::vector<std::pair<Str,Str>> translations;
    std::vector<size_t> longestFirst;
public:
    explicit GlossaryMatcher(const Str& text={});
    JsonArray translationTerms(const Str& context)const;
    Str speakerMatch(const Str&,bool* ambiguous=nullptr)const;
    Str normalize(Str text,bool shortLabel,bool speaker=false)const;
};
std::shared_ptr<const GlossaryMatcher> currentGlossary();
void normalizeGlossary(Blocks&);
Str glossaryLabel(const Str&);
Str fuzzySpeakerMatch(const Str&);
bool knownUiTerm(const Str&);
}
