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

#define APP_REG_KEY    L"Software\\BluetoothTray"
#define NOTIFY_REG_VAL L"ShowNotifications"

static HINSTANCE g_hInst = nullptr;
static HWND g_hwnd = nullptr;
static NOTIFYICONDATAW g_nid = {};
static HICON g_icon = nullptr;
static UINT g_taskbarCreated = 0;
static volatile LONG g_busy = 0;
static std::wstring g_lastResult;
static bool g_notify = true;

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
    wcscpy_s(g_nid.szTip, 128, L"蓝牙托盘助手（中键连接全部）");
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

static std::wstring DoConnect(bool allAudio) {
    if (!LoadBth()) return L"无法加载蓝牙接口（bthprops.cpl）";

    BTH_FIND_RADIO_PARAMS rp = {};
    rp.dwSize = sizeof(rp);
    HANDLE hRadio = nullptr;
    H_BTH_RADIO_FIND rf = pFindFirstRadio(&rp, &hRadio);
    if (!rf || !hRadio) {
        if (rf) pFindRadioClose(rf);
        return L"没有找到蓝牙适配器（蓝牙可能已关闭）";
    }

    std::vector<BTH_DEVICE_INFO> devs;
    if (!EnumerateDevices(hRadio, devs) || devs.empty()) {
        pFindRadioClose(rf);
        return L"没有找到已配对的蓝牙设备";
    }

    std::vector<std::wstring> requested, already, skipped, failed;
    for (auto& d : devs) {
        std::wstring name = d.szName[0] ? d.szName : L"(无名)";
        ULONG major = (d.ulClassofDevice >> 8) & 0x1F;
        bool isAudio = (major == 0x04);

        if (d.fConnected) {
            already.push_back(name);
            continue;
        }
        if (!allAudio) {
            if (wcsstr(name.c_str(), L"XM6") == nullptr) continue;
        } else if (!isAudio) {
            skipped.push_back(name);
            continue;
        }

        BTH_DEVICE_INFO info = d;
        pGetDeviceInfo(hRadio, &info);
        DWORD rc = pSetServiceState(hRadio, &info, &kA2dpGuid, 1);
        if (rc != 0) {
            pSetServiceState(hRadio, &info, &kA2dpGuid, 0);
            rc = pSetServiceState(hRadio, &info, &kA2dpGuid, 1);
        }
        if (rc == 0) {
            requested.push_back(name);
        } else {
            failed.push_back(name);
        }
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
    std::vector<std::wstring> connNames, waitNames;
    for (auto& nm : requested) {
        if (isConnected(nm)) { nowConnected++; connNames.push_back(nm); }
        else { notInRange++; waitNames.push_back(nm); }
    }

    std::wstring result;
    if (allAudio) {
        if (nowConnected > 0) {
            result += L"已连接 " + std::to_wstring(nowConnected) + L" 台：" + JoinNames(connNames);
        } else {
            result += L"没有设备连上";
        }
        if (notInRange > 0) {
            result += L"；不在范围 " + std::to_wstring(notInRange) + L" 台：" + JoinNames(waitNames);
        }
    } else {
        if (requested.empty()) {
            result = L"没有找到 XM6 设备（未配对？）";
        } else if (nowConnected > 0) {
            result = L"已连接 WF-1000XM6";
        } else {
            result = L"已请求连接 XM6，但没收到响应（可能不在范围内）";
        }
    }

    (void)already;
    (void)skipped;
    pFindRadioClose(rf);
    return Clip(result, 200);
}

static DWORD WINAPI ConnectThread(LPVOID param) {
    bool all = (param != nullptr);
    std::wstring result = DoConnect(all);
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
    ShowBalloon(L"蓝牙托盘助手", all ? L"正在尝试连接所有已配对音频设备…" : L"正在尝试连接 XM6…");
    CreateThread(nullptr, 0, ConnectThread, all ? (LPVOID)1 : nullptr, 0, nullptr);
}

// ---- menu ----
static void ShowContextMenu(void) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, IDM_CONNECT_ALL, L"连接全部蓝牙音频设备");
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
            StartConnect(true);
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
    if (AddTrayIcon()) {
        ShowBalloon(L"蓝牙托盘助手", L"已启动：中键单击托盘图标即可连接全部蓝牙音频设备（看不到图标就点任务栏 ^ 展开）");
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
