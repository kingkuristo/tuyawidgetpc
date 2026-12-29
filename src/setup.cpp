// The setup and rename windows, made of ordinary Windows controls.
#include "app.h"
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <thread>

enum { ID_ACCESS = 100, ID_SECRET, ID_REGION, ID_CONNECT, ID_IMPORT, ID_DEMO, ID_GUIDE, ID_STATUS, ID_NAME, ID_AWAY };
static HWND setup, renamer, owner;
static HFONT font, titleFont;
static std::string renameKey;

static int px(HWND h, int v) { return MulDiv(v, GetDpiForWindow(h), 96); }
static HWND add(HWND p, const wchar_t* cls, const wchar_t* text, DWORD style, int id, int x, int y, int w, int h, HFONT f = nullptr) {
    HWND c = CreateWindowExW(!wcscmp(cls, L"EDIT") ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | style,
        px(p, x), px(p, y), px(p, w), px(p, h), p, HMENU(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, WPARAM(f ? f : font), TRUE);
    return c;
}
static std::wstring textOf(HWND p, int id) {
    HWND c = GetDlgItem(p, id);
    std::wstring s(GetWindowTextLengthW(c) + 1, 0);
    s.resize(GetWindowTextW(c, &s[0], int(s.size())));
    size_t a = s.find_first_not_of(L" \t\r\n"), b = s.find_last_not_of(L" \t\r\n");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}
static void status(const std::wstring& s) { SetDlgItemTextW(setup, ID_STATUS, s.c_str()); }

struct Fetched { std::string error; tuya::Login login; tuya::Home home; };

static void connect() {
    std::string id = narrow(textOf(setup, ID_ACCESS)), secret = narrow(textOf(setup, ID_SECRET));
    if (id.empty() || secret.empty()) { status(L"Enter the Access ID and the Access Secret."); return; }
    int r = int(SendDlgItemMessageW(setup, ID_REGION, CB_GETCURSEL, 0, 0));
    std::string host = tuya::regions[r < 0 ? 0 : r].host;
    EnableWindow(GetDlgItem(setup, ID_CONNECT), FALSE);
    status(L"Getting your devices from Tuya…");
    HWND h = setup;
    std::thread([=] {
        auto* f = new Fetched;
        f->login = { host, id, secret };
        f->error = tuya::Cloud(f->login).fetch(f->home);
        if (!PostMessageW(h, WM_SETUP_DONE, 0, LPARAM(f))) delete f;
    }).detach();
}

static void finish(const std::vector<tuya::Device>& devices, bool close = true) {
    settings.demo = false;
    settings.save();
    switches::replace(devices);
    if (!close) return;
    PostMessageW(owner, WM_SHOW_ISLAND, 0, 0);
    DestroyWindow(setup);
}

static std::string readAll(const std::wstring& path) {
    std::string r;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return r;
    char part[4096]; DWORD n;
    while (ReadFile(f, part, sizeof part, &n, nullptr) && n && r.size() < 10000000) r.append(part, n);
    CloseHandle(f);
    if (!r.empty() && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, r.data(), int(r.size()), nullptr, 0)) { // written in the PC's own code page
        std::wstring w(MultiByteToWideChar(CP_ACP, 0, r.data(), int(r.size()), nullptr, 0), 0);
        MultiByteToWideChar(CP_ACP, 0, r.data(), int(r.size()), &w[0], int(w.size()));
        r = narrow(w);
    }
    return r;
}

static void importFile() {
    wchar_t path[1024] = L"devices.json";
    OPENFILENAMEW o{ sizeof o };
    o.hwndOwner = setup; o.lpstrFile = path; o.nMaxFile = 1024;
    o.lpstrFilter = L"TinyTuya device list (devices.json)\0*.json\0";
    o.lpstrTitle = L"Choose devices.json";
    o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&o)) return;
    Json j, old;
    std::vector<tuya::Device> found;
    if (Json::parse(readAll(path), j)) for (auto& i : j.a) { tuya::Device d; if (tuya::Device::load(i, d)) found.push_back(d); }
    if (found.empty()) { status(L"That file has no Wi-Fi switches in it. Choose the devices.json made by TinyTuya."); return; }
    // Names, hidden switches and look from the earlier version sit next to it
    std::wstring dir(path); dir.resize(dir.find_last_of(L"\\/") + 1);
    if (Json::parse(readAll(dir + L"widget.json"), old)) { old.o.erase("anchor"); settings.read(old); }
    if (settings.demo) climate::replace({}, {});
    finish(found);
}

static LRESULT CALLBACK setupProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case ID_CONNECT: case IDOK: if (IsWindowEnabled(GetDlgItem(h, ID_CONNECT))) connect(); break;
        case ID_IMPORT: importFile(); break;
        case ID_DEMO:
            settings.demo = true; settings.save(); switches::demo(); climate::demo();
            PostMessageW(owner, WM_SHOW_ISLAND, 0, 0); DestroyWindow(h); break;
        case ID_GUIDE: ShellExecuteW(h, L"open", L"https://platform.tuya.com/", nullptr, nullptr, SW_SHOWNORMAL); break;
        case IDCANCEL: SendMessageW(h, WM_CLOSE, 0, 0); break;
        }
        return 0;
    case WM_SETUP_DONE: {
        auto* f = (Fetched*)l;
        EnableWindow(GetDlgItem(h, ID_CONNECT), TRUE);
        if (!f->error.empty()) status(wide(f->error));
        else {
            settings.away = IsDlgButtonChecked(h, ID_AWAY) == BST_CHECKED;
            // Keep the login only if something will use it
            climate::replace(settings.away || !f->home.hubs.empty() ? f->login : tuya::Login(), f->home);
            finish(f->home.switches, f->home.warning.empty());
            if (!f->home.warning.empty()) status(L"Your switches are connected, but not the air-con remote. " + wide(f->home.warning) + L" Then press Connect again.");
        }
        delete f;
        return 0;
    }
    case WM_CTLCOLORSTATIC: SetBkMode(HDC(w), TRANSPARENT); return LRESULT(GetSysColorBrush(COLOR_WINDOW));
    case WM_DESTROY: setup = nullptr; PostMessageW(owner, WM_SWITCHES, 0, 0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static LRESULT CALLBACK renameProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_COMMAND && LOWORD(w) == IDOK) {
        std::string n = narrow(textOf(h, ID_NAME));
        if (n.empty()) settings.names.erase(renameKey); else settings.names[renameKey] = n;
        settings.save();
        DestroyWindow(h);
        return 0;
    }
    if (m == WM_COMMAND && LOWORD(w) == IDCANCEL) { DestroyWindow(h); return 0; }
    if (m == WM_CTLCOLORSTATIC) { SetBkMode(HDC(w), TRANSPARENT); return LRESULT(GetSysColorBrush(COLOR_WINDOW)); }
    if (m == WM_DESTROY) { renamer = nullptr; PostMessageW(owner, WM_SWITCHES, 0, 0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

static HWND makeWindow(const wchar_t* cls, WNDPROC proc, const wchar_t* title, int w, int h) {
    WNDCLASSW c{};
    c.lpfnWndProc = proc; c.hInstance = GetModuleHandleW(nullptr); c.lpszClassName = cls;
    c.hbrBackground = GetSysColorBrush(COLOR_WINDOW); c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hIcon = LoadIconW(c.hInstance, MAKEINTRESOURCEW(1));
    RegisterClassW(&c);
    HWND win = CreateWindowExW(WS_EX_TOPMOST | WS_EX_CONTROLPARENT, cls, title, WS_CAPTION | WS_SYSMENU | WS_POPUP, 0, 0, 100, 100, nullptr, nullptr, c.hInstance, nullptr);
    POINT p; GetCursorPos(&p);
    MONITORINFO mi{ sizeof mi }; GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi);
    SetWindowPos(win, nullptr, mi.rcWork.left + 10, mi.rcWork.top + 10, 100, 100, SWP_NOZORDER | SWP_NOACTIVATE); // take that screen's scale first
    RECT r{ 0, 0, px(win, w), px(win, h) };
    AdjustWindowRectExForDpi(&r, WS_CAPTION | WS_SYSMENU, FALSE, 0, GetDpiForWindow(win));
    int ww = r.right - r.left, hh = r.bottom - r.top;
    SetWindowPos(win, nullptr, (mi.rcWork.left + mi.rcWork.right - ww) / 2, (mi.rcWork.top + mi.rcWork.bottom - hh) / 2, ww, hh, SWP_NOZORDER);
    if (font) { DeleteObject(font); DeleteObject(titleFont); }
    font = CreateFontW(-px(win, 14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    titleFont = CreateFontW(-px(win, 21), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    return win;
}

void openSetup(HWND o) {
    owner = o;
    if (setup) { SetForegroundWindow(setup); return; }
    if (renamer) DestroyWindow(renamer);
    setup = makeWindow(L"LightIslandSetup", setupProc, L"Light Island setup", 480, 482);
    HWND h = setup;
    add(h, L"STATIC", L"Connect your Smart Life devices", 0, -1, 24, 20, 432, 30, titleFont);
    add(h, L"STATIC", L"In your project on the Tuya developer site, link your Smart Life account, then copy these two values from the Overview page.", 0, -1, 24, 56, 432, 40);
    add(h, L"BUTTON", L"Open Tuya site", WS_TABSTOP, ID_GUIDE, 24, 104, 130, 30);
    add(h, L"STATIC", L"Access ID", 0, -1, 24, 152, 120, 20);
    add(h, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, ID_ACCESS, 150, 148, 306, 28);
    add(h, L"STATIC", L"Access Secret", 0, -1, 24, 190, 120, 20);
    add(h, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, ID_SECRET, 150, 186, 306, 28);
    add(h, L"STATIC", L"Data center", 0, -1, 24, 228, 120, 20);
    HWND c = add(h, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, ID_REGION, 150, 224, 306, 260);
    for (auto& r : tuya::regions) SendMessageW(c, CB_ADDSTRING, 0, LPARAM(r.label));
    SendMessageW(c, CB_SETCURSEL, 0, 0);
    add(h, L"BUTTON", L"Connect", WS_TABSTOP | BS_DEFPUSHBUTTON, ID_CONNECT, 150, 296, 130, 32);
    add(h, L"BUTTON", L"Also control lights away from home", WS_TABSTOP | BS_AUTOCHECKBOX, ID_AWAY, 150, 260, 306, 26);
    CheckDlgButton(h, ID_AWAY, settings.away ? BST_CHECKED : BST_UNCHECKED);
    add(h, L"STATIC", L"Everything is stored encrypted on this PC. Your Tuya login is kept only for control away from home and for an IR remote.", SS_NOPREFIX, ID_STATUS, 24, 342, 432, 58);
    add(h, L"STATIC", L"", SS_ETCHEDHORZ, -1, 24, 410, 432, 2);
    add(h, L"BUTTON", L"Import devices.json…", WS_TABSTOP, ID_IMPORT, 24, 428, 170, 32);
    add(h, L"BUTTON", L"Try demo lights", WS_TABSTOP, ID_DEMO, 204, 428, 140, 32);
    ShowWindow(h, SW_SHOW); SetForegroundWindow(h);
    SetFocus(GetDlgItem(h, ID_ACCESS));
}

void openRename(HWND o, const std::string& key, const std::string& name) {
    owner = o;
    if (renamer) DestroyWindow(renamer);
    renameKey = key;
    renamer = makeWindow(L"LightIslandRename", renameProc, L"Rename switch", 320, 116);
    add(renamer, L"EDIT", wide(name).c_str(), WS_TABSTOP | ES_AUTOHSCROLL, ID_NAME, 20, 20, 280, 28);
    SendDlgItemMessageW(renamer, ID_NAME, EM_LIMITTEXT, 40, 0);
    add(renamer, L"BUTTON", L"Save", WS_TABSTOP | BS_DEFPUSHBUTTON, IDOK, 120, 64, 86, 32);
    add(renamer, L"BUTTON", L"Cancel", WS_TABSTOP, IDCANCEL, 214, 64, 86, 32);
    ShowWindow(renamer, SW_SHOW); SetForegroundWindow(renamer);
    SetFocus(GetDlgItem(renamer, ID_NAME));
    SendDlgItemMessageW(renamer, ID_NAME, EM_SETSEL, 0, -1);
}

bool dialogMessage(MSG& m) { return (setup && IsDialogMessageW(setup, &m)) || (renamer && IsDialogMessageW(renamer, &m)); }
bool dialogOpen() { return setup || renamer; }
