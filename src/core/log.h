#pragma once
#include "result.h"
#include <format>

namespace md::diag {
// Tests supply their own scratch root. Only a desktop session supplies instance.
void start(const Path& base,HINSTANCE instance=nullptr) noexcept;
bool flush() noexcept;
void stop() noexcept;
// Only for engine/setup diagnostic strings, never OCR results or HTTP bodies.
std::wstring_view detail(std::wstring_view message) noexcept;
// Call from a catch block. Arbitrary exception text may contain paths or payloads.
void exception(std::wstring_view category,std::wstring_view operation) noexcept;
bool openFolder(HWND owner) noexcept;
winrt::handle serverOutput(std::wstring_view summary) noexcept;
bool excludeFromCapture(HWND window,const wchar_t* name) noexcept;

enum class Level { info, warning, error };
inline constexpr size_t errorBudget=24;
void write(Level level,std::wstring_view category,Str message,std::wstring_view eventId={}) noexcept;

template<class... Args>
void info(std::wstring_view category,std::wformat_string<Args...> fmt,Args&&... args) noexcept {
    try { write(Level::info,category,std::format(fmt,std::forward<Args>(args)...)); } catch(...) {}
}
// The compile-time format literal is the event identity. Counts, codes and
// other arguments cannot turn one repeated error into distinct events.
template<class... Args>
void warn(std::wstring_view category,std::wformat_string<Args...> fmt,Args&&... args) noexcept {
    try { write(Level::warning,category,std::format(fmt,std::forward<Args>(args)...),fmt.get()); } catch(...) {}
}
template<class... Args>
void error(std::wstring_view category,std::wformat_string<Args...> fmt,Args&&... args) noexcept {
    try { write(Level::error,category,std::format(fmt,std::forward<Args>(args)...),fmt.get()); } catch(...) {}
}
}
