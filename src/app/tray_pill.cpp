#include "tray_pill.h"
#include "window_painter.h"
#include "core/log.h"

namespace md {
constexpr UINT notify = WM_APP + 1;

int TrayPill::unit(int n) const {
    return MulDiv(n, int(GetDpiForWindow(window)), 96);
}

void TrayPill::expand(bool on) {
    hover = on;
    int w = unit(on ? 524 : 24), h = unit(on ? 70 : 24);
    SetWindowPos(window, HWND_TOPMOST, 0, 0, w, h, SWP_NOACTIVATE | SWP_NOMOVE);
    auto shape = CreateRoundRectRgn(0, 0, w + 1, h + 1, unit(24), unit(24));
    if (shape && !SetWindowRgn(window, shape, TRUE)) DeleteObject(shape);
    SetLayeredWindowAttributes(window, 0, on ? 235 : 52, LWA_ALPHA);
    refresh();
}

void TrayPill::paint() {
    ui::Paint target(window);
    auto dc = target.dc;
    SetDCBrushColor(dc, RGB(23, 24, 34));
    FillRect(dc, &target.ps.rcPaint, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetBkMode(dc, TRANSPARENT);
    auto font = CreateFontW(-unit(13), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0,
                            L"Malgun Gothic");
    ui::GdiObject face(font);
    ui::Selection selected(dc,font);
    auto print = [&](Rect r, const Str& label, bool highlight) {
        auto a = nativeRect(r);
        SetTextColor(dc, highlight ? RGB(163, 235, 213) : RGB(243, 238, 251));
        DrawTextW(dc, label.c_str(), -1, &a, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    };
    if (!hover)
        print({0, 0, unit(24), unit(24)}, L"✦", info.online);
    else {
        Str s = info.linked ? L"MadokaExedra 연결됨" : L"게임 대기 중";
        if(cfg.provider!=TranslateProvider::Local)s+=L"   ·   "+info.serverName(cfg)+(info.online?L" 준비됨":L" 확인 필요");
        else s += info.online ? L"   ·   "+info.serverName(cfg)+L" 연결됨" : L"   ·   서버 대기 중";
        if (info.online && info.speed > 0) s += L"  " + std::to_wstring(info.speed) + L" t/s";
        print({unit(8), 0, unit(508), unit(32)}, info.note.empty() ? s : info.note, info.online);
        const wchar_t* items[] = {L"스토리", L"스캔", L"영역", L"표시", L"원문", L"용어", L"자동 UI", L"캡처", L"설정"};
        bool states[] = {cfg.story, info.scanning, false, !info.hidden, cfg.original, false, cfg.autoUi, false, false};
        for (int i = 0; i < 9; ++i) print({unit(1 + 58 * i), unit(32), unit(58), unit(32)}, items[i], states[i]);
    }
}

void TrayPill::menu() {
    rows.clear();
    rows.reserve(19); // Includes optional OCR status and server controls.
    auto add = [&](int id, std::wstring_view label, bool checked = false) {
        auto& text = rows.emplace_back(id, Str{}).label;
        text.reserve(7 + label.size() + (id <= 7 ? 6 : 0));
        text.append(checked ? L"  ✓   " : L"       ").append(label);
        if (id <= 7) text.append(L"\tAlt+").push_back(cfg.keys[id - 1]);
    };
    add(options, L"제어 및 설정");
    if (!info.ocrStatus.empty()) add(options, info.ocrStatus);
    if(cfg.provider==TranslateProvider::Local)add(serverToggle, info.busy ? L"처리 중…" : info.activeServer ? L"관리 서버 중지" : L"서버 시작");
    add(story, L"스토리 자동 번역", cfg.story);
    add(scan, L"전체 화면 한 번 번역", info.scanning);
    add(autoScan, L"자동 UI 스캔", cfg.autoUi);
    add(edit, L"영역 조정");
    add(visible, L"오버레이 표시", !info.hidden);
    add(original, L"일본어 함께 보기", cfg.original);
    add(terms, L"용어 추가");
    add(episode, L"에피소드 제목", cfg.episode);
    add(choices, L"선택지 인식", cfg.choices);
    add(keep, L"다른 창에서도 표시 유지", cfg.always);
    rows.emplace_back(obsOutput, Str{}, cfg.obsOverlay ? L"  ✓   OBS 녹화 출력" : L"       OBS 녹화 출력");
    if(cfg.provider==TranslateProvider::Local)add(launchAuto, L"실행 시 서버 시작", cfg.autostart);
    add(captureShot, L"오버레이 포함 캡처");
    add(openLogs, L"로그 폴더 열기");
    add(openUpdate,info.updateAvailable?L"★ 새 버전 v"+info.latestVersion+L" 업데이트…":L"업데이트 확인");
    add(quit, L"완전 종료");
    POINT pt{};
    GetCursorPos(&pt);
    if (!popup) {
        auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW cls{};
        cls.hInstance = instance;
        cls.lpfnWndProc = menuProc;
        cls.lpszClassName = L"Madodra.Menu";
        cls.hCursor = LoadCursorW(nullptr, IDC_HAND);
        if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) winrt::throw_last_error();
        popup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, cls.lpszClassName, L"마도라", WS_POPUP, pt.x, pt.y,
                                1, 1, window, nullptr, instance, nullptr);
        winrt::check_pointer(popup);
        if (!diag::excludeFromCapture(popup,L"menu")) {
            DestroyWindow(popup);
            popup = nullptr;
            notice(L"캡처 제외 실패로 메뉴를 열지 않았습니다.");
            return;
        }
        SetWindowLongPtrW(popup, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    }
    if(probe)return;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    winrt::check_bool(GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi));
    auto a = mi.rcWork;
    hot = -1;
    SetWindowPos(popup, nullptr, pt.x, pt.y, 1, 1, SWP_NOACTIVATE | SWP_NOZORDER);
    int dpi = int(GetDpiForWindow(popup));
    int w = std::min<int>(MulDiv(270, dpi, 96), a.right - a.left);
    rowHeight = std::min(MulDiv(32, dpi, 96), int(a.bottom - a.top) / int(rows.size()));
    int h = rowHeight * int(rows.size());
    SetWindowPos(popup, HWND_TOPMOST, std::clamp(pt.x, a.left, a.right - w),
                 std::clamp(pt.y - h, a.top, a.bottom - h), w, h, SWP_SHOWWINDOW);
    SetForegroundWindow(popup);
    SetFocus(popup);
    InvalidateRect(popup, nullptr, FALSE);
}

LRESULT CALLBACK TrayPill::menuProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    auto p = reinterpret_cast<TrayPill*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (suppressMenu(m, wp)) return 0;
    if (!p) return DefWindowProcW(w, m, wp, lp);
    auto& items = p->rows;
    switch (m) {
    case WM_PAINT: try {
        ui::Paint target(w);
        HDC dc = target.dc;
        RECT client{};
        GetClientRect(w, &client);
        int h = p->rowHeight;
        auto font = CreateFontW(-h * 7 / 16, 0, 0, 0, FW_MEDIUM, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY,
                                0, L"Malgun Gothic");
        ui::GdiObject face(font);
        ui::Selection selected(dc,font);
        SetBkMode(dc, TRANSPARENT);
        for (int i = 0; i < int(items.size()); ++i) {
            RECT r{0, i * h, client.right, (i + 1) * h};
            SetDCBrushColor(dc, i == p->hot ? RGB(67, 55, 97) : RGB(23, 24, 34));
            FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            SetTextColor(dc, i == p->hot ? RGB(201, 250, 235) : RGB(243, 238, 251));
            DrawTextW(dc, items[i].text(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_EXPANDTABS);
        }
        return 0;
    }catch(...){ui::handlePaintFailure(w,m);return 0;}
    case WM_KILLFOCUS:
    case WM_CLOSE:
        ShowWindow(w, SW_HIDE);
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            ShowWindow(w, SW_HIDE);
            return 0;
        }
        if (wp == VK_UP || wp == VK_DOWN) {
            p->hot = (std::max(p->hot, wp == VK_UP ? 0 : -1) + (wp == VK_UP ? -1 : 1) + int(items.size())) %
                     int(items.size());
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        }
        if (wp != VK_RETURN) return 0;
        [[fallthrough]];
    case WM_MOUSEMOVE:
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: {
        int i = m == WM_KEYDOWN ? p->hot : GET_Y_LPARAM(lp) / std::max(1, p->rowHeight);
        if (i < 0 || i >= int(items.size())) return 0;
        if (m == WM_MOUSEMOVE) {
            if (p->hot != i) {
                p->hot = i;
                InvalidateRect(w, nullptr, FALSE);
            }
            return 0;
        }
        ShowWindow(w, SW_HIDE);
        SetForegroundWindow(p->window);
        PostMessageW(p->window, WM_COMMAND, items[i].id, 0);
        return 0;
    }
    }
    return DefWindowProcW(w, m, wp, lp);
}

LRESULT TrayPill::handle(UINT msg, WPARAM wp, LPARAM lp) {
    if (!probe && msg && msg == showSettingsMessage()) {
        command(options);
        return 0;
    }
    if (suppressMenu(msg, wp)) return 0;
    switch (msg) {
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wp) {
            event(msg);
            DestroyWindow(window);
        }
        return 0;
    case WM_COMMAND:
        command(LOWORD(wp));
        return 0;
    case WM_MOUSEMOVE:
        if (!hover) {
            expand(true);
            TRACKMOUSEEVENT e{sizeof(e), TME_LEAVE, window, 0};
            TrackMouseEvent(&e);
        }
        return 0;
    case WM_MOUSELEAVE:
        expand(false);
        return 0;
    case WM_PAINT:
        paint();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_LBUTTONUP: {
        int i = GET_X_LPARAM(lp) / unit(58);
        if (!hover || GET_Y_LPARAM(lp) < unit(32) || i >= 8) command(options);
        else if (i == 7) command(captureShot);
        else command(i + 1);
        return 0;
    }
    case WM_RBUTTONUP:
        menu();
        return 0;
    case notify:
        if (lp == WM_RBUTTONUP)
            menu();
        else if (lp == WM_LBUTTONUP)
            command(options);
        return 0;
    case WM_HOTKEY:
        command(int(wp));
        return 0;
    case WM_TIMER:
    case WM_APP + 2:
    case WM_APP + 3:
        event(msg);
        return 0;
    case WM_DESTROY:
        KillTimer(window, 1);
        event(msg);
        for (int i = 1; i <= 7; ++i) UnregisterHotKey(window, i);
        UnregisterHotKey(window, enter);
        UnregisterHotKey(window, escape);
        if (!probe) Shell_NotifyIconW(NIM_DELETE, &tray);
        if (tray.hIcon) DestroyIcon(std::exchange(tray.hIcon, nullptr));
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, msg, wp, lp);
}

LRESULT CALLBACK TrayPill::proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto self = reinterpret_cast<TrayPill*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (!self) return DefWindowProcW(w, msg, wp, lp);
    try {
        return self->handle(msg, wp, lp);
    } catch (...) {
        if(ui::handlePaintFailure(w,msg))return msg==WM_DRAWITEM?TRUE:0;
        self->notice(errorText());
        return 0;
    }
}

void TrayPill::create(HINSTANCE instance, bool hidden) {
    probe = hidden;
    if (!probe) winrt::check_bool(showSettingsMessage() != 0);
    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpfnWndProc = proc;
    cls.lpszClassName = probe ? L"Madodra.IdleProbe" : pillClass;
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    winrt::check_pointer(cls.hIcon);
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    winrt::check_bool(RegisterClassW(&cls));
    window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, cls.lpszClassName, L"Madodra",
                             WS_POPUP, 18, 18, 24, 24, nullptr, nullptr, instance, nullptr);
    winrt::check_pointer(window);
    winrt::check_bool(diag::excludeFromCapture(window,L"pill"));
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    tray.cbSize = sizeof(tray);
    tray.hWnd = window;
    tray.uID = 1;
    tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    tray.uCallbackMessage = notify;
    int iconSize = unit(16);
    tray.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, iconSize, iconSize, 0));
    winrt::check_pointer(tray.hIcon);
    wcscpy_s(tray.szTip, L"Madodra  ·  제어 및 설정");
    if (!probe) Shell_NotifyIconW(NIM_ADD, &tray);
    expand(false);
    if (!probe) ShowWindow(window, SW_SHOWNOACTIVATE);
    for (int i = 1; !probe && i <= 7; ++i)
        if (!RegisterHotKey(window, i, MOD_ALT | MOD_NOREPEAT, cfg.keys[i - 1]))
            notice(Str(L"단축키 등록 실패  Alt+") + cfg.keys[i - 1]);
}
}
