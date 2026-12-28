#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include "paint.hpp"
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <commdlg.h>
#include <cstring>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <windns.h>
#include <winhttp.h>
#include "../core/app.hpp"
#include "../core/check.hpp"
#include "resource.h"

using namespace pp;

namespace {

constexpr UINT WM_RUN = WM_APP, WM_TRAY = WM_APP + 1;

struct WindowsDesktop final : Desktop {
    HINSTANCE instance;
    Graphics graphics;
    App* app = nullptr;
    HWND window = nullptr, overlay = nullptr;
    std::unique_ptr<Surface> surface, overlaySurface;
    NOTIFYICONDATAW tray{};
    bool trayShown = false, trackingLeave = false;
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    std::vector<std::string> commands; // what the open menu's numbers mean
    std::wstring title;

    explicit WindowsDesktop(HINSTANCE i) : instance(i) {}
    double scale() const { return GetDpiForWindow(window) / 96.0; }

    // Displays and windows. All coordinates are real pixels: the app is DPI aware.

    static HWND windowOf(const std::string& id) { return HWND(uintptr_t(std::strtoull(id.c_str() + 1, nullptr, 10))); }
    static Rect rect(const RECT& r) { return {double(r.left), double(r.top), double(r.right - r.left), double(r.bottom - r.top)}; }

    struct Monitor { std::string id; Rect rect; bool main; HMONITOR handle; };
    static std::vector<Monitor> monitors() {
        std::vector<Monitor> out;
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM p) -> BOOL {
            MONITORINFOEXW i{};
            i.cbSize = sizeof i;
            if (GetMonitorInfoW(m, &i)) {
                std::string number;
                for (wchar_t c : std::wstring_view(i.szDevice)) if (c >= '0' && c <= '9') number += char(c); // \\.\DISPLAY1
                reinterpret_cast<std::vector<Monitor>*>(p)->push_back({"d" + number, rect(i.rcMonitor), bool(i.dwFlags & MONITORINFOF_PRIMARY), m});
            }
            return TRUE;
        }, LPARAM(&out));
        std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.main != b.main ? a.main : a.id < b.id; });
        return out;
    }

    static bool isAppWindow(HWND w) {
        if (!IsWindowVisible(w) || GetWindow(w, GW_OWNER) || GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW || !GetWindowTextLengthW(w)) return false;
        DWORD pid = 0, cloaked = 0;
        GetWindowThreadProcessId(w, &pid);
        DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof cloaked); // on another desktop, or a suspended app
        if (pid == GetCurrentProcessId() || cloaked || w == GetShellWindow()) return false;
        WINDOWPLACEMENT p{};
        p.length = sizeof p;
        GetWindowPlacement(w, &p);
        const Rect r = rect(p.rcNormalPosition);
        return r.w > 200 && r.h > 200;
    }

    std::vector<Target> targets() override {
        std::vector<Target> out, apps;
        const auto all = monitors();
        for (size_t i = 0; i < all.size(); i++) out.push_back({all[i].id, "Screen " + std::to_string(i + 1) + (all[i].main && all.size() > 1 ? " (main)" : ""), false});
        EnumWindows([](HWND w, LPARAM p) -> BOOL {
            auto& apps = *reinterpret_cast<std::vector<Target>*>(p);
            wchar_t name[81];
            if (apps.size() < 40 && isAppWindow(w) && GetWindowTextW(w, name, 81)) apps.push_back({"a" + std::to_string(uintptr_t(w)), narrow(name), true});
            return TRUE;
        }, LPARAM(&apps));
        std::sort(apps.begin(), apps.end(), [](auto& a, auto& b) { return _stricmp(a.name.c_str(), b.name.c_str()) < 0; });
        out.insert(out.end(), apps.begin(), apps.end());
        return out;
    }
    std::string displayUnderCursor() override {
        POINT p{};
        GetCursorPos(&p);
        const auto m = MonitorFromPoint(p, MONITOR_DEFAULTTOPRIMARY);
        for (auto& i : monitors()) if (i.handle == m) return i.id;
        return "d1";
    }
    Rect mainDisplay() override {
        const auto all = monitors();
        return all.empty() ? Rect{0, 0, 1920, 1080} : all[0].rect;
    }
    Place place(const std::string& id) override {
        if (id.empty()) return {};
        if (id[0] == 'd') {
            for (auto& m : monitors()) if (m.id == id) return {Place::at, m.rect};
            return {};
        }
        const HWND w = windowOf(id), front = GetForegroundWindow();
        if (!IsWindow(w)) return {};
        if (IsIconic(w) || !IsWindowVisible(w) || (front != w && GetAncestor(front, GA_ROOTOWNER) != w)) return {Place::hidden, {}}; // its dialogs count too
        RECT r;
        if (FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)) && !GetWindowRect(w, &r)) return {Place::hidden, {}}; // without the invisible border
        return {Place::at, rect(r)};
    }
    void bringForward(const std::string& id) override {
        if (id.empty() || id[0] != 'a') return;
        const HWND w = windowOf(id);
        if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
        takeForeground(w);
    }
    /// Windows only lets the program that got the last input choose the front window. An empty mouse event makes that us.
    static void takeForeground(HWND w) {
        INPUT nothing{};
        nothing.type = INPUT_MOUSE;
        SendInput(1, &nothing, sizeof nothing);
        SetForegroundWindow(w);
    }

    std::string icon(const std::string& id) override {
        const HWND w = windowOf(id);
        HICON icon = nullptr;
        bool ours = false;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
            wchar_t path[MAX_PATH];
            DWORD n = MAX_PATH;
            UINT number = 0;
            if (QueryFullProcessImageNameW(p, 0, path, &n)) ours = PrivateExtractIconsW(path, 0, 112, 112, &icon, &number, 1, 0) == 1 && icon;
            CloseHandle(p);
        }
        if (!ours) {
            DWORD_PTR r = 0;
            SendMessageTimeoutW(w, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 100, &r);
            icon = r ? HICON(r) : HICON(GetClassLongPtrW(w, GCLP_HICON));
        }
        std::string out;
        if (icon) for (UINT size : {112u, 64u}) if ((out = png(icon, size)).size() < 48'000) break; // has to fit in one message
        if (ours) DestroyIcon(icon);
        return out;
    }
    static std::string png(HICON icon, UINT size) {
        ComPtr<IWICImagingFactory> wic;
        ComPtr<IWICBitmap> bitmap;
        ComPtr<IWICBitmapScaler> scaled;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IStream> stream;
        HGLOBAL memory = nullptr;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || FAILED(wic->CreateBitmapFromHICON(icon, &bitmap)) ||
            FAILED(wic->CreateBitmapScaler(&scaled)) || FAILED(scaled->Initialize(bitmap.Get(), size, size, WICBitmapInterpolationModeFant)) ||
            FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) || FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
            FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
            FAILED(frame->WriteSource(scaled.Get(), nullptr)) || FAILED(frame->Commit()) || FAILED(encoder->Commit()) || FAILED(GetHGlobalFromStream(stream.Get(), &memory))) return "";
        STATSTG info{};
        stream->Stat(&info, STATFLAG_NONAME);
        std::string out(static_cast<const char*>(GlobalLock(memory)), size_t(info.cbSize.QuadPart));
        GlobalUnlock(memory);
        return out;
    }

    // PhonePen's own windows

    void modeChanged(Mode m) override {
        updateTray();
        if (m == Mode::page) showWindow();
        else ShowWindow(window, trayShown ? SW_HIDE : SW_MINIMIZE);
    }
    void showWindow() override {
        ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
        takeForeground(window);
    }
    void showOverlay(Rect r) override {
        if (!overlay) {
            overlay = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP,
                                      L"PhonePenOverlay", L"PhonePen", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
            SetLayeredWindowAttributes(overlay, 0, 255, LWA_ALPHA);
            overlaySurface = std::make_unique<Surface>(graphics, overlay);
        }
        SetWindowPos(overlay, HWND_TOPMOST, int(r.x), int(r.y), int(r.w), int(r.h), SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(overlay, nullptr, FALSE);
    }
    void hideOverlay() override { if (overlay) ShowWindow(overlay, SW_HIDE); }
    void redraw(bool onOverlay) override {
        if (onOverlay && overlay) { InvalidateRect(overlay, nullptr, FALSE); return; }
        InvalidateRect(window, nullptr, FALSE);
        if (!app) return;
        auto now = wide(app->title());
        if (now == title) return;
        title = std::move(now);
        SetWindowTextW(window, title.c_str());
        updateTray();
    }

    // Mouse

    std::string mouseProblem() override { return ""; }
    void mouse(MouseEvent e, Point p, bool right, double) override {
        const double left = GetSystemMetrics(SM_XVIRTUALSCREEN), top = GetSystemMetrics(SM_YVIRTUALSCREEN);
        INPUT i{};
        i.type = INPUT_MOUSE;
        i.mi.dx = LONG(std::lround((p.x - left) * 65535 / (GetSystemMetrics(SM_CXVIRTUALSCREEN) - 1)));
        i.mi.dy = LONG(std::lround((p.y - top) * 65535 / (GetSystemMetrics(SM_CYVIRTUALSCREEN) - 1)));
        i.mi.dwFlags = MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK | MOUSEEVENTF_MOVE;
        // SendInput speaks of the physical buttons, which left-handed people may have swapped.
        const bool second = right != bool(GetSystemMetrics(SM_SWAPBUTTON));
        if (e == MouseEvent::down) i.mi.dwFlags |= second ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
        if (e == MouseEvent::up) i.mi.dwFlags |= second ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
        SendInput(1, &i, sizeof i);
    }

    // Dialogs

    void quit() override { PostQuitMessage(0); }
    bool confirm(const std::string& question, const std::string&) override {
        return MessageBoxW(window, wide(question).c_str(), L"PhonePen", MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) == IDOK;
    }
    std::optional<std::filesystem::path> askWhereToSave(const std::string& name) override {
        wchar_t file[MAX_PATH] = {};
        wide(name).copy(file, MAX_PATH - 1);
        OPENFILENAMEW o{};
        o.lStructSize = sizeof o;
        o.hwndOwner = window;
        o.lpstrFilter = L"PDF\0*.pdf\0";
        o.lpstrFile = file;
        o.nMaxFile = MAX_PATH;
        o.lpstrDefExt = L"pdf";
        o.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetSaveFileNameW(&o)) return {};
        return std::filesystem::path(file);
    }
    bool copyPicture(const Page& p) override {
        const auto data = dib(graphics, p);
        HGLOBAL memory = data.empty() ? nullptr : GlobalAlloc(GMEM_MOVEABLE, data.size());
        if (!memory) return false;
        std::memcpy(GlobalLock(memory), data.data(), data.size());
        GlobalUnlock(memory);
        bool done = false;
        if (OpenClipboard(window)) {
            EmptyClipboard();
            done = SetClipboardData(CF_DIB, memory); // now the clipboard's
            CloseClipboard();
        }
        if (!done) GlobalFree(memory);
        return done;
    }
    bool darkTheme() override {
        DWORD light = 1, size = sizeof light;
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
        return !light;
    }
    void post(std::function<void()> f) override {
        auto* p = new std::function<void()>(std::move(f));
        if (!PostMessageW(window, WM_RUN, 0, LPARAM(p))) delete p;
    }
    std::optional<int> pickColor(int now) override {
        static COLORREF own[16] = {};
        CHOOSECOLORW c{};
        c.lStructSize = sizeof c;
        c.hwndOwner = window;
        c.rgbResult = RGB(now >> 16 & 255, now >> 8 & 255, now & 255);
        c.lpCustColors = own;
        c.Flags = CC_RGBINIT | CC_FULLOPEN;
        if (!ChooseColorW(&c)) return {};
        return GetRValue(c.rgbResult) << 16 | GetGValue(c.rgbResult) << 8 | GetBValue(c.rgbResult);
    }
    void openLink(const std::string& url) override { ShellExecuteW(window, L"open", wide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

    // Menus

    HMENU menu(const std::vector<MenuItem>& items, bool bar = false) {
        HMENU m = bar ? CreateMenu() : CreatePopupMenu();
        fill(m, items);
        return m;
    }
    void fill(HMENU m, const std::vector<MenuItem>& items) {
        for (auto& i : items) {
            if (i.label.empty()) { AppendMenuW(m, MF_SEPARATOR, 0, nullptr); continue; }
            std::wstring label;
            for (wchar_t c : wide(i.label)) { label += c; if (c == '&') label += c; } // a single & would underline the next letter
            if (!i.key.empty()) label += L"\t" + wide(i.key);
            const UINT flags = MF_STRING | (i.enabled ? 0u : UINT(MF_GRAYED)) | (i.checked ? UINT(MF_CHECKED) : 0u);
            if (!i.items.empty()) AppendMenuW(m, flags | MF_POPUP, UINT_PTR(menu(i.items)), label.c_str());
            else { commands.push_back(i.command); AppendMenuW(m, flags, commands.size(), label.c_str()); }
        }
    }
    /// Menus are filled when opened, as what can be done changes all the time.
    void refreshMenuBar() {
        commands.clear();
        const auto menus = app->menuBar();
        const HMENU bar = GetMenu(window);
        for (int i = 0; i < int(menus.size()); i++) {
            const HMENU m = GetSubMenu(bar, i);
            while (GetMenuItemCount(m) > 0) DeleteMenu(m, 0, MF_BYPOSITION);
            fill(m, menus[size_t(i)].items);
        }
    }
    void run(size_t number) {
        if (number == 0 || number > commands.size()) return;
        const auto c = commands[number - 1];
        app->command(c);
    }

    // Tray

    void addTray() {
        tray.cbSize = sizeof tray;
        tray.hWnd = window;
        tray.uID = 1;
        tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        tray.uCallbackMessage = WM_TRAY;
        tray.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
        trayShown = Shell_NotifyIconW(NIM_ADD, &tray);
        updateTray();
    }
    void updateTray() {
        if (!trayShown || !app) return;
        tray.hIcon = HICON(LoadImageW(instance, MAKEINTRESOURCEW(app->model.mode() == Mode::page ? IDI_APP : IDI_ACTIVE), IMAGE_ICON,
                                      GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
        const auto tip = wide(app->title());
        tray.szTip[tip.copy(tray.szTip, std::size(tray.szTip) - 1)] = 0;
        Shell_NotifyIconW(NIM_MODIFY, &tray);
    }
    void openTrayMenu() {
        commands.clear();
        const HMENU m = menu(app->trayMenu());
        POINT p;
        GetCursorPos(&p);
        SetForegroundWindow(window); // otherwise the menu stays open when you click elsewhere
        const auto chosen = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, p.x, p.y, 0, window, nullptr);
        PostMessageW(window, WM_NULL, 0, 0);
        DestroyMenu(m);
        run(size_t(chosen));
    }

    // Messages

    static std::string shortcut(WPARAM vk) {
        if (vk == VK_ESCAPE) return "Escape";
        if (vk == VK_F1) return "F1";
        if (GetKeyState(VK_CONTROL) >= 0 || GetKeyState(VK_MENU) < 0) return "";
        const UINT c = MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_CHAR) & 0x7FFF;
        if (c < 33 || c > 126) return "";
        const bool shift = GetKeyState(VK_SHIFT) < 0 && std::isalpha(int(c));
        return std::string("Ctrl+") + (shift ? "Shift+" : "") + (c == '+' ? '=' : char(c));
    }

    LRESULT handle(HWND w, UINT m, WPARAM wp, LPARAM lp) {
        if (m == WM_RUN) {
            const std::unique_ptr<std::function<void()>> f(reinterpret_cast<std::function<void()>*>(lp));
            (*f)();
            return 0;
        }
        if (!app) return DefWindowProcW(w, m, wp, lp);
        if (m == taskbarCreated) { addTray(); return 0; } // Explorer restarted
        auto at = [&] { return Point{GET_X_LPARAM(lp) / scale(), GET_Y_LPARAM(lp) / scale()}; };
        switch (m) {
        case WM_PAINT: ValidateRect(w, nullptr); surface->paint(scale(), [&](Painter& g, Size s) { app->paint(g, s); }); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: InvalidateRect(w, nullptr, FALSE); return 0;
        case WM_LBUTTONDOWN: SetCapture(w); app->press(at()); return 0;
        case WM_LBUTTONUP: ReleaseCapture(); app->release(); return 0;
        case WM_CAPTURECHANGED: app->release(); return 0;
        case WM_MOUSEMOVE:
            if (!trackingLeave) { TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0}; trackingLeave = TrackMouseEvent(&t); }
            app->move(at());
            return 0;
        case WM_MOUSELEAVE: trackingLeave = false; app->leave(); return 0;
        case WM_KEYDOWN: if (app->key(shortcut(wp))) return 0; break;
        case WM_INITMENU: if (HMENU(wp) == GetMenu(w)) refreshMenuBar(); return 0;
        case WM_COMMAND: if (HIWORD(wp) == 0) run(LOWORD(wp)); return 0;
        case WM_TRAY:
            if (LOWORD(lp) == WM_LBUTTONUP) showWindow();
            if (LOWORD(lp) == WM_RBUTTONUP) openTrayMenu();
            return 0;
        case WM_GETMINMAXINFO: {
            RECT r{0, 0, LONG(App::minimum.w * scale()), LONG(App::minimum.h * scale())};
            AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, TRUE, 0, GetDpiForWindow(w));
            reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {r.right - r.left, r.bottom - r.top};
            return 0;
        }
        case WM_DPICHANGED: {
            const RECT& r = *reinterpret_cast<RECT*>(lp);
            SetWindowPos(w, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_SETTINGCHANGE: theme(); return 0;
        case WM_CLOSE: quit(); return 0;
        case WM_ENDSESSION: if (wp) app->model.saveNow(); return 0;
        }
        return DefWindowProcW(w, m, wp, lp);
    }
    void theme() {
        const BOOL dark = darkTheme();
        DwmSetWindowAttribute(window, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
        InvalidateRect(window, nullptr, FALSE);
    }

    void registerClasses() {
        WNDCLASSEXW c{};
        c.cbSize = sizeof c;
        c.hInstance = instance;
        c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        c.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
        c.lpszClassName = L"PhonePen";
        c.lpfnWndProc = [](HWND w, UINT m, WPARAM wp, LPARAM lp) -> LRESULT {
            if (m == WM_NCCREATE) {
                auto* self = static_cast<WindowsDesktop*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
                self->window = w;
                SetWindowLongPtrW(w, GWLP_USERDATA, LONG_PTR(self));
            }
            auto* self = reinterpret_cast<WindowsDesktop*>(GetWindowLongPtrW(w, GWLP_USERDATA));
            return self ? self->handle(w, m, wp, lp) : DefWindowProcW(w, m, wp, lp);
        };
        RegisterClassExW(&c);
        c.lpszClassName = L"PhonePenOverlay";
        c.lpfnWndProc = [](HWND w, UINT m, WPARAM wp, LPARAM lp) -> LRESULT {
            if (m == WM_ERASEBKGND) return 1;
            if (m == WM_NCHITTEST) return HTTRANSPARENT;
            if (m != WM_PAINT) return DefWindowProcW(w, m, wp, lp);
            ValidateRect(w, nullptr);
            auto* self = current;
            if (self && self->overlaySurface) self->overlaySurface->paint(1, [&](Painter& g, Size s) { self->app->paintOverlay(g, s); });
            return 0;
        };
        RegisterClassExW(&c);
    }
    static inline WindowsDesktop* current = nullptr;

    void createWindow() {
        current = this;
        registerClasses();
        CreateWindowExW(0, L"PhonePen", L"PhonePen", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1180, 800, nullptr, nullptr, instance, this);
        surface = std::make_unique<Surface>(graphics, window);
    }
    void start(App& a, int show) {
        app = &a;
        SetMenu(window, menu(a.menuBar(), true));
        RECT r{0, 0, LONG(App::usual.w * scale()), LONG(App::usual.h * scale())};
        AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, TRUE, 0, GetDpiForWindow(window));
        MONITORINFO m{};
        m.cbSize = sizeof m;
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &m);
        const RECT& free = m.rcWork;
        const LONG w = std::min(r.right - r.left, free.right - free.left), h = std::min(r.bottom - r.top, free.bottom - free.top);
        SetWindowPos(window, nullptr, (free.left + free.right - w) / 2, (free.top + free.bottom - h) / 2, w, h, SWP_NOZORDER);
        theme();
        addTray();
        redraw(false);
        ShowWindow(window, show);
    }
    ~WindowsDesktop() { if (trayShown) Shell_NotifyIconW(NIM_DELETE, &tray); }
};

/// Lets the phone find this computer by name. If that fails, the addresses in the QR code still work.
/// Announced on the real network only: the phone can't reach those of WSL and virtual machines.
class Advert {
public:
    explicit Advert(uint16_t p) : port(p) {}
    /// Called now and then: the address changes with the network.
    void refresh() {
        const auto all = addresses();
        const std::string now = all.empty() ? "" : all[0];
        if (now == address || busy) return;
        address = now;
        if (request.pServiceInstance) {
            DnsServiceDeRegister(&request, nullptr);
            // The old one is still being taken back in the background, so it is left alone: a few bytes per change of network.
            request = {};
        }
        if (now.empty()) return;
        wchar_t host[256];
        DWORD n = 256;
        IN_ADDR ip{};
        if (!GetComputerNameExW(ComputerNameDnsHostname, host, &n) || InetPtonW(AF_INET, wide(now).c_str(), &ip) != 1) return;
        const std::wstring name = std::wstring(host).substr(0, 60) + L"._phonepen._tcp.local", local = std::wstring(host) + L".local";
        IP4_ADDRESS ip4 = ntohl(ip.s_addr);
        request.Version = DNS_QUERY_REQUEST_VERSION1;
        request.pQueryContext = this;
        GetBestInterface(ip.s_addr, &request.InterfaceIndex);
        request.pServiceInstance = DnsServiceConstructInstance(name.c_str(), local.c_str(), &ip4, nullptr, port, 0, 0, 0, nullptr, nullptr);
        request.pRegisterCompletionCallback = [](DWORD, PVOID self, PDNS_SERVICE_INSTANCE i) {
            if (i) DnsServiceFreeInstance(i);
            static_cast<Advert*>(self)->busy = false;
        };
        if (request.pServiceInstance) busy = DnsServiceRegister(&request, nullptr) == DNS_REQUEST_PENDING;
    }
private:
    uint16_t port;
    std::string address;
    DNS_SERVICE_REGISTER_REQUEST request{};
    std::atomic<bool> busy = false;
};

} // namespace

std::optional<std::string> pp::fetch(const std::string& url, const std::atomic<bool>& stop) {
    struct Handle {
        HINTERNET h;
        ~Handle() { if (h) WinHttpCloseHandle(h); }
    };
    const auto address = wide(url);
    wchar_t host[256] = {}, path[1024] = {};
    URL_COMPONENTS u{};
    u.dwStructSize = sizeof u;
    u.lpszHostName = host;
    u.dwHostNameLength = 256;
    u.lpszUrlPath = path;
    u.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(address.c_str(), 0, 0, &u)) return {};
    const Handle session{WinHttpOpen(L"PhonePen", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)};
    if (!session.h) return {};
    WinHttpSetTimeouts(session.h, 2000, 2000, 2000, 2000);
    const Handle server{WinHttpConnect(session.h, host, u.nPort, 0)};
    if (!server.h) return {};
    const Handle request{WinHttpOpenRequest(server.h, L"GET", path, nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH)};
    DWORD status = 0, size = sizeof status;
    if (!request.h || !WinHttpSendRequest(request.h, nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request.h, nullptr) ||
        !WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr) || status != 200) return {};
    std::string out;
    char part[4096];
    for (DWORD n = 0; !stop && out.size() < 65536; out.append(part, n)) {
        if (!WinHttpReadData(request.h, part, sizeof part, &n)) return {};
        if (!n) return out;
    }
    return {};
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR arguments, int show) {
    if (std::wstring_view(arguments) == L"--selfcheck") { selfCheck(); return 0; }
    if (std::wstring_view(arguments) == L"--updates") { std::atomic<bool> stop = false; std::puts(fetch(versionsURL, stop).value_or("no answer").c_str()); return 0; } // prints what the update check gets
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    // A second start brings the first one forward.
    const HANDLE only = CreateMutexW(nullptr, FALSE, L"Local\\PhonePen");
    if (only && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (const HWND first = FindWindowW(L"PhonePen", nullptr)) { ShowWindow(first, SW_SHOW); if (IsIconic(first)) ShowWindow(first, SW_RESTORE); SetForegroundWindow(first); }
        return 0;
    }
    PWSTR data = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &data))) return 1;
    const std::filesystem::path folder = std::filesystem::path(data) / L"PhonePen";
    CoTaskMemFree(data);
    try {
        WindowsDesktop desktop(instance);
        desktop.createWindow();
        App app(desktop, folder);
        desktop.start(app, show);
        static Advert advert(app.link.port()); // Windows may still call it while the program ends
        advert.refresh();
        SetTimer(nullptr, 0, 5000, [](HWND, UINT, UINT_PTR, DWORD) { advert.refresh(); });
        MSG m;
        while (GetMessageW(&m, nullptr, 0, 0) > 0) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        app.model.saveNow();
        desktop.app = nullptr;
    } catch (const std::exception& e) {
        MessageBoxW(nullptr, (L"PhonePen couldn't start (" + wide(e.what()) + L").").c_str(), L"PhonePen", MB_ICONERROR);
        return 1;
    }
    return 0;
}
