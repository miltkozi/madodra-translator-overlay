#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace md {
using Str=std::wstring;
using namespace std::chrono_literals;
using Clock=std::chrono::steady_clock;
using Cancel=std::function<bool()>;
inline void require(bool ok,const char* reason){if(!ok)throw std::runtime_error(reason);}
struct Error {Str message;};
template<class T>using Result=std::expected<T,Error>;
Str trim(Str);
}
