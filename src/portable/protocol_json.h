#pragma once
#include "portable/unicode.h"
#include <map>

namespace md::protocol {
// Strict JSON for provider envelopes. No string/number/boolean coercions.
// Missing fields are distinct from explicit null (notably finish_reason).
struct Json {
    enum Type { Missing, Null, Boolean, Number, String, Array, Object } type=Missing;
    Str value;
    std::vector<Json> items;
    std::map<Str,Json,std::less<>> fields;
    const Json& operator[](std::wstring_view key)const;
    const Json& single()const;
    const Str& string()const;
    double number()const;
    bool has(std::wstring_view key)const{return fields.contains(key);}
};
Json readJson(std::string_view);
std::string quote(std::string_view);
}
