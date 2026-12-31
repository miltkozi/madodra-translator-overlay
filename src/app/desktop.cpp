#include "frame_observations.h"
#include "ocr.h"
#include "translation.h"
#include "app_controller.h"
#include "overlay_window.h"
#include "settings_window.h"
#include "setup_window.h"
#include "external_window.h"
#include "update_window.h"
#include "core/log.h"
#include "tray_pill.h"

namespace md {
INT_PTR CALLBACK glossaryDialog(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (suppressMenu(msg, wp)) return TRUE;
    if (msg == WM_INITDIALOG) {
        SetWindowLongPtrW(h,DWLP_USER,lp);
        if(lp)SetDlgItemTextW(h,203,reinterpret_cast<const wchar_t*>(lp));
        if (!diag::excludeFromCapture(h,L"glossary") || !protectEdit(GetDlgItem(h, 201)) ||
            !protectEdit(GetDlgItem(h, 202))) {
            EndDialog(h, -2);
            return TRUE;
        }
        return TRUE;
    }
    if (msg != WM_COMMAND) return FALSE;
    if ((LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) &&
        (composing(GetDlgItem(h, 201)) || composing(GetDlgItem(h, 202))))
        return TRUE;
    if (LOWORD(wp) == IDCANCEL) {
        EndDialog(h, 0);
        return TRUE;
    }
    if (LOWORD(wp) != IDOK) return FALSE;
    auto done =
        attempt([&] { return appendTerm(glossaryFile(), fieldText(GetDlgItem(h, 201)), fieldText(GetDlgItem(h, 202))); });
    if (!done || !*done)
        SetDlgItemTextW(h, 203, done ? L"이미 등록된 원문입니다." : done.error().message.c_str());
    else {
        auto tip=reinterpret_cast<const wchar_t*>(GetWindowLongPtrW(h,DWLP_USER));
        SetDlgItemTextW(h,203,(Str(L"용어 추가 완료. ")+(tip?tip:L"")).c_str());
        SetDlgItemTextW(h, 201, L"");
        SetDlgItemTextW(h, 202, L"");
    }
    return TRUE;
}

namespace {
struct Desktop {
    HINSTANCE instance{};
    AppController app;
    Config& cfg = app.cfg;
    Status info;
    TrayPill tray{cfg, info};
    SettingsWindow settings{cfg, info};
    SetupWindow setupWindow;
    ExternalWindow externalWindow;
    UpdateWindow updateWindow;
    OverlayWindow overlay;
    IdleRelease hiddenDisplay, idleEditor;
    Target game;
    HWND pill{};
    bool active = false, manual = false, modal = false, probe = false, escapeArmed = false;
    bool uiVisible = false, deferredSettings = false;

    bool focused() const { return !modal && ownsEscape(GetForegroundWindow(), game.window, pill, overlay.handle()); }

    Clock::time_point boot = Clock::now(), notified{};
    double startup = 0;

    void refresh() {
        info.busy = app.busy();
        info.online = app.online;
        info.activeServer = app.activeServer.load();
        info.count = app.count;
        info.speed = app.speed;
        info.linked = game.window != nullptr;
        info.scanning = manual || uiVisible;
        tray.refresh();
        settings.refresh();
    }

    void notice(Str s) {
        info.note = std::move(s);
        notified = Clock::now();
        refresh();
    }

    void disarm() {
        if (escapeArmed) UnregisterHotKey(pill, escape);
        escapeArmed = false;
        UnregisterHotKey(pill, enter);
        UnregisterHotKey(pill, cycleRegion);
    }

    bool arm(bool editor) {
        if (!focused()) {
            disarm();
            return !editor;
        }
        auto bind = [&](int id, int vk) { return RegisterHotKey(pill, id, MOD_NOREPEAT, vk) != FALSE; };
        if (!armKeys(editor, escapeArmed, bind, [&] { UnregisterHotKey(pill, escape); })) {
            disarm();
            notice(L"Esc 또는 Enter가 다른 프로그램에서 사용 중입니다.");
            return false;
        }
        if (editor && !bind(cycleRegion, VK_TAB)) {
            disarm();
            notice(L"Tab 키를 등록할 수 없습니다.");
            return false;
        }
        return true;
    }

    void sync(bool skipUi = false) {
        uiVisible = false;
        disarm();
        overlay.hide();
        app.update(game, active && !info.hidden && (manual || cfg.story || cfg.autoUi), manual, skipUi);
        refresh();
    }

    void track() {
        auto target = discover(cfg, game.window).value_or(Target{});
        auto front = GetForegroundWindow();
        bool next = !modal && (ownsEscape(front, target.window, pill, overlay.handle()) ||
                               (target.window && cfg.always && !overlay.editing && !manual));
        if (game != target || next != active) {
            game = target;
            active = next;
            if (!active) manual = false;
            sync();
        }
        if (!focused() && escapeArmed)
            disarm();
        else if (uiVisible && focused() && !escapeArmed && !arm(false))
            sync(true);
        if (!info.note.empty() && ms(notified) > 8000)
            notice({});
        else if (info.count != app.count || info.activeServer != app.activeServer.load() || info.online != app.online)
            refresh();
    }

    void logConfig() const noexcept {
        try {
            diag::info(L"config",L"backend={} model={} draft={} port={} autostart={} OCR={} OCRmodel={} story={} autoUI={}",
                cfg.configuredBackend()==SetupBackend::Plamo3Fast?L"plamo3-fast":L"llama.cpp-vulkan",
                cfg.installed?modelFilename(cfg.installed->model):L"launcher-default",
                cfg.installed?(cfg.installed->draft?L"0.8b":L"none"):L"launcher-default",cfg.managedPort,cfg.autostart,
                cfg.ocrBackend.starts_with(L"gpu:")?L"gpu":cfg.ocrBackend.c_str(),cfg.ocrModel,cfg.story,cfg.autoUi);
        } catch(...) {}
    }

    void persist() {
        logConfig();
        auto saved = attempt([&] { cfg.save(root / L"config.json"); });
        if (!saved) {
            diag::error(L"config",L"Save failed");
            notice(saved.error().message);
        }
    }

private:
    void showUpdater() {
        disarm();
        if(setupWindow.handle()){notice(L"설치 창을 닫은 후 업데이트를 확인하세요.");return;}
        updateWindow.show(instance);
    }

    void showExternalSettings() {
        disarm();
        if(auto shown=attempt([&]{
            externalWindow.show(instance,settings.window,cfg,[this](const Config& update){
                Config next=cfg;
                next.copyTranslation(update);
                next.save(root/L"config.json");
                cfg=std::move(next);
                manual=false;
                sync(true);
                notice(L"번역 서버 설정을 저장하고 적용했습니다.");
            });
        });!shown)notice(shown.error().message);
    }

    void showSetup() {
        if(updateWindow.handle()){notice(L"업데이트 창을 닫은 후 설치하세요.");return;}
        disarm();
        if (auto shown = attempt([&] {
            setupWindow.show(instance, settings.window, [this](InstalledServer selected) {
                applySetup(root,cfg,selected);
                logConfig();
                setConfiguredGlossary(configuredGlossaryPath(root,cfg));
                manual = false;
                sync(true);
                notice(L"설치 완료 · 다음 서버 시작부터 적용됩니다.");
            });
        }); !shown) {
            diag::error(L"setup",L"Setup window or probe failed: {}",diag::detail(shown.error().message));
            notice(shown.error().message);
        }
    }

    void windowCommand(int id) {
        switch (id) {
        case quit:
            DestroyWindow(pill);
            return;
        case options:
            disarm();
            settings.show(instance);
            track();
            return;
        case openLogs:
            if (!diag::openFolder(pill)) notice(L"로그 폴더를 열 수 없습니다.");
            return;
        case clearCache:
            app.clearCache();
            manual = false;
            sync(true);
            return;
        }
    }

    void showGlossaryDialog() {
        modal = true;
        track();
        // DialogBox disables only its owner. The modeless windows have
        // separate owners and their timers can still run in the modal loop.
        std::array windows{settings.window,setupWindow.handle(),externalWindow.handle(),updateWindow.handle()};
        for(auto& h:windows){
            if(h && IsWindowEnabled(h))EnableWindow(h,FALSE);
            else h=nullptr;
        }
        auto result=DialogBoxParamW(instance,MAKEINTRESOURCEW(101),pill,glossaryDialog,
                                    reinterpret_cast<LPARAM>(info.glossaryNotice(cfg)));
        for(auto h:windows)if(h && IsWindow(h))EnableWindow(h,TRUE);
        modal = false;
        track();
        if (std::exchange(deferredSettings, false)) command(options);
        if (result < 0) notice(L"용어 추가 창의 캡처 제외 설정에 실패했습니다.");
    }

    void saveTerm() {
        if (composing(settings.src) || composing(settings.dst)) {
            notice(L"입력 중인 글자를 확정한 뒤 추가하세요.");
            return;
        }
        auto saved =
            attempt([&] { return appendTerm(glossaryFile(), fieldText(settings.src), fieldText(settings.dst)); });
        if (!saved || !*saved)
            notice(saved ? L"이미 등록된 원문입니다." : saved.error().message);
        else {
            SetWindowTextW(settings.src, L"");
            SetWindowTextW(settings.dst, L"");
            notice(Str(L"용어 추가 완료. ")+info.glossaryNotice(cfg));
        }
    }

    void openGlossaryFile() {
        auto file = glossaryFile();
        fs::create_directories(file.parent_path());
        Str arg = L"\"" + file.wstring() + L"\"";
        SHELLEXECUTEINFOW op{};
        op.cbSize = sizeof(op);
        op.fMask = SEE_MASK_FLAG_NO_UI;
        op.lpVerb = L"open";
        op.lpFile = L"notepad.exe";
        op.lpParameters = arg.c_str();
        op.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&op)) notice(L"용어집을 열 수 없습니다.");
    }

    void saveScreenshot() {
        if (!game.window || game.client.w <= 0 || game.client.h <= 0) {
            notice(L"연결된 게임 창이 없습니다.");
            return;
        }
        FrameAnalysis captureAnalysis;
        auto captured = captureAnalysis.capture(game.client);
        if (!captured) {
            notice(L"화면 캡처에 실패했습니다.");
            return;
        }
        auto shot = captured->clone();
        // The compositor also normalizes capture alpha if the overlay resized.
        if (!info.hidden && IsWindowVisible(overlay.handle())) compositeDisplayOver(shot);
        else for (auto& px : shot.data) px |= 0xff000000u;
        SYSTEMTIME st{};
        GetLocalTime(&st);
        wchar_t fileName[64]{};
        swprintf_s(fileName, L"Madodra_%04u%02u%02u_%02u%02u%02u_%03u.png",
                   st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        auto saved = attempt([&] {
            auto dir = root / L"screenshots";
            fs::create_directories(dir);
            shot.save(dir / fileName);
        });
        if (!saved) {
            diag::warn(L"capture", L"Screenshot save failed: {}", diag::detail(saved.error().message));
            notice(L"캡처 저장 실패: " + saved.error().message);
        } else {
            diag::info(L"capture", L"Saved screenshot ({}x{})", shot.w, shot.h);
            notice(Str(L"캡처 저장됨 · screenshots\\") + fileName);
        }
    }

    void toggleServer() {
        if (app.busy()) return;
        if (!managedEndpoint(cfg) || (app.online && !app.activeServer.load()))
            notice(L"외부 서버에 연결 중입니다. 앱에서 중지하지 않습니다.");
        else {
            app.toggleServer();
            manual = false;
            sync(true);
        }
    }

    void overlayCommand(int id) {
        switch (id) {
        case cycleRegion:
            if (!focused()) {
                disarm();
                return;
            }
            if (overlay.editing) overlay.cycle();
            return;
        case escape:
            if (!escapeArmed || !focused()) {
                disarm();
                return;
            }
            manual = false;
            sync(true);
            return;
        case enter:
            if (!focused()) {
                disarm();
                return;
            }
            if (!overlay.editing) return;
            [[fallthrough]];
        case edit:
        case scan:
            if (id != scan && overlay.editing) {
                overlay.commit(cfg);
                persist();
                sync();
                return;
            }
            if (id == scan && (manual || uiVisible)) {
                manual = false;
                sync(true);
                return;
            }
            if (!game.window) {
                notice(L"게임 창을 찾을 수 없습니다.");
                return;
            }
            if (GetForegroundWindow() == settings.window) {
                settings.hide();
                SetForegroundWindow(pill);
            }
            track();
            if (!active) {
                notice(L"게임 창을 선택한 후 다시 시도하세요.");
                return;
            }
            info.hidden = false;
            manual = id == scan;
            if (manual) {
                sync();
                return;
            }
            uiVisible = false;
            disarm();
            overlay.hide();
            app.update(game, false, false);
            if (!arm(true)) {
                sync();
                return;
            }
            idleEditor.active();hiddenDisplay.active();
            if (auto r = attempt([&] { overlay.begin(cfg, game.client); }); !r) {
                sync();
                notice(r.error().message);
            }
            return;
        }
    }

    void setObsOutput(bool enabled) {
        if (!enabled) overlay.obs.stop();
        cfg.obsOverlay = enabled && overlay.obs.start(cfg.obsPort,cfg.managedPort);
        if (enabled && !cfg.obsOverlay)
            notice(L"OBS 출력을 시작할 수 없습니다. 포트 " + std::to_wstring(cfg.obsPort) + L" 사용 여부를 확인하세요.");
    }

    void restoreDefaults() {
        Config restored;
        restored.savedEndpoint = cfg.savedEndpoint;
        restored.savedPort = cfg.savedPort;
        restored.serverSlots = cfg.serverSlots;
        restored.serverCtx = cfg.serverCtx;
        restored.installed = cfg.installed;
        restored.copyTranslation(cfg);
        restored.localOverride=cfg.localOverride;
        restored.keys = cfg.keys;
        restored.host = cfg.host;
        restored.managedPort = cfg.managedPort;
        restored.obsPort = cfg.obsPort;
        restored.cache = cfg.cache;
        restored.windowClass = cfg.windowClass;
        restored.titles = cfg.titles;
        if (!cfg.sameOcr(restored)) {
            info.ocrTier.clear();
            info.ocrStatus.clear();
        }
        cfg = restored;
        setObsOutput(false);
        info.hidden = false;
        notice(L"화면과 번역 설정을 기본값으로 복원했습니다.");
    }

    void modeCommand(int id) {
        switch (id) {
        case story:
            cfg.story = !cfg.story;
            break;
        case ocrPrev:
        case ocrNext:
        case modelPrev:
        case modelNext:
            if(id==ocrPrev || id==ocrNext)
                cfg.ocrBackend=ocrChoice(cfg.ocrBackend,id==ocrPrev?-1:1).value;
            else
                cfg.ocrModel=ocrModelChoice(cfg.ocrModel,id==modelPrev?-1:1).value;
            info.ocrTier.clear();
            info.ocrStatus.clear();
            notice(L"OCR 엔진 준비 중…");
            break;
        case visible:
            info.hidden = !info.hidden;
            break;
        case original:
            cfg.original = !cfg.original;
            break;
        case choices:
            cfg.choices = !cfg.choices;
            break;
        case episode:
            cfg.episode = !cfg.episode;
            break;
        case cinema:
            cfg.cinematic = !cfg.cinematic;
            break;
        case keep:
            cfg.always = !cfg.always;
            break;
        case autoScan:
            cfg.autoUi = !cfg.autoUi;
            break;
        case launchAuto:
            if (!managedEndpoint(cfg)) {
                notice(L"외부 주소는 자동으로 시작할 수 없습니다.");
                return;
            }
            cfg.autostart = !cfg.autostart;
            break;
        case fontPrev:
        case fontNext: {
            constexpr const wchar_t* fonts[] = {L"Pretendard", L"Noto Sans KR", L"Malgun Gothic"};
            int i = cfg.font == fonts[1] ? 1 : cfg.font == fonts[2] ? 2 : 0;
            cfg.font = fonts[(i + (id == fontNext ? 1 : 2)) % 3];
            break;
        }
        case sizeUp:
        case sizeDown:
            cfg.scale = std::clamp(std::round(cfg.scale * 20 + (id == sizeUp ? 1 : -1)) / 20, .8, 1.5);
            break;
        case opacityUp:
        case opacityDown:
            cfg.opacity = std::clamp(std::round(cfg.opacity * 20 + (id == opacityUp ? 1 : -1)) / 20, .1, 1.);
            break;
        case bgRefreshPrev:
        case bgRefreshNext:
            cfg.bgRefresh = (cfg.bgRefresh + (id == bgRefreshNext ? 1 : 2)) % 3;
            break;
        case defaults:
            restoreDefaults();
            break;
        default:
            return;
        }
        manual = false;
        persist();
        sync();
    }

    void command(int id) {
        if (modal) {
            if (id == options) deferredSettings = true;
            return;
        }
        switch (id) {
        case openUpdate: return showUpdater();
        case obsOutput:
            setObsOutput(!cfg.obsOverlay);
            persist();
            if (cfg.obsOverlay && !overlay.editing && IsWindowVisible(overlay.handle())) sync();
            else refresh();
            return;
        case openExternal: return showExternalSettings();
        case openSetup: return showSetup();
        case quit: case options: case openLogs: case clearCache:
            return windowCommand(id);
        case terms: return showGlossaryDialog();
        case addTerm: return saveTerm();
        case openTerms: return openGlossaryFile();
        case captureShot: return saveScreenshot();
        case serverToggle: return toggleServer();
        case cycleRegion: case escape: case enter: case edit: case scan:
            return overlayCommand(id);
        default: return modeCommand(id);
        }
    }

public:
    void receive() {
        Str msg;
        auto reply = app.take(msg, info.ocrTier, info.ocrStatus);
        if (!msg.empty()) notice(msg);
        refresh();
        if (!reply || reply->id != app.generation || !active || overlay.editing || info.hidden) return;
        if (reply->dismiss) {
            manual = false;
            sync(true);
            return;
        }
        if (!reply->layer || !reply->layer->w) {
            uiVisible = false;
            overlay.hide();
            disarm();
            refresh();
            return;
        }
        hiddenDisplay.active();
        auto shown = attempt([&] { overlay.show(reply->rect, *reply->layer, reply->id, reply->damage); });
        if (!shown || (reply->ui && !arm(false))) {
            if (!shown) notice(shown.error().message);
            manual = false;
            sync(true);
            return;
        }
        uiVisible = reply->ui;
        if (!reply->ui) disarm();
        refresh();
    }

    void event(UINT msg) {
        if (msg == WM_ENDSESSION || msg == WM_DESTROY) {
            disarm();
            overlay.hide();
            app.shutdown();
            return;
        }
        if (msg == ready) {
            receive();
            return;
        }
        if (msg == WM_APP + 3) {
            sync();
            notice(L"영역을 표시하지 못해 조정을 취소했습니다.");
            return;
        }
        if (probe && ms(boot) >= 3000) {
            PROCESS_MEMORY_COUNTERS_EX infoMem{};
            infoMem.cb = sizeof(infoMem);
            winrt::check_bool(GetProcessMemoryInfo(
                GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&infoMem), sizeof(infoMem)));
            JsonObject result;
            num(result, L"desktop_init_ms", startup);
            num(result, L"working_set_MiB", double(infoMem.WorkingSetSize) / 1048576);
            num(result, L"private_MiB", double(infoMem.PrivateUsage) / 1048576);
            DWORD p = 0, o = 0;
            GetWindowDisplayAffinity(pill, &p);
            GetWindowDisplayAffinity(overlay.handle(), &o);
            flag(result, L"capture_exclusion", p == WDA_EXCLUDEFROMCAPTURE && o == p);
            output(Str(result.Stringify()));
            PostMessageW(overlay.handle(), WM_CLOSE, 0, 0);
            return;
        }
        if (!probe) {
            if (cfg.obsOverlay && !overlay.obs.active()) {
                setObsOutput(false);
                notice(L"OBS 출력 연결이 중단되었습니다. 녹화 출력을 다시 켜 주세요.");
            }
            if(!modal){
                if(ms(boot)>=2500)updateWindow.startup();
                updateWindow.poll();
                if(!IsWindow(pill))return;
            }
            track();
            const auto now=Clock::now();
            if(hiddenDisplay.due(!IsWindowVisible(overlay.handle()),now))releaseDisplaySurface();
            if(idleEditor.due(!overlay.editing,now)){
                releaseCaptureSurface();
                releaseRenderScratch();
            }
        }
    }

    int run(const Str& updateToken) {
        settings.onFocus = [this] { disarm(); };
        updateWindow.checked=[this](const UpdateInfo& result){
            info.updateAvailable=result.available;
            info.latestVersion=result.latestVersion;
            refresh();
        };
        updateWindow.apply=[this]{
            disarm();overlay.hide();
            const bool restoreManaged=app.activeServer.load().has_value();
            app.shutdown();
            try{launchUpdater(root);}
            catch(...){app.startThread(pill,probe,restoreManaged);sync();throw;}
            DestroyWindow(pill);
        };
        tray.command = settings.command = [this](int id) { command(id); };
        tray.notice = [this](Str s) { notice(std::move(s)); };
        tray.event = [this](UINT msg) { event(msg); };
        logConfig();
        tray.create(instance, probe);
        pill = tray.handle();
        overlay.create(instance, pill);
        if (!probe && cfg.obsOverlay) setObsOutput(true);
        if(!updateToken.empty())settings.createHidden(instance);
        app.startThread(pill, probe);
        winrt::check_bool(SetTimer(pill, 1, 100, nullptr)!=0);
        if (!probe) {
            const bool startInTray=cfg.autostart && managedEndpoint(cfg);
            if(!startInTray)winrt::check_bool(PostMessageW(pill,showSettingsMessage(),0,0));
            track();
        }
        if(!updateToken.empty()){
            app.waitForStartup();
            if(acknowledgeUpdate(updateToken))cleanupUpdate(root,true);
            if(probe)DestroyWindow(pill);
        }else if(!probe)cleanupUpdate(root);
        startup = ms(boot);
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (updateWindow.dispatch(msg) || externalWindow.dispatch(msg) || setupWindow.dispatch(msg)) continue;
            if (settings.window && msg.message == WM_KEYDOWN && !composing(msg.hwnd) &&
                (msg.hwnd == settings.src || msg.hwnd == settings.dst)) {
                if (msg.wParam == VK_RETURN) {
                    command(addTerm);
                    continue;
                }
                if (msg.wParam == VK_TAB) {
                    SetFocus(msg.hwnd == settings.src ? settings.dst : settings.src);
                    continue;
                }
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return int(msg.wParam);
    }
};
}

int desktop(HINSTANCE instance, Config cfg, bool probe,const Str& updateToken) {
    Desktop app;
    app.instance = instance;
    app.cfg = std::move(cfg);
    app.probe = probe;
    return app.run(updateToken);
}
}
