#include <jni.h>
#include "local_plamo.h"
#include "portable/mobile_engine.h"
#include "portable/unicode.h"
#include "portable/protocol_json.h"
#include "glossary.h"
#include "translation_plan.h"

namespace {
using namespace md;
namespace wire {
#define FIELD(name, value) inline constexpr int name = value;
#include "jni_schema.def"
#undef FIELD
}
struct ProtocolError {};
constexpr int sceneId(SceneKind scene) {
    switch (scene) {
        case SceneKind::Story: return wire::STORY;
        case SceneKind::BattleCommand: return wire::BATTLE_COMMAND;
        case SceneKind::BattleAction: return wire::BATTLE_ACTION;
        case SceneKind::MapExplore: return wire::MAP_EXPLORE;
        case SceneKind::MenuPopup: return wire::MENU_POPUP;
        case SceneKind::Transition: return wire::TRANSITION;
        case SceneKind::Unknown: return wire::UNKNOWN;
    }
    throw ProtocolError{};
}
constexpr int bandId(BattleHud::Band band) {
    using enum BattleHud::Band;
    switch (band) {
        case Title: return wire::BAND_TITLE;
        case Follow: return wire::BAND_FOLLOW;
        case Ultimate: return wire::BAND_ULTIMATE;
        case Action: return wire::BAND_ACTION;
        case Effect: return wire::BAND_EFFECT;
    }
    throw ProtocolError{};
}
constexpr void packDecision(std::span<jlong> fields, const FrameDecision& d, jint mode, jlong revision) {
    if (fields.size() != wire::LENGTH || fields[wire::HEADER] != wire::VERSION) throw ProtocolError{};
    auto box = [&](size_t offset, Rect r) {
        fields[offset + wire::X] = r.x;
        fields[offset + wire::Y] = r.y;
        fields[offset + wire::WIDTH] = r.w;
        fields[offset + wire::HEIGHT] = r.h;
    };
    fields[wire::TICKET] = jlong(d.ticket);
    fields[wire::CLEAR] = d.clear;
    box(wire::VIEWPORT, d.viewport);
    fields[wire::UI] = d.ui;
    box(wire::CROP, d.battleCrop ? d.battleCrop->region : d.ocrRegion);
    fields[wire::PILL] = d.subtitlePill;
    box(wire::SECOND_LINE, d.secondLine);
    box(wire::FIRST_LINE, d.firstLine);
    box(wire::DIALOGUE, d.dialogue);
    fields[wire::SCENE] = sceneId(d.scene);
    fields[wire::NEXT_DUE_MS] = d.nextDueMs;
    fields[wire::MODE] = mode;
    fields[wire::CROP_KIND] = d.battleCrop ? wire::CROP_BATTLE : d.ocrRegion.w ? wire::CROP_SUBTITLE : wire::CROP_NONE;
    fields[wire::BATTLE_BAND_ID] = d.battleCrop ? bandId(d.battleCrop->band) : wire::BAND_NONE;
    // Each issued crop owns a unique monotonic ticket. Its visual signature stays native.
    fields[wire::BATTLE_BAND_REVISION] = d.battleCrop ? jlong(d.ticket) : 0;
    fields[wire::HUD_CHANGED] = d.hudChanged;
    fields[wire::HUD_REVISION] = revision;
    fields[wire::CANCELLED_TICKET] = jlong(d.cancelledTicket);
}

// Same independent v4 golden vector as MobileContractTest. Exercise all box
// offsets and the full ticket width on each target ABI during compilation.
static_assert([] {
    constexpr jlong ticket = (1LL << 48) + 7;
    FrameDecision d{ticket, {3,4,500,600}, SceneKind::MenuPopup, true, true, {8,9,10,11},
                    true, {17,18,19,20}, {13,14,15,16}, {21,22,23,24}, 875};
    std::array<jlong, wire::LENGTH> fields{wire::VERSION};
    d.cancelledTicket = ticket - 1;
    packDecision(fields, d, wire::MODE_AUTO, ticket + 1);
    return fields == std::array<jlong, 34>{4, ticket, 1, 3, 4, 500, 600, 1, 8, 9, 10, 11, 1,
        13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 5, 875, 2, 1, 0, 0, 0, ticket + 1, ticket - 1};
}());

DisplayMode displayMode(jint id) {
    switch (id) {
        case wire::MODE_STORY: return DisplayMode::StorySubtitle;
        case wire::MODE_UI: return DisplayMode::InPlace;
        case wire::MODE_AUTO: return DisplayMode::AutoRoute;
        default: throw std::invalid_argument("Mode");
    }
}
struct Session {
    MobileEngine engine{MobileOptions{.deferCommit=true}};
    jint mode=wire::MODE_STORY;
    std::string glossary;
    jlong hudRevision{};
    std::string hudSnapshot;
    const char* clearReason="none";
    jlong reuseTicket{};

    void updateHud(const FrameDecision& d) {
        if (d.clear) hudSnapshot.clear();
        if (!d.hudChanged) return;
        hudSnapshot = d.snapshot().json();
        ++hudRevision;
    }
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
void raise(JNIEnv* env, const char* name) noexcept {
    if (env->ExceptionCheck()) return;
    auto type = env->FindClass(name);
    if (!env->ExceptionCheck() && type) {
        env->ThrowNew(type, "Mobile core");
        env->DeleteLocalRef(type);
    }
}
template<class T = jint, class F>
T boundary(JNIEnv* env, F fn) noexcept {
    try { return fn(); }
    catch (const Pending&) {}
    catch (const StaleCapture&) { raise(env, "dev/miltkozi/madodra/StaleTicket"); }
    catch (const TranslationFailure&) { raise(env, "dev/miltkozi/madodra/CoreProtocolError"); }
    catch (const ProtocolError&) { raise(env, "dev/miltkozi/madodra/CoreProtocolError"); }
    catch (const std::invalid_argument&) { raise(env, "dev/miltkozi/madodra/InvalidCoreInput"); }
    // md::require and the UTF-8 decoder reject caller data with runtime_error.
    catch (const std::runtime_error&) { raise(env, "dev/miltkozi/madodra/InvalidCoreInput"); }
    catch (...) { raise(env, "dev/miltkozi/madodra/CoreInternalError"); }
    return {};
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

auto indexedReplies(JNIEnv* env, jintArray indices, jobjectArray replies) {
    auto n = length(env, indices);
    require(n == length(env, replies) && n <= 8192, "Reply indices");
    auto values = strings(env, replies, MobileLimits::reply, MobileLimits::replyBatch);
    std::vector<jint> keys(n);
    if (n) env->GetIntArrayRegion(indices, 0, n, keys.data());
    check(env);
    std::vector<IndexedReply> indexed;
    for (int i = 0; i < n; ++i) indexed.push_back({size_t(keys[i]), std::move(values[i])});
    return indexed;
}

TranslateProvider externalProvider(JNIEnv* env, jbyteArray key) {
    using enum TranslateProvider;
    auto name = utf8ToStr(bytes(env, key, 32));
    for (auto p : {RemotePlamo, PfnPlamo, OpenAiCompat, AzureTranslator, GoogleTranslate, DeepL})
        if (providerKey(p) == name) return p;
    throw std::invalid_argument("Provider");
}
static_assert(wire::HTTP_SUCCESS_LIMIT == protocol::successLimit && wire::HTTP_DETAIL_LIMIT == protocol::errorLimit);
int failureId(FailureKind kind) {
    switch (kind) {
        case FailureKind::None: return 0;
        case FailureKind::Auth: return wire::HTTP_AUTH;
        case FailureKind::Quota: return wire::HTTP_QUOTA;
        case FailureKind::Endpoint: return wire::HTTP_ENDPOINT;
        case FailureKind::RateLimit: return wire::HTTP_RATE_LIMIT;
        case FailureKind::Transient: return wire::HTTP_TRANSIENT;
        case FailureKind::Protocol: return wire::HTTP_PROTOCOL;
        case FailureKind::Input: return wire::HTTP_INPUT;
    }
    throw ProtocolError{};
}
Endpoint routes(JNIEnv* env, jobjectArray paths) {
    require(length(env, paths) == 3, "Routes");
    auto values = strings(env, paths, 4096, 3 * 4096);
    Endpoint ep;
    ep.chatRoute = utf8ToStr(values[0]);
    ep.testRoute = utf8ToStr(values[1]);
    ep.modelsRoute = utf8ToStr(values[2]);
    ep.openRouter = ep.testRoute == L"/api/v1/key";
    return ep;
}
TranslationTask taskFromJson(std::string_view data) {
    auto json = protocol::readJson(data);
    const auto& dialogue = json[L"dialogue"];
    require(!json.has(L"dialogue") || dialogue.type == protocol::Json::Boolean, "Dialogue");
    TranslationTask task{strToUtf8(json[L"input"].string()), dialogue.value == L"true", {}, {}};
    auto pairs = [&](const wchar_t* key, std::vector<TextPair>& out, size_t maxPairs) {
        auto& list = json[key];
        require(!json.has(key) || list.type == protocol::Json::Array, "Pairs");
        auto count = list.items.size();
        for (size_t i = count - std::min(count, maxPairs); i < count; ++i) {
            const auto& pair = list.items[i];
            out.push_back({strToUtf8(pair[L"source"].string()), strToUtf8(pair[L"target"].string())});
        }
    };
    if (task.dialogue) pairs(L"context", task.context, MobileOptions{}.contextTurns);
    pairs(L"terms", task.terms, 65536);
    return task;
}
// V1 success carries a fixed four-line header followed by the UTF-8 body.
// Provider failures carry only a typed id, never server text or credentials.
template<class F>
jbyteArray requestWire(JNIEnv* env, F build) {
    return boundary<jbyteArray>(env, [&] {
        try {
            auto spec = build();
            require(spec.route.starts_with(L"/") && !spec.route.starts_with(L"//") &&
                spec.route.find_first_of(L"\r\n\\") == Str::npos, "Route");
            return encode(env, "0\n" + std::string(spec.method()) + "\n" + strToUtf8(spec.route) +
                "\n" + std::string(spec.contentType) + (spec.fallbackOn404 ? "\n1\n" : "\n0\n") + spec.body);
        } catch (const TranslationFailure& failure) {
            return encode(env, std::to_string(failureId(failure.kind)));
        }
    });
}

int selfTest(const std::string& glossary) {
    using namespace std::chrono_literals;
    MobileEngine engine({DisplayMode::InPlace});
    engine.loadGlossary(glossary);
    auto raw = utf8ToStr(glossary);
    auto terms = GlossaryMatcher(raw).translationTerms(raw);
    require(terms.size() == 1055, "Glossary");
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
    require(std::ranges::all_of(batch.captions, [](const auto& c) { return c.kind == BlockKind::Ui; }) &&
            batch.json().contains("\"kind\":3"), "Caption wire kind");
    using enum TranslateProvider;
    require(MobileEngine::validateEndpoint(RemotePlamo, "http://100.70.0.1").privateHost, "LAN");
    try { MobileEngine::validateEndpoint(RemotePlamo, "http://example.com"); }
    catch (const std::runtime_error&) { return int(terms.size()); }
    throw std::runtime_error("Public HTTP");
}
}

#define NATIVE(type, name) extern "C" JNIEXPORT type JNICALL Java_dev_miltkozi_madodra_MobileCore_##name

NATIVE(jlong, nativeCreateV4)(JNIEnv* env, jobject, jint version, jint count) {
    return boundary<jlong>(env, [&] {
        if (version != wire::VERSION || count != wire::LENGTH) throw ProtocolError{};
        return reinterpret_cast<jlong>(std::make_unique<Session>().release());
    });
}
NATIVE(void, nativeDestroy)(JNIEnv*, jobject, jlong h) {
    delete reinterpret_cast<Session*>(h);
}
NATIVE(void, nativeLoadGlossary)(JNIEnv* env, jobject, jlong h, jbyteArray data) {
    boundary(env, [&] {
        auto& s = session(h);
        auto text = bytes(env, data, MobileLimits::glossary);
        s.engine.loadGlossary(text);
        s.hudSnapshot.clear();
        s.glossary = std::move(text);
        return 0;
    });
}
NATIVE(void, nativeSetViewport)(JNIEnv* env, jobject, jlong h, jint mode,
                               jint l, jint t, jint r, jint b, jdouble aspect,
                               jint maskX, jint maskY, jint maskW, jint maskH) {
    boundary(env, [&] {
        auto& s = session(h);
        s.engine.configure({displayMode(mode), {l, t, r, b}, aspect, 4, {maskX, maskY, maskW, maskH}, true});
        s.mode = mode;
        s.hudSnapshot.clear();
        return 0;
    });
}
NATIVE(void, nativeIngestFrameRgbaV4)(JNIEnv* env, jobject, jlong h, jobject buffer, jint w, jint height,
                                     jint stride, jint pixel, jboolean ocrAvailable, jlongArray result) {
    boundary(env, [&] {
        if (length(env, result) != wire::LENGTH) throw ProtocolError{};
        std::array<jlong, wire::LENGTH> fields{};
        env->GetLongArrayRegion(result, wire::HEADER, 1, fields.data() + wire::HEADER);
        check(env);
        if (fields[wire::HEADER] != wire::VERSION) throw ProtocolError{};
        require(buffer && stride > 0 && pixel >= 4, "Plane");
        auto size = env->GetDirectBufferCapacity(buffer);
        check(env);
        auto ptr = static_cast<const uint8_t*>(env->GetDirectBufferAddress(buffer));
        check(env);
        require(ptr && size > 0, "Direct buffer required");
        // FrameView::copy checks row padding and the final accessible byte before reading.
        auto& s = session(h);
        auto d = s.engine.ingestFrame({{ptr, size_t(size)}, w, height, size_t(stride), size_t(pixel)},
                                               Clock::now(), ocrAvailable == JNI_TRUE);
        s.reuseTicket=d.reuseUi?jlong(d.ticket):0;
        s.clearReason=d.clear?d.clearReason:"none";
        s.updateHud(d);
        packDecision(fields, d, s.mode, s.hudRevision);
        env->SetLongArrayRegion(result, 0, wire::LENGTH, fields.data());
        check(env);
        return 0;
    });
}
NATIVE(jboolean, nativeReuseUi)(JNIEnv* env, jobject, jlong h, jlong ticket) {
    return boundary<jboolean>(env, [&] { return jboolean(ticket && session(h).reuseTicket == ticket); });
}
NATIVE(void, nativeDeferOcr)(JNIEnv* env, jobject, jlong h, jlong id, jlong delayMs) {
    boundary(env, [&] { session(h).engine.deferOcr(id, delayMs); return 0; });
}

NATIVE(void, nativeSetBattleRetry)(JNIEnv* env, jobject, jlong h, jlong id, jlong delayMs, jboolean attempted) {
    boundary(env, [&] { session(h).engine.setUiRetry(id, delayMs, attempted == JNI_TRUE); return 0; });
}

NATIVE(void, nativeSetUiRetry)(JNIEnv* env, jobject, jlong h, jlong id, jlong delayMs) {
    boundary(env, [&] { session(h).engine.setUiRetry(id, delayMs); return 0; });
}
NATIVE(jstring, nativeClearReason)(JNIEnv* env, jobject, jlong h) {
    return boundary<jstring>(env, [&] { return env->NewStringUTF(session(h).clearReason); });
}
NATIVE(jbyteArray, nativeReadBattleSnapshot)(JNIEnv* env, jobject, jlong h, jlong expected) {
    return boundary<jbyteArray>(env, [&] {
        const auto& s = session(h);
        if (s.hudSnapshot.empty() || s.hudRevision != expected) throw StaleCapture("Stale HUD");
        return encode(env, s.hudSnapshot);
    });
}
NATIVE(jbyteArray, nativeSubmitOcr)(JNIEnv* env, jobject, jlong h, jlong ticket,
                                   jobjectArray ocrLabels, jfloatArray geometry) {
    return boundary<jbyteArray>(env, [&] {
        auto n = length(env, ocrLabels);
        require(n <= 4096 && length(env, geometry) == n * wire::BOX_SIZE, "Geometry");
        auto text = strings(env, ocrLabels, MobileLimits::ocrBox, MobileLimits::ocrBatch);
        std::vector<float> coords(n * wire::BOX_SIZE);
        if (n) env->GetFloatArrayRegion(geometry, 0, n * wire::BOX_SIZE, coords.data());
        check(env);
        std::vector<MobileBox> boxes;
        for (int i = 0; i < n; ++i) {
            auto p = coords.data() + i * wire::BOX_SIZE;
            for (int k = 0; k < wire::BOX_SIZE; ++k) require(std::isfinite(p[k]), "Geometry");
            boxes.push_back({std::move(text[i]), {p[wire::X], p[wire::Y], p[wire::WIDTH], p[wire::HEIGHT]},
                             p[wire::CONFIDENCE]});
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
NATIVE(jbyteArray, nativeCompleteUi)(JNIEnv* env, jobject, jlong h, jlong id, jintArray indices,
                                     jobjectArray replies, jint status) {
    return boundary<jbyteArray>(env, [&] {
        require(status == wire::COMPLETE || status == wire::PARTIAL, "Reply status");
        auto indexed = indexedReplies(env, indices, replies);
        auto finalStatus = status == wire::COMPLETE ? UiStatus::Complete : UiStatus::Partial;
        return encode(env, session(h).engine.completeUi(id, indexed, finalStatus).json());
    });
}
NATIVE(void, nativeCacheCancelledUi)(JNIEnv* env, jobject, jlong h, jlong id, jintArray indices,
                                     jobjectArray replies) {
    boundary(env, [&] {
        session(h).engine.cacheCancelledUi(id, indexedReplies(env, indices, replies));
        return 0;
    });
}
NATIVE(void, nativeCommit)(JNIEnv* env, jobject, jlong h, jlong id) {
    boundary(env, [&] { session(h).engine.commit(id); return 0; });
}
NATIVE(void, nativeResetCapture)(JNIEnv* env, jobject, jlong h) {
    boundary(env, [&] {
        auto& s = session(h);
        s.engine.resetCapture();
        s.hudSnapshot.clear();
        return 0;
    });
}
NATIVE(jbyteArray, nativeValidateEndpoint)(JNIEnv* env, jobject, jbyteArray key, jbyteArray url, jbyteArray region) {
    return boundary<jbyteArray>(env, [&] {
        auto provider = externalProvider(env, key);
        auto ep = MobileEngine::validateEndpoint(provider, bytes(env, url, 2048), bytes(env, region, 32));
        return encode(env, strToUtf8(ep.origin + L"\n" + ep.chatRoute + L"\n" + ep.testRoute) +
            (requiresKey(provider, ep) ? "\n1\n" : "\n0\n") + strToUtf8(ep.modelsRoute));
    });
}
NATIVE(void, nativeReset)(JNIEnv* env, jobject, jlong h, jlong id) {
    boundary(env, [&] {
        if (id) session(h).engine.cancel(id);
        else {
            session(h).engine.resetHistory();
            session(h).hudSnapshot.clear();
        }
        return 0;
    });
}
NATIVE(void, nativeClearCache)(JNIEnv* env, jobject, jlong h) {
    boundary(env, [&] {
        auto& s = session(h);
        s.engine.loadGlossary(s.glossary);
        s.hudSnapshot.clear();
        return 0;
    });
}
NATIVE(jint, nativeSelfTest)(JNIEnv* env, jobject, jbyteArray data) {
    return boundary(env, [&] { return selfTest(bytes(env, data, MobileLimits::glossary)); });
}

// No engine handle or capture lock. Parallel OkHttp workers use owned job snapshots.
NATIVE(jbyteArray, nativeTranslationV1)(JNIEnv* env, jclass, jbyteArray key, jobjectArray paths,
                                       jbyteArray model, jbyteArray task) {
    return requestWire(env, [&] {
        auto provider = externalProvider(env, key);
        auto ep = routes(env, paths);
        auto name = utf8ToStr(bytes(env, model, 4096));
        return protocol::translation(provider, ep, name, taskFromJson(bytes(env, task, 4 * 1024 * 1024)));
    });
}
NATIVE(jbyteArray, nativeProbeV1)(JNIEnv* env, jclass, jbyteArray key, jobjectArray paths,
                                 jbyteArray model, jboolean fallback) {
    return requestWire(env, [&] {
        auto provider = externalProvider(env, key);
        auto ep = routes(env, paths);
        return protocol::probe(provider, ep, utf8ToStr(bytes(env, model, 4096)), fallback == JNI_TRUE);
    });
}
NATIVE(jbyteArray, nativeParseV1)(JNIEnv* env, jclass, jbyteArray key, jobjectArray paths,
                                 jbyteArray body, jboolean probe, jboolean fallback) {
    return boundary<jbyteArray>(env, [&] {
        auto provider = externalProvider(env, key);
        auto ep = routes(env, paths);
        auto data = bytes(env, body, protocol::successLimit);
        if (probe == JNI_TRUE) {
            protocol::parseProbe(provider, ep, {}, data, fallback == JNI_TRUE);
            return encode(env, {});
        }
        return encode(env, strToUtf8(protocol::parse(provider, data).text));
    });
}
NATIVE(jboolean, nativeUsesDetailV1)(JNIEnv* env, jclass, jbyteArray key, jint status) {
    return boundary<jboolean>(env, [&] {
        return jboolean(protocol::usesErrorDetail(externalProvider(env, key), status));
    });
}
NATIVE(jint, nativeClassifyV1)(JNIEnv* env, jclass, jbyteArray key, jint status, jbyteArray detail) {
    return boundary(env, [&] {
        auto provider = externalProvider(env, key);
        std::string data;
        if (size_t(length(env, detail)) <= protocol::errorLimit) data = bytes(env, detail, protocol::errorLimit);
        return failureId(protocol::classify(provider, status, data));
    });
}

#define PLAMO(type, name) extern "C" JNIEXPORT type JNICALL Java_dev_miltkozi_madodra_OnDevicePlamoNative_##name
PLAMO(jobject, run)(JNIEnv* env, jclass, jbyteArray dir, jbyteArray model, jboolean automatic, jbyteArray prompt,
                    jint maxTokens) {
    return boundary<jobject>(env, [&] {
        require(maxTokens > 0 && maxTokens <= 512, "Invalid token limit");
        auto result = plamo::run(bytes(env, dir, 4096), bytes(env, model, 4096),
                                 automatic == JNI_TRUE, bytes(env, prompt, 4 * 1024 * 1024), maxTokens);
        auto type = env->FindClass("dev/miltkozi/madodra/PlamoResult");
        check(env);
        auto ctor = env->GetMethodID(type, "<init>", "([BLjava/lang/String;JJJIIZLjava/lang/String;)V");
        check(env);
        auto text = encode(env, result.text); // Standard UTF-8, including supplementary characters.
        auto backend = env->NewStringUTF(result.backend.c_str());
        check(env);
        auto error = env->NewStringUTF(result.error.c_str());
        check(env);
        return env->NewObject(type, ctor, text, backend, jlong(result.loadMs), jlong(result.prefillMs),
            jlong(result.decodeMs), jint(result.promptTokens), jint(result.generatedTokens),
            jboolean(result.cancelled), error);
    });
}
PLAMO(void, resetCancellation)(JNIEnv*, jclass) { plamo::resetCancellation(); }
PLAMO(void, cancel)(JNIEnv*, jclass) { plamo::cancel(); }
PLAMO(void, unload)(JNIEnv* env, jclass) {
    boundary(env, [] { plamo::unload(); return 0; });
}
