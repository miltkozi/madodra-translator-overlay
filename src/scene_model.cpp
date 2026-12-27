#include "scene_router.h"
#include "third_party/ort/onnxruntime_c_api.h"
#include <bit>
#include <sstream>

namespace md {
// CPU EP, one thread. Keep buffers and OrtValues alive for the entire session.
// The overlay and its GPU OCR runtime need no new import or ABI dependency.
struct SceneRouter::Model {
    HMODULE dll{};
    const OrtApi* api{};
    OrtEnv* env{};
    OrtSessionOptions* options{};
    OrtSession* session{};
    OrtMemoryInfo* memory{};
    OrtValue *input{}, *output{};
    int width = 224, height = 128;
    std::vector<float> rgb;
    std::array<float, 6> logits{};

    ~Model() {
        if (output) api->ReleaseValue(output);
        if (input) api->ReleaseValue(input);
        if (memory) api->ReleaseMemoryInfo(memory);
        if (session) api->ReleaseSession(session);
        if (options) api->ReleaseSessionOptions(options);
        if (env) api->ReleaseEnv(env);
        if (dll) FreeLibrary(dll);
    }

    void check(OrtStatus* status) const {
        if (status) {
            api->ReleaseStatus(status);
            throw std::runtime_error("Invalid scene model");
        }
    }

    void validateTensor(bool isInput) {
        size_t count = 0;
        check((isInput ? api->SessionGetInputCount : api->SessionGetOutputCount)(session, &count));
        require(count == 1, "Expected one scene input and one output");
        OrtAllocator* allocator{};
        check(api->GetAllocatorWithDefaultOptions(&allocator));
        char* name{};
        check((isInput ? api->SessionGetInputName : api->SessionGetOutputName)(session, 0, allocator, &name));
        bool valid = name && std::string_view(name) == (isInput ? "input" : "logits");
        allocator->Free(allocator, name);
        require(valid, "Unexpected scene tensor name");
        OrtTypeInfo* raw{};
        check((isInput ? api->SessionGetInputTypeInfo : api->SessionGetOutputTypeInfo)(session, 0, &raw));
        std::unique_ptr<OrtTypeInfo, decltype(api->ReleaseTypeInfo)> type(raw, api->ReleaseTypeInfo);
        const OrtTensorTypeAndShapeInfo* tensor{};
        check(api->CastTypeInfoToTensorInfo(type.get(), &tensor));
        require(tensor != nullptr, "Expected a tensor input");
        ONNXTensorElementDataType element{};
        size_t rank = 0;
        check(api->GetTensorElementType(tensor, &element));
        check(api->GetDimensionsCount(tensor, &rank));
        if (!isInput) {
            require(element == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT && rank == 2, "Expected float logits");
            int64_t dims[2]{};
            check(api->GetDimensions(tensor, dims, 2));
            require(dims[0] == 1 && dims[1] == 6, "Expected [1,6] logits");
            return;
        }
        require(element == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT && rank == 4, "Expected float NCHW");
        int64_t shape[4]{};
        check(api->GetDimensions(tensor, shape, 4));
        require((shape[0] == 1 || shape[0] == -1) && (shape[1] == 3 || shape[1] == -1), "Expected one RGB frame");
        auto dimension = [](int64_t n, int fallback) {
            if (n == -1) return fallback;
            require(n > 0 && n <= 4096, "Invalid scene input size");
            return static_cast<int>(n);
        };
        height = dimension(shape[2], 128);
        width = dimension(shape[3], 224);
        rgb.resize(size_t(width) * height * 3);
    }

    void init(const Path& dir) {
        auto order = readFile(dir / L"scene_labels.txt");
        std::replace(order.begin(), order.end(), L',', L' ');
        std::wistringstream fields(order);
        Str word;
        for (auto name :
             {L"story", L"battle_command", L"battle_action", L"map_explore", L"menu_popup", L"transition"})
            require((fields >> word) && word == name, "Unexpected scene labels");
        require(!(fields >> word), "Too many scene labels");
        dll = LoadLibraryExW((root / L"ocr_gpu/onnxruntime.dll").c_str(), nullptr,
                             LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        require(dll != nullptr, "Missing ONNX Runtime");
        auto get = std::bit_cast<decltype(&OrtGetApiBase)>(GetProcAddress(dll, "OrtGetApiBase"));
        auto base = get ? get() : nullptr;
        require(base && base->GetApi, "Missing ORT API base");
        api = base->GetApi(ORT_API_VERSION);
        require(api != nullptr, "Unsupported ONNX Runtime");
        check(api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "madodra-scene", &env));
        check(api->CreateSessionOptions(&options));
        check(api->SetIntraOpNumThreads(options, 1));
        check(api->SetInterOpNumThreads(options, 1));
        check(api->SetSessionGraphOptimizationLevel(options, ORT_ENABLE_ALL));
        check(api->CreateSession(env, (dir / L"scene_cls.onnx").c_str(), options, &session));
        check(api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memory));
        validateTensor(true);
        validateTensor(false);
        const int64_t inShape[]{1, 3, height, width}, outShape[]{1, 6};
        check(api->CreateTensorWithDataAsOrtValue(memory, rgb.data(), rgb.size() * sizeof(float), inShape, 4,
                                                  ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &input));
        check(api->CreateTensorWithDataAsOrtValue(memory, logits.data(), sizeof(logits), outShape, 2,
                                                  ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &output));
    }

    Prediction predict(const Frame& f, Rect view) {
        auto pixels = f.pixels();
        const int plane = width * height;
        for (int y = 0; y < height; ++y) {
            auto row = pixels.data() + size_t(view.y + (2 * y + 1) * view.h / (height * 2)) * f.w + view.x;
            for (int x = 0; x < width; ++x) {
                auto p = row[(2 * x + 1) * view.w / (width * 2)];
                int i = y * width + x;
                rgb[i] = float(p >> 16 & 255) / 255.f;
                rgb[plane + i] = float(p >> 8 & 255) / 255.f;
                rgb[2 * plane + i] = float(p & 255) / 255.f;
            }
        }
        const char *in = "input", *out = "logits";
        check(api->Run(session, nullptr, &in, &input, 1, &out, 1, &output));
        require(std::ranges::all_of(logits, [](float x) { return std::isfinite(x); }), "Non-finite scene logits");
        auto best = std::ranges::max_element(logits);
        float total = 0;
        for (float value : logits) total += std::exp(value - *best);
        require(std::isfinite(total) && total >= 1, "Invalid scene logits");
        Prediction p{SceneKind(best - logits.begin()), 1.f / total};
        for (size_t i = 0; i < logits.size(); ++i) p.probabilities[i] = std::exp(logits[i] - *best) / total;
        return p;
    }
};

SceneRouter::SceneRouter() = default;
SceneRouter::~SceneRouter() = default;

std::pair<int, int> SceneRouter::inputSize() const {
    return model ? std::pair{model->width, model->height} : std::pair{0, 0};
}

void SceneRouter::fallback() {
    model.reset();
    reset();
    diagnostic = L"Scene HUD fallback: " + errorText().substr(0, 140);
    OutputDebugStringW(diagnostic.c_str());
}

bool SceneRouter::open(const Path& dir) {
    reset();
    model.reset();
    diagnostic.clear();
    try {
        require(fs::exists(dir / L"scene_cls.onnx") && fs::exists(dir / L"scene_labels.txt"),
                "Model or labels absent");
        auto pending = std::make_unique<Model>();
        pending->init(fs::absolute(dir));
        model = std::move(pending);
        return true;
    } catch (...) {
        fallback();
        return false;
    }
}

std::optional<Prediction> SceneRouter::infer(const Frame& f, Rect view) {
    if (model) {
        try {
            return model->predict(f, view);
        } catch (...) {
            fallback();
        }
    }
    return {};
}

SceneKind SceneRouter::classify(const Frame& f, Rect view) {
    auto hud = anchors(f, view);
    return combine(hud, hud == SceneKind::Unknown ? infer(f, view) : std::nullopt);
}
}
