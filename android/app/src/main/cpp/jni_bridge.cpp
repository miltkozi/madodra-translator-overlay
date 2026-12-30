#include <jni.h>
#include "portable/mobile_engine.h"
#include "portable/unicode.h"
#include "glossary.h"

namespace {
using namespace md;
struct Session {
    MobileEngine engine;
    std::string glossary;
};
Session& session(jlong handle) {
    require(handle != 0, "Closed");
    return *reinterpret_cast<Session*>(handle);
}

struct Pending {};
void check(JNIEnv* env) {
    if (env->ExceptionCheck()) throw Pending{};
}
struct LocalRef {
    JNIEnv* env;
    jobject value;
    ~LocalRef() { if (value) env->DeleteLocalRef(value); }
};
template<class T = jint, class F>
T boundary(JNIEnv* env, F fn) noexcept {
    try { return fn(); }
    catch (const Pending&) { return {}; }
    catch (...) {
        if (!env->ExceptionCheck()) {
            auto type = env->FindClass("java/lang/IllegalArgumentException");
            if (!env->ExceptionCheck() && type) {
                env->ThrowNew(type, "Mobile core rejected input or stale ticket");
                env->DeleteLocalRef(type);
            }
        }
        return {};
    }
}
jsize length(JNIEnv* env, jarray a) {
    require(a != nullptr, "Missing array");
    auto n = env->GetArrayLength(a);
    check(env);
    return n;
}
std::string bytes(JNIEnv* env, jbyteArray a, size_t limit) {
    auto n = length(env, a);
    require(size_t(n) <= limit, "Input too large");
    std::string out(n, '\0');
    if (n) env->GetByteArrayRegion(a, 0, n, reinterpret_cast<jbyte*>(out.data()));
    check(env);
    return out;
}
jbyteArray encode(JNIEnv* env, const std::string& value) {
    require(value.size() <= INT32_MAX, "Output too large");
    auto a = env->NewByteArray(jsize(value.size()));
    check(env);
    require(a != nullptr, "Allocation failed");
    env->SetByteArrayRegion(a, 0, jsize(value.size()), reinterpret_cast<const jbyte*>(value.data()));
    check(env);
    return a;
}
auto strings(JNIEnv* env, jobjectArray values, size_t limit, size_t total) {
    auto count = length(env, values);
    require(count <= 8192, "Too many strings");
    std::vector<std::string> out;
    out.reserve(count);
    for (int i = 0; i < count; ++i) {
        LocalRef item{env, env->GetObjectArrayElement(values, i)};
        check(env);
        out.push_back(bytes(env, static_cast<jbyteArray>(item.value), std::min(limit, total)));
        total -= out.back().size();
    }
    return out;
}

int selfTest(const std::string& glossary) {
    using namespace std::chrono_literals;
    MobileEngine engine({DisplayMode::InPlace});
    engine.loadGlossary(glossary);
    auto raw = utf8ToStr(glossary);
    auto terms = GlossaryMatcher(raw).translationTerms(raw);
    require(terms.size() == 870, "Glossary");
    std::vector<uint8_t> pixels(960 * 540 * 4, 64);
    for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
    FrameView frame{pixels, 960, 540, 3840};
    auto t = Clock::now();
    engine.ingestFrame(frame, t);
    auto id = engine.ingestFrame(frame, t + 200ms).ticket;
    const MobileBox rows[] = {
        {"まほう", {325, 157, 60, 10}}, {"魔法少女", {300, 170, 150, 26}},
        {"条件パーティ12345", {550, 420, 185, 18}}
    };
    auto batch = engine.ingestOcr(id, rows);
    if (!batch.requests.empty())
        batch = engine.complete(id, std::vector<std::string>(batch.requests.size(), "마법소녀"));
    auto has = [&](std::string_view s) {
        return std::ranges::any_of(batch.captions, [&](const auto& c) { return c.text.source == s; });
    };
    require(batch.captions.size() == 3 && has("条件") && has("パーティ") && has("魔法少女") &&
        std::ranges::any_of(batch.captions, [](const auto& c) { return c.ruby.size() == 1; }), "UI");
    using enum TranslateProvider;
    require(MobileEngine::validateEndpoint(RemotePlamo, "http://100.70.0.1").privateHost, "LAN");
    try { MobileEngine::validateEndpoint(RemotePlamo, "http://example.com"); }
    catch (const std::runtime_error&) { return int(terms.size()); }
    throw std::runtime_error("Public HTTP");
}
}

#define NATIVE(type, name) extern "C" JNIEXPORT type JNICALL Java_dev_miltkozi_madodra_MobileCore_##name

NATIVE(jlong, nativeCreate)(JNIEnv* env, jobject) {
    return boundary<jlong>(env, [] { return reinterpret_cast<jlong>(std::make_unique<Session>().release()); });
}
NATIVE(void, nativeDestroy)(JNIEnv*, jobject, jlong h) {
    delete reinterpret_cast<Session*>(h);
}
NATIVE(void, nativeLoadGlossary)(JNIEnv* env, jobject, jlong h, jbyteArray data) {
    boundary(env, [&] {
        auto& s = session(h);
        auto text = bytes(env, data, MobileLimits::glossary);
        s.engine.loadGlossary(text);
        s.glossary = std::move(text);
        return 0;
    });
}
NATIVE(void, nativeSetViewport)(JNIEnv* env, jobject, jlong h, jint mode,
                               jint l, jint t, jint r, jint b, jdouble aspect,
                               jint maskX, jint maskY, jint maskW, jint maskH) {
    boundary(env, [&] {
        constexpr DisplayMode modes[]{DisplayMode::StorySubtitle, DisplayMode::InPlace, DisplayMode::AutoRoute};
        require(mode >= 0 && size_t(mode) < std::size(modes), "Invalid routing mode");
        session(h).engine.configure({modes[mode], {l, t, r, b}, aspect, 4, {maskX, maskY, maskW, maskH}});
        return 0;
    });
}
NATIVE(jlongArray, nativeIngestFrameRgba)(JNIEnv* env, jobject, jlong h, jobject buffer,
                                         jint w, jint height, jint stride, jint pixel, jboolean ocrAvailable) {
    return boundary<jlongArray>(env, [&] {
        require(buffer && stride > 0 && pixel >= 4, "Plane");
        auto size = env->GetDirectBufferCapacity(buffer);
        check(env);
        auto ptr = static_cast<const uint8_t*>(env->GetDirectBufferAddress(buffer));
        check(env);
        require(ptr && size > 0, "Direct buffer required");
        // FrameView::copy checks row padding and the final accessible byte before reading.
        auto d = session(h).engine.ingestFrame({{ptr, size_t(size)}, w, height, size_t(stride), size_t(pixel)},
                                               Clock::now(), ocrAvailable == JNI_TRUE);
        auto v = d.viewport;
        auto r = d.ocrRegion;
        auto line = d.secondLine;
        auto first = d.firstLine;
        auto band = d.dialogue;
        jlong fields[]{jlong(d.ticket), d.clear, v.x, v.y, v.w, v.h, d.ui, r.x, r.y, r.w, r.h, d.subtitlePill,
                       line.x, line.y, line.w, line.h, first.x, first.y, first.w, first.h,
                       band.x, band.y, band.w, band.h};
        constexpr auto count = jsize(std::size(fields));
        auto result = env->NewLongArray(count);
        check(env);
        require(result != nullptr, "Allocation failed");
        env->SetLongArrayRegion(result, 0, count, fields);
        check(env);
        return result;
    });
}
NATIVE(jbyteArray, nativeSubmitOcr)(JNIEnv* env, jobject, jlong h, jlong ticket,
                                   jobjectArray labels, jfloatArray geometry) {
    return boundary<jbyteArray>(env, [&] {
        auto n = length(env, labels);
        require(n <= 4096 && length(env, geometry) == n * 5, "Geometry");
        auto text = strings(env, labels, MobileLimits::ocrBox, MobileLimits::ocrBatch);
        std::vector<float> coords(n * 5);
        if (n) env->GetFloatArrayRegion(geometry, 0, n * 5, coords.data());
        check(env);
        std::vector<MobileBox> boxes;
        for (int i = 0; i < n; ++i) {
            auto p = coords.data() + i * 5;
            boxes.push_back({std::move(text[i]), {p[0], p[1], p[2], p[3]}, p[4]});
        }
        return encode(env, session(h).engine.ingestOcr(ticket, boxes).json());
    });
}
NATIVE(jbyteArray, nativeSubmitTranslations)(JNIEnv* env, jobject, jlong h, jlong id, jobjectArray replies) {
    return boundary<jbyteArray>(env, [&] {
        auto values = strings(env, replies, MobileLimits::reply, MobileLimits::replyBatch);
        return encode(env, session(h).engine.complete(id, values).json());
    });
}
NATIVE(jbyteArray, nativeValidateEndpoint)(JNIEnv* env, jobject, jbyteArray key, jbyteArray url, jbyteArray region) {
    return boundary<jbyteArray>(env, [&] {
        using enum TranslateProvider;
        auto name = utf8ToStr(bytes(env, key, 32));
        for (auto provider : {RemotePlamo, PfnPlamo, OpenAiCompat, AzureTranslator, GoogleTranslate, DeepL}) {
            if (providerKey(provider) != name) continue;
            auto ep = MobileEngine::validateEndpoint(provider, bytes(env, url, 2048), bytes(env, region, 32));
            // Native policy restricts these fields to printable ASCII without newlines.
            return encode(env, strToUtf8(ep.origin + L"\n" + ep.chatRoute + L"\n" + ep.testRoute) +
                (requiresKey(provider, ep) ? "\n1\n" : "\n0\n") + strToUtf8(ep.modelsRoute));
        }
        throw std::runtime_error("Provider");
    });
}
NATIVE(void, nativeReset)(JNIEnv* env, jobject, jlong h, jlong id) {
    boundary(env, [&] {
        if (id) session(h).engine.cancel(id);
        else session(h).engine.resetHistory();
        return 0;
    });
}
NATIVE(void, nativeClearCache)(JNIEnv* env, jobject, jlong h) {
    boundary(env, [&] {
        auto& s = session(h);
        s.engine.loadGlossary(s.glossary);
        return 0;
    });
}
NATIVE(jint, nativeSelfTest)(JNIEnv* env, jobject, jbyteArray data) {
    return boundary(env, [&] { return selfTest(bytes(env, data, MobileLimits::glossary)); });
}
