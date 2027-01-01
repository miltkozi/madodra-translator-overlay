#pragma once

#include <cstdint>
#include <string>

#if defined(__ELF__)
#pragma GCC visibility push(hidden)
#endif
namespace plamo {
struct Result {
    std::string text, backend, error;
    int64_t loadMs{}, prefillMs{}, decodeMs{};
    int32_t promptTokens{}, generatedTokens{};
    bool cancelled{};
};

// An empty prompt only loads and warms the model.
Result run(const std::string& dir, const std::string& model, bool automatic, const std::string& prompt, int maxTokens);
void resetCancellation();
void cancel();
void unload();
}
#if defined(__ELF__)
#pragma GCC visibility pop
#endif
