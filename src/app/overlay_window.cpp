#include "frame_observations.h"
#include "ui_layout.h"
#include "overlay_window.h"
#include "core/log.h"

namespace md {
int hitRegion(const Config& draft, Rect view, int x, int y, int active, bool cycle) {
    int best = -1, score = 0;
    for (int i : {0, 1, 2}) {
        if (i == 2 && !draft.choices) continue;
        auto r = draft.regions[i].pixels(view);
        if (x < r.x - 9 || x > r.right() + 9 || y < r.y - 9 || y > r.bottom() + 9) continue;
        bool ex = std::min(abs(x - r.x), abs(x - r.right())) < 10;
        bool ey = std::min(abs(y - r.y), abs(y - r.bottom())) < 10;
        int rank = cycle ? 3 - ((i - active + 2) % 3)
                         : 1 + 8 * (ex && ey) + 4 * (i == active) +
                               2 * (x >= r.x && x < r.right() && y >= r.y && y < r.bottom());
        if (rank > score) {
            score = rank;
            best = i;
        }
    }
    return best;
}

void OverlayWindow::cycle() {
    if (selected >= 0) return;
    active = (active + 1) % (draft.choices ? 3 : 2);
    drawEditor();
}

void storeRegions(Config& cfg, const Config& draft, bool cinema) {
    auto base = cfg.layout(cinema);
    for (int i = 0; i < 3; ++i) {
        auto b = draft.regions[i];
        auto& r = cfg.regions[i];
        if (b.x != base.regions[i].x) r.x = b.x;
        if (b.w != base.regions[i].w) r.w = b.w;
        if (b.h != base.regions[i].h) r.h = b.h;
        if (b.y != base.regions[i].y) r.y = b.y + (cinema && i < 2 ? cinemaShift : 0.);
        r.x = std::clamp(r.x, 0., 1 - r.w);
        r.y = std::clamp(r.y, 0., 1 - r.h);
    }
}

void OverlayWindow::create(HINSTANCE instance, HWND parent) {
    owner = parent;
    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpfnWndProc = proc;
    cls.lpszClassName = L"Madodra.Overlay";
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    winrt::check_bool(RegisterClassW(&cls));
    window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                             cls.lpszClassName, L"Madodra Overlay", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance,
                             nullptr);
    winrt::check_pointer(window);
    winrt::check_bool(diag::excludeFromCapture(window,L"overlay"));
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
}

void OverlayWindow::show(Rect r, const Frame& f, unsigned generation, const Damage& damage) {
    present(window, r, f, generation, damage);
    ShowWindow(window, SW_SHOWNOACTIVATE);
    if (editing) obs.clear();
    else obs.publish(f, damage);
}

void OverlayWindow::begin(const Config& cfg, Rect r) {
    invalidatePresentation();
    client = r;
    auto v = viewport(r.w, r.h);
    FrameAnalysis captureAnalysis;
    auto line = captureAnalysis.capture({r.x + v.x, r.y + v.y + int(v.h * cinemaSampleY), v.w, 1});
    editCinema = cfg.cinematic && line && line->cinema(line->rect());
    draft = cfg.layout(editCinema);
    SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) & ~LONG_PTR(WS_EX_TRANSPARENT));
    active = 0;
    editing = true;
    drawEditor();
}

void OverlayWindow::commit(Config& cfg) {
    if (editing) storeRegions(cfg, draft, editCinema);
    hide();
}

void OverlayWindow::hide() {
    obs.clear();
    invalidatePresentation();
    editing = false;
    selected = -1;
    if (GetCapture() == window) ReleaseCapture();
    ShowWindow(window, SW_HIDE);
    SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) | WS_EX_TRANSPARENT);
}

void OverlayWindow::drawEditor() {
    OwnedFrame layer(client.w, client.h);
    std::fill(layer.data.begin(), layer.data.end(), 0x15000000);
    calibration(layer, viewport(client.w, client.h), draft, active);
    show(client, layer);
}

void OverlayWindow::cancelDrag() {
    if (selected < 0) return;
    draft.regions[selected] = before;
    selected = -1;
    if (GetCapture() == window) ReleaseCapture();
    drawEditor();
}

void OverlayWindow::drag(UINT msg, int x, int y) {
    Rect v = viewport(client.w, client.h);
    if (msg == WM_LBUTTONDOWN) {
        selected = hitRegion(draft, v, x, y, active);
        if (selected < 0) return;
        active = selected;
        before = draft.regions[selected];
        initial = before.pixels(v);
        anchor = {x, y};
        edges = (std::abs(x - initial.x) < 10         ? 1
                 : std::abs(x - initial.right()) < 10 ? 2
                                                      : 0) |
                (std::abs(y - initial.y) < 10          ? 4
                 : std::abs(y - initial.bottom()) < 10 ? 8
                                                       : 0);
        SetCapture(window);
    } else if (msg == WM_LBUTTONUP && selected >= 0) {
        if (!edges && x == anchor.x && y == anchor.y) active = hitRegion(draft, v, x, y, active, true);
        selected = -1;
        if (GetCapture() == window) ReleaseCapture();
        drawEditor();
    } else if (selected >= 0 && GetCapture() == window) {

        int dx = x - anchor.x, dy = y - anchor.y;
        Rect b = initial;
        if (!edges) {
            b.x = std::clamp(b.x + dx, v.x, v.right() - b.w);
            b.y = std::clamp(b.y + dy, v.y, v.bottom() - b.h);
        } else {
            int l = b.x, t = b.y, r = b.right(), bot = b.bottom();
            int minW = std::min(b.w, std::max(36, v.w / 40)), minH = std::min(b.h, std::max(18, v.h / 45));
            if (edges & 1) l = std::clamp(l + dx, v.x, r - minW);
            if (edges & 2) r = std::clamp(r + dx, l + minW, v.right());
            if (edges & 4) t = std::clamp(t + dy, v.y, bot - minH);
            if (edges & 8) bot = std::clamp(bot + dy, t + minH, v.bottom());
            b = {l, t, r - l, bot - t};
        }

        auto next = Roi::ratio(b, v);
        if (b.x == initial.x) next.x = before.x;
        if (b.y == initial.y) next.y = before.y;
        if (b.w == initial.w) next.w = before.w;
        if (b.h == initial.h) next.h = before.h;
        draft.regions[selected] = next;
        drawEditor();
    }
}

LRESULT CALLBACK OverlayWindow::proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto self = reinterpret_cast<OverlayWindow*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (!self) return DefWindowProcW(w, msg, wp, lp);
    if (suppressMenu(msg, wp)) return 0;
    if (msg == WM_CLOSE) {
        PostMessageW(self->owner, WM_CLOSE, 0, 0);
        return 0;
    }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (self->editing) try {
            if (msg == WM_CAPTURECHANGED || (msg == WM_MOUSEMOVE && !(wp & MK_LBUTTON)))
                self->cancelDrag();
            else if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_MOUSEMOVE)
                self->drag(msg, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        } catch (...) {
            PostMessageW(self->owner, WM_APP + 3, 0, 0);
        }
    return DefWindowProcW(w, msg, wp, lp);
}
}
