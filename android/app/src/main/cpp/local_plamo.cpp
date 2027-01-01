#include "local_plamo.h"

#if defined(__ANDROID__) && defined(__aarch64__)
#include "third_party/llama/llama.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <dirent.h>
#include <dlfcn.h>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace plamo {
namespace {
using Clock = std::chrono::steady_clock;
int64_t elapsed(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}
std::atomic_bool stopped{false};
std::mutex serial;
constexpr int contextSize = 2048, batchSize = 512, prefillChunk = 64;

// Process-lifetime registry. Only C entry points cross the shared library boundary.
struct Api {
    void *base{}, *ggml{}, *llama{};
    bool initialized{}, hexagonTried{};
#define FUNCTIONS(X) \
    X(ggml_backend_load_all_from_path) X(ggml_backend_load) X(ggml_backend_dev_by_name) X(ggml_backend_dev_by_type) \
    X(llama_backend_init) X(llama_model_default_params) X(llama_context_default_params) \
    X(llama_model_load_from_file) X(llama_init_from_model) X(llama_model_get_vocab) \
    X(llama_get_memory) X(llama_memory_clear) X(llama_tokenize) X(llama_vocab_n_tokens) \
    X(llama_batch_ext_init) X(llama_batch_ext_free) X(llama_batch_ext_clear) \
    X(llama_batch_ext_add_token) X(llama_batch_ext_set_pos) X(llama_batch_ext_set_output_logits) \
    X(llama_process) X(llama_get_logits_ith) X(llama_token_to_piece) X(llama_vocab_is_eog) \
    X(llama_vocab_is_control) X(llama_vocab_get_text) X(llama_free) X(llama_model_free)
#define DECLARE(name) decltype(&::name) name{};
    FUNCTIONS(DECLARE)
#undef DECLARE

    // After a DSP abort even probing the Hexagon plugin could crash the replacement
    // process. Match ggml's CPU score selection without loading other plugins.
    void loadCpuOnly(const std::string& dir) {
        std::unique_ptr<DIR, decltype(&closedir)> entries(opendir(dir.c_str()), closedir);
        if (!entries) throw std::runtime_error("cpu directory");
        int best = 0;
        std::string chosen;
        while (auto* entry = readdir(entries.get())) {
            const std::string_view name(entry->d_name);
            if (!name.starts_with("libggml-cpu-android_armv") || !name.ends_with(".so")) continue;
            const auto path = dir + "/" + entry->d_name;
            std::unique_ptr<void, decltype(&dlclose)> plugin(dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL), dlclose);
            if (!plugin) continue;
            auto score = reinterpret_cast<int (*)()>(dlsym(plugin.get(), "ggml_backend_score"));
            const int value = score ? score() : 0;
            if (value > best) { best = value; chosen = path; }
        }
        if (!best || !ggml_backend_load(chosen.c_str())) throw std::runtime_error("cpu backend");
    }

    void load(const std::string& dir, bool automatic) {
        if (initialized) {
            if (automatic && !hexagonTried) {
                hexagonTried = true;
                ggml_backend_load((dir + "/libggml-hexagon.so").c_str());
            }
            return;
        }
        auto open = [&](void*& handle, const char* filename) {
            if (!handle) handle = dlopen((dir + "/" + filename).c_str(), RTLD_NOW | RTLD_LOCAL);
            if (!handle) throw std::runtime_error(filename);
        };
        // HtpAssets and QnnDetector install both DSP search paths before this call.
        if (setenv("GGML_HEXAGON_OPPOLL", "50", 1)) throw std::runtime_error("setenv");
        open(base, "libggml-base.so");
        open(ggml, "libggml.so");
        open(llama, "libllama.so");
#define BIND(name) \
        for (auto handle : {llama, ggml, base}) { \
            name = reinterpret_cast<decltype(name)>(dlsym(handle, #name)); \
            if (name) break; \
        } \
        if (!name) throw std::runtime_error(#name);
        FUNCTIONS(BIND)
#undef BIND
#undef FUNCTIONS
        if (automatic) {
            hexagonTried = true;
            ggml_backend_load_all_from_path(dir.c_str());
        } else loadCpuOnly(dir);
        if (!ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_CPU)) throw std::runtime_error("cpu missing");
        llama_backend_init();
        initialized = true;
    }
} api;

struct Engine {
    llama_model* model{};
    llama_context* ctx{};
    llama_batch_ext* batch{};
    const llama_vocab* vocab{};
    bool htp{};
    std::string path;

    void clear() noexcept {
        try { if (batch) api.llama_batch_ext_free(batch); } catch (...) {}
        try { if (ctx) api.llama_free(ctx); } catch (...) {}
        try { if (model) api.llama_model_free(model); } catch (...) {}
        *this = {};
    }

    const float* decode(const llama_token* tokens, int n, int offset) {
        if (stopped) return nullptr;
        api.llama_batch_ext_clear(batch);
        for (int i = 0; i < n; ++i) {
            const llama_pos pos = offset + i;
            const auto idx = api.llama_batch_ext_add_token(batch, 0, tokens[i]);
            if (idx < 0 || !api.llama_batch_ext_set_pos(batch, idx, &pos)) return nullptr;
        }
        if (!api.llama_batch_ext_set_output_logits(batch, n - 1, true) ||
            api.llama_process(ctx, LLAMA_PROCESS_TYPE_DECODE, batch) != 0) return nullptr;
        return stopped ? nullptr : api.llama_get_logits_ith(ctx, -1);
    }

    bool warm(const std::string& file, ggml_backend_dev_t device) {
        ggml_backend_dev_t devices[] = {device, nullptr};
        auto mp = api.llama_model_default_params();
        mp.devices = devices;
        mp.n_gpu_layers = device ? 99 : 0;
        mp.progress_callback = [](float, void*) { return !stopped.load(); };
        model = api.llama_model_load_from_file(file.c_str(), mp);
        if (!model || stopped) return false;
        auto cp = api.llama_context_default_params();
        cp.n_ctx = contextSize;
        cp.n_batch = batchSize;
        cp.n_threads = cp.n_threads_batch = 4;
        cp.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_ENABLED;
        cp.no_perf = false;
        cp.offload_kqv = cp.op_offload = device != nullptr;
        cp.abort_callback = [](void*) { return stopped.load(); };
        ctx = api.llama_init_from_model(model, cp);
        if (!ctx || stopped) return false;
        batch = api.llama_batch_ext_init(ctx);
        vocab = api.llama_model_get_vocab(model);
        llama_token tokens[16];
        if (!batch || !vocab || !api.llama_get_memory(ctx)) return false;
        const int n = api.llama_tokenize(vocab, "test", 4, tokens, 16, true, true);
        if (n < 1 || !decode(tokens, n, 0) || stopped) return false;
        htp = device != nullptr;
        return true;
    }

    bool load(const std::string& file, bool useAuto) {
        // The client pins CPU after an AUTO warmup fallback. Reuse that context.
        if (ctx && path == file && htp == useAuto) return true;
        clear();
        const auto device = useAuto ? api.ggml_backend_dev_by_name("HTP0") : nullptr;
        bool ready = false;
        if (device) {
            // Device discovery can succeed before the DSP session opens.
            try { ready = warm(file, device); }
            catch (...) { ready = false; }
        }
        if (!ready) {
            clear();
            if (stopped || !api.ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_CPU) ||
                !warm(file, nullptr)) {
                clear();
                return false;
            }
        }
        path = file;
        return true;
    }

    void generate(const std::string& prompt, int maxTokens, Result& out) {
        const auto start = Clock::now();
        const auto memory = api.llama_get_memory(ctx);
        if (!memory) { out.error = "memory"; return; }
        api.llama_memory_clear(memory, true);
        std::vector<llama_token> tokens(contextSize);
        const int n = api.llama_tokenize(vocab, prompt.data(), static_cast<int>(prompt.size()),
                                         tokens.data(), contextSize, true, true);
        // Leave enough room for a reply. Kotlin retries with less history.
        if (n < 1 || n > contextSize - 256) { out.error = "input"; return; }
        out.promptTokens = n;
        const float* logits = nullptr;
        for (int i = 0; i < n; i += prefillChunk) {
            if (stopped) return;
            logits = decode(tokens.data() + i, std::min(prefillChunk, n - i), i);
            if (stopped) return;
            if (!logits) { out.error = "prefill"; return; }
        }
        out.prefillMs = elapsed(start);
        const auto decoding = Clock::now();
        const int count = api.llama_vocab_n_tokens(vocab);
        const int limit = std::min(maxTokens, contextSize - n);
        auto& text = out.text;
        while (!stopped && out.generatedTokens < limit) {
            const auto token = static_cast<llama_token>(std::max_element(logits, logits + count) - logits);
            if (api.llama_vocab_is_eog(vocab, token)) break;
            if (api.llama_vocab_is_control(vocab, token)) {
                const auto* name = api.llama_vocab_get_text(vocab, token);
                if (name && std::string_view(name).starts_with("<|plamo:")) break;
            }
            char piece[4096];
            const int len = api.llama_token_to_piece(vocab, token, piece, sizeof(piece), 0, true);
            if (len < 0) { out.error = "token"; break; }
            text.append(piece, len);
            const auto end = text.find("<|plamo:");
            if (end != std::string::npos) { text.resize(end); break; }
            ++out.generatedTokens;
            if (out.generatedTokens == limit) {
                out.error = "truncated";
                break;
            }
            logits = decode(&token, 1, n + out.generatedTokens - 1);
            // Like prefill, an interrupted decode returns null. Keep the warm
            // model and context; the next prompt clears the KV cache.
            if (stopped) break;
            if (!logits) { out.error = "decode"; break; }
        }
        out.decodeMs = elapsed(decoding);
    }
} engine;
} // namespace

Result run(const std::string& dir, const std::string& file, bool automatic, const std::string& prompt, int maxTokens) {
    std::lock_guard lock(serial);
    Result out;
    const auto start = Clock::now();
    try {
        if (!stopped) api.load(dir, automatic);
        if (!stopped && !engine.load(file, automatic)) out.error = "load";
        else if (!stopped) {
            out.loadMs = elapsed(start);
            out.backend = engine.htp ? "Hexagon HTP NPU" : "ARM64 CPU";
            if (!prompt.empty() && !stopped) engine.generate(prompt, maxTokens, out);
        }
    } catch (...) {
        out.error = "native";
    }
    // The session owner retries runtime failures once on CPU, even after a
    // process death. Input overflow instead retries with shorter history.
    if (!out.error.empty() && out.error != "input" && out.error != "truncated") engine.clear();
    out.cancelled = stopped;
    if (out.cancelled) out.error.clear();
    if (out.cancelled || !out.error.empty()) out.text.clear();
    return out;
}
void resetCancellation() { stopped = false; }
void cancel() { stopped = true; }
void unload() {
    std::lock_guard lock(serial);
    engine.clear();
}
} // namespace plamo
#else
namespace plamo {
Result run(const std::string&, const std::string&, bool, const std::string&, int) {
    Result out;
    out.error = "ARM64 Android required";
    return out;
}
void resetCancellation() {}
void cancel() {}
void unload() {}
} // namespace plamo
#endif
