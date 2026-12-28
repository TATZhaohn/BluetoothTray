// BluetoothTray.cpp - tray helper: one-click connect all paired Bluetooth audio devices.
// Native Win32, no external runtime. Compile with MSVC (see build.bat).

#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <shellapi.h>
#include <string>
#include <vector>

#define IDI_APP_ICON 101

// ---- Bluetooth API structures (self-contained, no SDK header needed) ----
#pragma pack(push, 8)
typedef struct _BTH_DEVICE_INFO {
    DWORD dwSize;
    ULONGLONG Address;
    ULONG ulClassofDevice;
    BOOL fConnected;
    BOOL fRemembered;
    BOOL fAuthenticated;
    SYSTEMTIME stLastSeen;
    SYSTEMTIME stLastUsed;
    WCHAR szName[248];
} BTH_DEVICE_INFO;

typedef struct _BTH_DEVICE_SEARCH_PARAMS {
    DWORD dwSize;
    BOOL fReturnAuthenticated;
    BOOL fReturnRemembered;
    BOOL fReturnUnknown;
    BOOL fReturnConnected;
    BOOL fIssueInquiry;
    UCHAR cTimeoutMultiplier;
    HANDLE hRadio;
} BTH_DEVICE_SEARCH_PARAMS;

typedef struct _BTH_FIND_RADIO_PARAMS {
    DWORD dwSize;
} BTH_FIND_RADIO_PARAMS;
#pragma pack(pop)

typedef void* H_BTH_RADIO_FIND;
typedef void* H_BTH_DEVICE_FIND;

typedef H_BTH_RADIO_FIND(WINAPI* PFN_FindFirstRadio)(BTH_FIND_RADIO_PARAMS*, HANDLE*);
typedef H_BTH_DEVICE_FIND(WINAPI* PFN_FindFirstDevice)(BTH_DEVICE_SEARCH_PARAMS*, BTH_DEVICE_INFO*);
typedef BOOL(WINAPI* PFN_FindNextDevice)(H_BTH_DEVICE_FIND, BTH_DEVICE_INFO*);
typedef BOOL(WINAPI* PFN_FindDeviceClose)(H_BTH_DEVICE_FIND);
typedef BOOL(WINAPI* PFN_FindRadioClose)(H_BTH_RADIO_FIND);
typedef DWORD(WINAPI* PFN_GetDeviceInfo)(HANDLE, BTH_DEVICE_INFO*);
typedef DWORD(WINAPI* PFN_SetServiceState)(HANDLE, BTH_DEVICE_INFO*, const GUID*, DWORD);

static const GUID kA2dpGuid = { 0x0000110B, 0x0000, 0x1000, { 0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB } };

static HMODULE g_bthMod = nullptr;
static PFN_FindFirstRadio pFindFirstRadio = nullptr;
static PFN_FindFirstDevice pFindFirstDevice = nullptr;
static PFN_FindNextDevice pFindNextDevice = nullptr;
static PFN_FindDeviceClose pFindDeviceClose = nullptr;
static PFN_FindRadioClose pFindRadioClose = nullptr;
static PFN_GetDeviceInfo pGetDeviceInfo = nullptr;
static PFN_SetServiceState pSetServiceState = nullptr;

static bool LoadBth(void) {
    if (g_bthMod) return true;
    HMODULE h = LoadLibraryW(L"bthprops.cpl");
    if (!h) return false;
    pFindFirstRadio = (PFN_FindFirstRadio)GetProcAddress(h, "BluetoothFindFirstRadio");
    pFindFirstDevice = (PFN_FindFirstDevice)GetProcAddress(h, "BluetoothFindFirstDevice");
    pFindNextDevice = (PFN_FindNextDevice)GetProcAddress(h, "BluetoothFindNextDevice");
    pFindDeviceClose = (PFN_FindDeviceClose)GetProcAddress(h, "BluetoothFindDeviceClose");
    pFindRadioClose = (PFN_FindRadioClose)GetProcAddress(h, "BluetoothFindRadioClose");
    pGetDeviceInfo = (PFN_GetDeviceInfo)GetProcAddress(h, "BluetoothGetDeviceInfo");
    pSetServiceState = (PFN_SetServiceState)GetProcAddress(h, "BluetoothSetServiceState");
    if (!pFindFirstRadio || !pFindFirstDevice || !pFindNextDevice || !pFindDeviceClose ||
        !pFindRadioClose || !pGetDeviceInfo || !pSetServiceState) {
        return false;
    }
    g_bthMod = h;
    return true;
}

// ---- constants ----
#define WM_TRAY        (WM_APP + 100)
#define WM_CONNECT_DONE (WM_APP + 101)

#define IDM_CONNECT_ALL   1001
#define IDM_AUTOSTART     1002
#define IDM_NOTIFY        1003
#define IDM_EXIT          1004
#define IDM_MODE_ALL      1005
#define IDM_MODE_FIXED    1006
#define IDM_PICK_FIXED    1007
#define IDM_PICK_CLEAR    1098
#define IDM_PICK_DONE     1099
#define IDM_PICK_ITEM     2000

#define APP_REG_KEY    L"Software\\BluetoothTray"
#define NOTIFY_REG_VAL L"ShowNotifications"
#define MODE_REG_VAL   L"MiddleMode"
#define FIXED_REG_VAL  L"FixedDevices"

static HINSTANCE g_hInst = nullptr;
static HWND g_hwnd = nullptr;
static NOTIFYICONDATAW g_nid = {};
static HICON g_icon = nullptr;
static UINT g_taskbarCreated = 0;
static volatile LONG g_busy = 0;
static std::wstring g_lastResult;
static bool g_notify = true;
static int g_mode = 0;                              // 0 = all audio devices, 1 = fixed devices
static std::vector<ULONGLONG> g_fixedAddrs;         // up to 3 bound device addresses

// ---- helpers ----
static std::wstring JoinNames(const std::vector<std::wstring>& v) {
    std::wstring s;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) s += L"、";
        s += v[i];
    }
    return s;
}

static std::wstring Clip(const std::wstring& s, size_t maxLen) {
    if (s.size() <= maxLen) return s;
    return s.substr(0, maxLen) + L"…";
}

static void ShowBalloonRaw(const wchar_t* title, const wchar_t* text) {
    g_nid.uFlags = NIF_INFO;
    wcscpy_s(g_nid.szInfoTitle, 64, title);
    wcscpy_s(g_nid.szInfo, 256, text);
    g_nid.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static void ShowBalloon(const wchar_t* title, const wchar_t* text) {
    if (!g_notify) return;
    ShowBalloonRaw(title, text);
}

static void ShowBalloonForce(const wchar_t* title, const wchar_t* text) {
    ShowBalloonRaw(title, text);
}

static HICON GetTrayIcon(void) {
    HMODULE hinst = GetModuleHandleW(nullptr);
    HICON icon = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    if (icon) return icon;
    icon = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
    if (icon) return icon;
    HICON small = nullptr;
    if (ExtractIconExW(L"C:\\Windows\\System32\\bthprops.cpl", 0, nullptr, &small, 1) > 0 && small) {
        return small;
    }
    return LoadIconW(nullptr, IDI_APPLICATION);
}

static bool AddTrayIcon(void) {
    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(NOTIFYICONDATAW);
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = g_icon ? g_icon : GetTrayIcon();
    wcscpy_s(g_nid.szTip, 128, (g_mode == 1 && !g_fixedAddrs.empty())
        ? L"蓝牙托盘助手（中键连接固定设备）" : L"蓝牙托盘助手（中键连接全部）");
    BOOL ok = Shell_NotifyIconW(NIM_ADD, &g_nid);
    if (!ok) {
        DWORD err = GetLastError();
        wchar_t msg[256];
        swprintf_s(msg, 256, L"托盘图标注册失败（错误码 %lu）。", err);
        MessageBoxW(nullptr, msg, L"蓝牙托盘助手", MB_ICONERROR);
    }
    return ok != FALSE;
}

// ---- auto start ----
static bool IsAutoStart(void) {
    HKEY hk = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &hk) != ERROR_SUCCESS) return false;
    DWORD type = 0;
    wchar_t val[MAX_PATH] = {};
    DWORD cb = sizeof(val);
    LSTATUS st = RegQueryValueExW(hk, L"BluetoothTray", nullptr, &type, (LPBYTE)val, &cb);
    RegCloseKey(hk);
    return (st == ERROR_SUCCESS && type == REG_SZ && val[0] != 0);
}

static void ToggleAutoStart(void) {
    HKEY hk = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hk) != ERROR_SUCCESS) return;
    if (IsAutoStart()) {
        RegDeleteValueW(hk, L"BluetoothTray");
        ShowBalloon(L"蓝牙托盘助手", L"已关闭开机自动启动");
    } else {
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        RegSetValueExW(hk, L"BluetoothTray", 0, REG_SZ, (const BYTE*)exe, (DWORD)((wcslen(exe) + 1) * sizeof(wchar_t)));
        ShowBalloon(L"蓝牙托盘助手", L"已开启开机自动启动");
    }
    RegCloseKey(hk);
}

// ---- notify preference ----
static bool ReadNotifyPref(void) {
    HKEY hk = nullptr;
    DWORD val = 1, cb = sizeof(val), type = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_REG_KEY, 0, KEY_READ, &hk) == ERROR_SUCCESS) {
        RegQueryValueExW(hk, NOTIFY_REG_VAL, nullptr, &type, (LPBYTE)&val, &cb);
        RegCloseKey(hk);
    }
    return val != 0;
}

static void WriteNotifyPref(bool on) {
    HKEY hk = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_REG_KEY, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hk, nullptr) != ERROR_SUCCESS) return;
    DWORD v = on ? 1 : 0;
    RegSetValueExW(hk, NOTIFY_REG_VAL, 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
    RegCloseKey(hk);
}

static void ToggleNotify(void) {
    g_notify = !g_notify;
    WriteNotifyPref(g_notify);
    ShowBalloonForce(L"蓝牙托盘助手", g_notify ? L"已开启通知气泡" : L"已关闭通知气泡");
}

// ---- middle-button mode / fixed device preferences ----
static int ReadModePref(void) {
    HKEY hk = nullptr;
    DWORD val = 0, cb = sizeof(val), type = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_REG_KEY, 0, KEY_READ, &hk) == ERROR_SUCCESS) {
        RegQueryValueExW(hk, MODE_REG_VAL, nullptr, &type, (LPBYTE)&val, &cb);
        RegCloseKey(hk);
    }
    return val ? 1 : 0;
}

static void WriteModePref(int m) {
    HKEY hk = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_REG_KEY, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hk, nullptr) != ERROR_SUCCESS) return;
    DWORD v = (DWORD)m;
    RegSetValueExW(hk, MODE_REG_VAL, 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
    RegCloseKey(hk);
}

static std::vector<ULONGLONG> ReadFixedPref(void) {
    std::vector<ULONGLONG> v;
    HKEY hk = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_REG_KEY, 0, KEY_READ, &hk) != ERROR_SUCCESS) return v;
    wchar_t buf[512] = {};
    DWORD type = 0, cb = sizeof(buf);
    if (RegQueryValueExW(hk, FIXED_REG_VAL, nullptr, &type, (LPBYTE)buf, &cb) == ERROR_SUCCESS && type == REG_SZ) {
        wchar_t* ctx = nullptr;
        for (wchar_t* tok = wcstok_s(buf, L";", &ctx); tok; tok = wcstok_s(nullptr, L";", &ctx)) {
            ULONGLONG a = wcstoull(tok, nullptr, 16);
            if (a) v.push_back(a);
            if (v.size() >= 3) break;
        }
    }
    RegCloseKey(hk);
    return v;
}

static void WriteFixedPref(void) {
    HKEY hk = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_REG_KEY, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hk, nullptr) != ERROR_SUCCESS) return;
    std::wstring s;
    for (size_t i = 0; i < g_fixedAddrs.size(); ++i) {
        wchar_t hex[32];
        swprintf_s(hex, 32, L"%016I64X", (unsigned long long)g_fixedAddrs[i]);
        if (i) s += L";";
        s += hex;
    }
    RegSetValueExW(hk, FIXED_REG_VAL, 0, REG_SZ, (const BYTE*)s.c_str(), (DWORD)((s.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(hk);
}

// ---- bluetooth connect ----
static bool EnumerateDevices(HANDLE hRadio, std::vector<BTH_DEVICE_INFO>& out) {
    BTH_DEVICE_SEARCH_PARAMS sp = {};
    sp.dwSize = sizeof(sp);
    sp.fReturnAuthenticated = TRUE;
    sp.fReturnRemembered = TRUE;
    sp.fReturnUnknown = FALSE;
    sp.fReturnConnected = TRUE;
    sp.fIssueInquiry = FALSE;
    sp.cTimeoutMultiplier = 1;
    sp.hRadio = hRadio;

    BTH_DEVICE_INFO di = {};
    di.dwSize = sizeof(di);
    H_BTH_DEVICE_FIND f = pFindFirstDevice(&sp, &di);
    if (!f) return false;
    do {
        out.push_back(di);
    } while (pFindNextDevice(f, &di));
    pFindDeviceClose(f);
    return true;
}

static bool IsAudioDevice(const BTH_DEVICE_INFO& d) {
    return ((d.ulClassofDevice >> 8) & 0x1F) == 0x04;
}

static bool IsBoundDevice(const BTH_DEVICE_INFO& d, const std::vector<ULONGLONG>& fixedAddrs) {
    for (auto a : fixedAddrs) {
        if (a == (ULONGLONG)d.Address) return true;
    }
    return false;
}

// ---- fast path for fixed devices ----
struct FixedConn {
    HANDLE hRadio;
    BTH_DEVICE_INFO info;
    std::wstring name;
    DWORD rc;
    HANDLE hThread;
};

static DWORD WINAPI FixedConnectThread(LPVOID param) {
    FixedConn* c = (FixedConn*)param;
    c->rc = pSetServiceState(c->hRadio, &c->info, &kA2dpGuid, 1);
    if (c->rc != 0) {
        pSetServiceState(c->hRadio, &c->info, &kA2dpGuid, 0);
        c->rc = pSetServiceState(c->hRadio, &c->info, &kA2dpGuid, 1);
    }
    return 0;
}

static std::wstring DoConnectFixed(HANDLE hRadio, const std::vector<ULONGLONG>& fixedAddrs) {
    std::vector<FixedConn> pend;
    std::vector<std::wstring> already;

    // Look up only the bound addresses: no full paired-device enumeration.
    for (auto a : fixedAddrs) {
        BTH_DEVICE_INFO info = {};
        info.dwSize = sizeof(info);
        info.Address = a;
        if (pGetDeviceInfo(hRadio, &info) != ERROR_SUCCESS) continue;   // not paired / unknown
        std::wstring name = info.szName[0] ? info.szName : L"(无名)";
        if (info.fConnected) { already.push_back(name); continue; }
        FixedConn fc = {};
        fc.hRadio = hRadio;
        fc.info = info;
        fc.name = name;
        fc.rc = 1;
        pend.push_back(fc);
    }

    // Kick off every bound device at once (up to 3) instead of one by one.
    for (auto& c : pend) {
        c.hThread = CreateThread(nullptr, 0, FixedConnectThread, &c, 0, nullptr);
    }
    for (auto& c : pend) {
        if (c.hThread) {
            WaitForSingleObject(c.hThread, 15000);
            CloseHandle(c.hThread);
        }
    }

    std::vector<ULONGLONG> reqAddrs;
    std::vector<std::wstring> reqNames;
    for (auto& c : pend) {
        if (c.rc == 0) { reqAddrs.push_back((ULONGLONG)c.info.Address); reqNames.push_back(c.name); }
    }

    auto isConn = [&](ULONGLONG a) -> bool {
        BTH_DEVICE_INFO t = {};
        t.dwSize = sizeof(t);
        t.Address = a;
        return pGetDeviceInfo(hRadio, &t) == ERROR_SUCCESS && t.fConnected;
    };

    std::vector<bool> conn(reqAddrs.size(), false);
    if (!reqAddrs.empty()) {
        // Poll only the bound addresses (cheap lookups), 50 ms granularity.
        for (int iter = 0; iter < 60; ++iter) {
            int done = 0;
            for (size_t k = 0; k < reqAddrs.size(); ++k) {
                if (!conn[k]) conn[k] = isConn(reqAddrs[k]);
                if (conn[k]) ++done;
            }
            if (done == (int)reqAddrs.size()) break;
            Sleep(50);
        }
    }

    int nowConnected = 0, notInRange = 0;
    std::vector<std::wstring> connNames, waitNames;
    for (size_t k = 0; k < reqNames.size(); ++k) {
        if (conn[k]) { nowConnected++; connNames.push_back(reqNames[k]); }
        else { notInRange++; waitNames.push_back(reqNames[k]); }
    }

    std::wstring result;
    if (!already.empty()) result += L"已连接：" + JoinNames(already);
    if (nowConnected > 0) {
        if (!result.empty()) result += L"；";
        result += L"新连接 " + std::to_wstring(nowConnected) + L" 台：" + JoinNames(connNames);
    }
    if (notInRange > 0) {
        if (!result.empty()) result += L"；";
        result += L"不在范围 " + std::to_wstring(notInRange) + L" 台：" + JoinNames(waitNames);
    }
    if (result.empty()) result = L"绑定的固定设备都不在范围内";
    return Clip(result, 200);
}

static std::wstring DoConnect(int mode, const std::vector<ULONGLONG>& fixedAddrs) {
    if (!LoadBth()) return L"无法加载蓝牙接口（bthprops.cpl）";

    BTH_FIND_RADIO_PARAMS rp = {};
    rp.dwSize = sizeof(rp);
    HANDLE hRadio = nullptr;
    H_BTH_RADIO_FIND rf = pFindFirstRadio(&rp, &hRadio);
    if (!rf || !hRadio) {
        if (rf) pFindRadioClose(rf);
        return L"没有找到蓝牙适配器（蓝牙可能已关闭）";
    }

    if (mode == 1 && !fixedAddrs.empty()) {
        std::wstring r = DoConnectFixed(hRadio, fixedAddrs);
        pFindRadioClose(rf);
        return r;
    }

    std::vector<BTH_DEVICE_INFO> devs;
    if (!EnumerateDevices(hRadio, devs) || devs.empty()) {
        pFindRadioClose(rf);
        return L"没有找到已配对的蓝牙设备";
    }

    bool all = (mode == 0);
    std::vector<std::wstring> requested, already, waitNames, connNames;
    for (auto& d : devs) {
        std::wstring name = d.szName[0] ? d.szName : L"(无名)";
        if (all) {
            if (!IsAudioDevice(d)) continue;
        } else {
            if (!IsBoundDevice(d, fixedAddrs)) continue;   // fixed mode: never touch unbound devices
        }
        if (d.fConnected) {
            already.push_back(name);
            continue;
        }

        BTH_DEVICE_INFO info = d;
        pGetDeviceInfo(hRadio, &info);
        DWORD rc = pSetServiceState(hRadio, &info, &kA2dpGuid, 1);
        if (rc != 0) {
            pSetServiceState(hRadio, &info, &kA2dpGuid, 0);
            rc = pSetServiceState(hRadio, &info, &kA2dpGuid, 1);
        }
        if (rc == 0) requested.push_back(name);
    }

    std::vector<BTH_DEVICE_INFO> after;
    if (!requested.empty()) {
        auto countConnected = [&](const std::vector<BTH_DEVICE_INFO>& v) {
            int c = 0;
            for (auto& nm : requested) {
                for (auto& a : v) {
                    std::wstring an = a.szName[0] ? a.szName : L"(无名)";
                    if (an == nm && a.fConnected) { c++; break; }
                }
            }
            return c;
        };
        // Poll instead of a fixed 3s wait: report as soon as the link is up.
        for (int i = 0; i < 30; ++i) {
            Sleep(100);
            after.clear();
            EnumerateDevices(hRadio, after);
            if (countConnected(after) >= (int)requested.size()) break;
        }
    }
    if (after.empty()) EnumerateDevices(hRadio, after);
    auto isConnected = [&after](const std::wstring& nm) -> bool {
        for (auto& a : after) {
            std::wstring an = a.szName[0] ? a.szName : L"(无名)";
            if (an == nm) return a.fConnected != FALSE;
        }
        return false;
    };

    int nowConnected = 0, notInRange = 0;
    for (auto& nm : requested) {
        if (isConnected(nm)) { nowConnected++; connNames.push_back(nm); }
        else { notInRange++; waitNames.push_back(nm); }
    }

    std::wstring result;
    if (!already.empty()) {
        result += L"已连接：" + JoinNames(already);
    }
    if (nowConnected > 0) {
        if (!result.empty()) result += L"；";
        result += L"新连接 " + std::to_wstring(nowConnected) + L" 台：" + JoinNames(connNames);
    }
    if (notInRange > 0) {
        if (!result.empty()) result += L"；";
        result += L"不在范围 " + std::to_wstring(notInRange) + L" 台：" + JoinNames(waitNames);
    }
    if (result.empty()) {
        result = (all || fixedAddrs.empty()) ? L"没有设备连上" : L"绑定的固定设备都不在范围内";
    }

    pFindRadioClose(rf);
    return Clip(result, 200);
}

static DWORD WINAPI ConnectThread(LPVOID param) {
    int mode = (int)(INT_PTR)param;
    std::vector<ULONGLONG> addrs = g_fixedAddrs;   // snapshot: main thread may edit later
    std::wstring result = DoConnect(mode, addrs);
    g_lastResult = result;
    PostMessageW(g_hwnd, WM_CONNECT_DONE, 0, 0);
    InterlockedExchange(&g_busy, 0);
    return 0;
}

static void StartConnect(bool all) {
    if (InterlockedCompareExchange(&g_busy, 1, 0) != 0) {
        ShowBalloon(L"蓝牙托盘助手", L"正在连接中，请稍候…");
        return;
    }
    if (!all && g_fixedAddrs.empty()) {
        all = true;   // fixed mode but nothing bound: fall back to all audio devices
    }
    int mode = all ? 0 : 1;
    ShowBalloon(L"蓝牙托盘助手", mode == 0 ? L"正在尝试连接所有已配对音频设备…" : L"正在尝试连接绑定的固定设备…");
    CreateThread(nullptr, 0, ConnectThread, (LPVOID)(INT_PTR)mode, 0, nullptr);
}

static void StartConnectByMode(void) {
    bool all = (g_mode == 0) || g_fixedAddrs.empty();
    StartConnect(all);
}

// ---- menu ----
static void ShowFixedDevicePicker(void) {
    if (!LoadBth()) { ShowBalloonForce(L"蓝牙托盘助手", L"无法加载蓝牙接口"); return; }
    BTH_FIND_RADIO_PARAMS rp = {};
    rp.dwSize = sizeof(rp);
    HANDLE hRadio = nullptr;
    H_BTH_RADIO_FIND rf = pFindFirstRadio(&rp, &hRadio);
    if (!rf || !hRadio) {
        if (rf) pFindRadioClose(rf);
        ShowBalloonForce(L"蓝牙托盘助手", L"没有找到蓝牙适配器（蓝牙可能已关闭）");
        return;
    }
    std::vector<BTH_DEVICE_INFO> devs;
    EnumerateDevices(hRadio, devs);
    pFindRadioClose(rf);
    if (devs.empty()) { ShowBalloonForce(L"蓝牙托盘助手", L"没有找到已配对的蓝牙设备"); return; }

    while (true) {
        HMENU m = CreatePopupMenu();
        for (size_t i = 0; i < devs.size(); ++i) {
            bool sel = IsBoundDevice(devs[i], g_fixedAddrs);
            std::wstring name = devs[i].szName[0] ? devs[i].szName : L"(无名)";
            wchar_t label[300];
            swprintf_s(label, 300, L"%s  [%012I64X]", name.c_str(),
                (unsigned long long)((ULONGLONG)devs[i].Address & 0xFFFFFFFFFFFFULL));
            AppendMenuW(m, MF_STRING | (sel ? MF_CHECKED : 0), (UINT)(IDM_PICK_ITEM + i), label);
        }
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, IDM_PICK_CLEAR, L"清空绑定");
        AppendMenuW(m, MF_STRING, IDM_PICK_DONE, L"完成（最多绑定 3 个）");

        POINT pt;
        GetCursorPos(&pt);
        SetForegroundWindow(g_hwnd);
        int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwnd, nullptr);
        DestroyMenu(m);
        if (cmd == 0 || cmd == IDM_PICK_DONE) break;
        if (cmd == IDM_PICK_CLEAR) {
            g_fixedAddrs.clear();
            WriteFixedPref();
            continue;
        }
        if (cmd >= IDM_PICK_ITEM && cmd < IDM_PICK_ITEM + (int)devs.size()) {
            size_t idx = (size_t)(cmd - IDM_PICK_ITEM);
            ULONGLONG addr = (ULONGLONG)devs[idx].Address;
            bool found = false;
            for (size_t k = 0; k < g_fixedAddrs.size(); ++k) {
                if (g_fixedAddrs[k] == addr) { g_fixedAddrs.erase(g_fixedAddrs.begin() + k); found = true; break; }
            }
            if (!found) {
                if (g_fixedAddrs.size() >= 3) {
                    ShowBalloonForce(L"蓝牙托盘助手", L"最多只能绑定 3 个设备");
                } else {
                    g_fixedAddrs.push_back(addr);
                }
            }
            WriteFixedPref();
        }
    }
    wchar_t done[128];
    if (g_fixedAddrs.empty()) {
        wcscpy_s(done, 128, L"固定设备已清空（中键会按全部音频设备连接）");
    } else {
        swprintf_s(done, 128, L"已绑定 %u 个固定设备", (unsigned)g_fixedAddrs.size());
    }
    ShowBalloonForce(L"蓝牙托盘助手", done);
}

static void ShowContextMenu(void) {
    HMENU m = CreatePopupMenu();
    HMENU modeMenu = CreatePopupMenu();
    AppendMenuW(modeMenu, MF_STRING, IDM_MODE_ALL, L"全部蓝牙音频设备（当前逻辑）");
    AppendMenuW(modeMenu, MF_STRING, IDM_MODE_FIXED, L"固定设备");
    CheckMenuRadioItem(modeMenu, IDM_MODE_ALL, IDM_MODE_FIXED, g_mode == 0 ? IDM_MODE_ALL : IDM_MODE_FIXED, MF_BYCOMMAND);

    wchar_t pickText[64];
    swprintf_s(pickText, 64, L"绑定固定设备…（已选 %u）", (unsigned)g_fixedAddrs.size());

    AppendMenuW(m, MF_STRING, IDM_CONNECT_ALL, L"连接全部蓝牙音频设备");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)modeMenu, L"中键连接方式");
    AppendMenuW(m, MF_STRING, IDM_PICK_FIXED, pickText);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (IsAutoStart() ? MF_CHECKED : 0), IDM_AUTOSTART, L"开机自动启动");
    AppendMenuW(m, MF_STRING | (g_notify ? MF_CHECKED : 0), IDM_NOTIFY, L"显示通知气泡");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, IDM_EXIT, L"退出");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwnd, nullptr);
    DestroyMenu(m);
    if (cmd) {
        switch (cmd) {
        case IDM_CONNECT_ALL: StartConnect(true); break;
        case IDM_MODE_ALL:
            g_mode = 0;
            WriteModePref(0);
            ShowBalloon(L"蓝牙托盘助手", L"中键连接方式：全部蓝牙音频设备");
            break;
        case IDM_MODE_FIXED:
            g_mode = 1;
            WriteModePref(1);
            if (g_fixedAddrs.empty()) {
                ShowBalloon(L"蓝牙托盘助手", L"中键连接方式：固定设备（尚未绑定设备，请先选择）");
            } else {
                ShowBalloon(L"蓝牙托盘助手", L"中键连接方式：固定设备");
            }
            break;
        case IDM_PICK_FIXED: ShowFixedDevicePicker(); break;
        case IDM_AUTOSTART: ToggleAutoStart(); break;
        case IDM_NOTIFY: ToggleNotify(); break;
        case IDM_EXIT: DestroyWindow(g_hwnd); break;
        }
    }
}

// ---- window proc ----
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TRAY) {
        if (LOWORD(lp) == WM_MBUTTONUP) {
            StartConnectByMode();
        } else if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_RBUTTONUP) {
            ShowContextMenu();
        }
        return 0;
    }
    switch (msg) {
    case WM_CONNECT_DONE:
        ShowBalloon(L"蓝牙连接结果", g_lastResult.c_str());
        return 0;
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    if (g_taskbarCreated && msg == g_taskbarCreated) {
        AddTrayIcon();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int) {
    HANDLE mtx = CreateMutexW(nullptr, TRUE, L"Local\\BluetoothTray_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        return 0;
    }
    g_hInst = hInstance;

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = L"BluetoothTrayWnd";
    RegisterClassExW(&wc);

    g_hwnd = CreateWindowExW(0, L"BluetoothTrayWnd", L"BluetoothTray", WS_OVERLAPPEDWINDOW,
        0, 0, 0, 0, nullptr, nullptr, hInstance, nullptr);
    if (!g_hwnd) return 1;

    g_icon = GetTrayIcon();
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_notify = ReadNotifyPref();
    g_mode = ReadModePref();
    g_fixedAddrs = ReadFixedPref();
    if (AddTrayIcon()) {
        if (g_mode == 1 && !g_fixedAddrs.empty()) {
            ShowBalloon(L"蓝牙托盘助手", L"已启动：中键单击托盘图标即可连接绑定的固定设备");
        } else {
            ShowBalloon(L"蓝牙托盘助手", L"已启动：中键单击托盘图标即可连接全部蓝牙音频设备");
        }
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    if (g_icon) DestroyIcon(g_icon);
    return 0;
}
