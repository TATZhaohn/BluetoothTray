// BluetoothTray.cpp - tray helper: one-click connect all paired Bluetooth audio devices.
// Native Win32, no external runtime. Compile with MSVC (see build.bat).

#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <mmdeviceapi.h>
#include <devicetopology.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <wrl/client.h>
#include <cstdio>
using Microsoft::WRL::ComPtr;
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"uuid.lib")
#pragma comment(lib,"ksuser.lib")
#undef small
#include <algorithm>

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
static HMODULE g_bthMod = nullptr;
static PFN_FindFirstRadio pFindFirstRadio = nullptr;
static PFN_FindFirstDevice pFindFirstDevice = nullptr;
static PFN_FindNextDevice pFindNextDevice = nullptr;
static PFN_FindDeviceClose pFindDeviceClose = nullptr;
static PFN_FindRadioClose pFindRadioClose = nullptr;
static DWORD (WINAPI *getInfo)(HANDLE,BTH_DEVICE_INFO*)=nullptr;
static bool LoadBth(void) {
    if (g_bthMod) return true;
    HMODULE h = LoadLibraryExW(L"bthprops.cpl", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!h) return false;
    pFindFirstRadio = (PFN_FindFirstRadio)GetProcAddress(h, "BluetoothFindFirstRadio");
    pFindFirstDevice = (PFN_FindFirstDevice)GetProcAddress(h, "BluetoothFindFirstDevice");
    pFindNextDevice = (PFN_FindNextDevice)GetProcAddress(h, "BluetoothFindNextDevice");
    pFindDeviceClose = (PFN_FindDeviceClose)GetProcAddress(h, "BluetoothFindDeviceClose");
    pFindRadioClose = (PFN_FindRadioClose)GetProcAddress(h, "BluetoothFindRadioClose");
    getInfo=reinterpret_cast<decltype(getInfo)>(GetProcAddress(h,"BluetoothGetDeviceInfo"));
    if (!pFindFirstRadio || !pFindFirstDevice || !pFindNextDevice || !pFindDeviceClose ||
        !pFindRadioClose) {
        FreeLibrary(h); return false;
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
static HICON lightIcon = nullptr;
static HICON greenIcon=nullptr, redIcon=nullptr;
static bool light=false, indicating=false, succeeded=false;
static bool greenPending=false;
static HICON CurrentIcon() {
    if (!light) return g_icon;
    return indicating || greenPending ? lightIcon : (succeeded ? greenIcon : redIcon);
}
static constexpr UINT_PTR flashTimer=42;
static int ticksLeft=0;
static void SetLight(bool on) {
    light=on;
    if (!g_hwnd || !lightIcon) return;
    g_nid.uFlags=NIF_ICON;
    g_nid.hIcon=CurrentIcon();
    Shell_NotifyIconW(NIM_MODIFY,&g_nid);
}
static void BeginIndicator() {
    if (indicating) return;
    if (ticksLeft && g_hwnd) KillTimer(g_hwnd,flashTimer);
    ticksLeft=0;
    greenPending=false;
    indicating=true;
    SetLight(true);
}
static constexpr UINT greenDelayMs=500, flashMs=250;
static void ArmFlash(UINT ms) {
    if (g_hwnd && !SetTimer(g_hwnd,flashTimer,ms,nullptr)) {
        greenPending=false; ticksLeft=0; SetLight(false);
    }
}
static void EndIndicator(bool ok) {
    if (!indicating) return;
    succeeded=ok;
    indicating=false;
    greenPending=ok;
    ticksLeft=7;
    SetLight(true);
    ArmFlash(ok ? greenDelayMs : flashMs);
}
static void FlashTick() {
    if (!ticksLeft || indicating) return;
    if (greenPending) {
        greenPending=false;
        SetLight(true);
        ArmFlash(flashMs);
        return;
    }
    SetLight((--ticksLeft & 1)!=0);
    if (!ticksLeft && g_hwnd) KillTimer(g_hwnd,flashTimer);
}
static UINT g_taskbarCreated = 0;
static bool g_notify = true;
static int g_mode = 0;                              // 0 = all audio devices, 1 = fixed devices
static std::vector<ULONGLONG> g_fixedAddrs;         // single binding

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
    g_nid.hIcon = CurrentIcon() ? CurrentIcon() : GetTrayIcon();
    wcscpy_s(g_nid.szTip, 128, (g_mode == 1)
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
        buf[511] = 0;
        wchar_t* ctx = nullptr;
        for (wchar_t* tok = wcstok_s(buf, L";", &ctx); tok; tok = wcstok_s(nullptr, L";", &ctx)) {
            ULONGLONG a = wcstoull(tok, nullptr, 16);
            if (a && a <= 0xFFFFFFFFFFFFULL && std::find(v.begin(),v.end(),a)==v.end()) v.push_back(a);
            if (!v.empty()) break;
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

static HRESULT AudioRequest(ULONGLONG addr, bool probe, bool checkOnly=false) {
    ComPtr<IMMDeviceEnumerator> api;
    HRESULT hr=CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&api));
    if(FAILED(hr)) return hr;
    ComPtr<IMMDeviceCollection> devices;
    hr=api->EnumAudioEndpoints(eRender,checkOnly ? DEVICE_STATE_ACTIVE : DEVICE_STATE_UNPLUGGED|DEVICE_STATE_ACTIVE,&devices);
    if(FAILED(hr)) return hr;
    UINT n=0; devices->GetCount(&n);
    wchar_t key[16]; swprintf_s(key,L"%012llx",addr);
    for(UINT i=0;i<n;i++){
        ComPtr<IMMDevice> ep,filter;
        ComPtr<IDeviceTopology> topo;
        ComPtr<IConnector> pin;
        LPWSTR raw=nullptr;
        if(FAILED(devices->Item(i,&ep)) || FAILED(ep->Activate(__uuidof(IDeviceTopology),CLSCTX_ALL,nullptr,(void**)topo.GetAddressOf())) || FAILED(topo->GetConnector(0,&pin)) || FAILED(pin->GetDeviceIdConnectedTo(&raw))) continue;
        std::wstring id(raw); CoTaskMemFree(raw);
        std::wstring lower=id; CharLowerBuffW(lower.data(),(DWORD)lower.size());
        bool match=lower.find(L"bth")!=std::wstring::npos && lower.find(key)!=std::wstring::npos;
        if(probe) wprintf(L"endpoint %u bth=%d match=%d\n",i,lower.find(L"bth")!=std::wstring::npos,match);
        if(!match) continue;
        DWORD state=0;
        if(FAILED(ep->GetState(&state))) continue;
        if(state==DEVICE_STATE_ACTIVE) return S_FALSE;
        if(checkOnly || FAILED(api->GetDevice(id.c_str(),&filter))) continue;
        ComPtr<IKsControl> ks;
        hr=filter->Activate(__uuidof(IKsControl),CLSCTX_ALL,nullptr,(void**)ks.GetAddressOf());
        if(FAILED(hr)) return hr;
        if(probe) return S_OK;
        KSPROPERTY p={KSPROPSETID_BtAudio,KSPROPERTY_ONESHOT_RECONNECT,KSPROPERTY_TYPE_GET}; DWORD bytes=0;
        return ks->KsProperty(&p,sizeof(p),nullptr,0,&bytes);
    }
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

struct RadioOwner {
    HANDLE radio;
    H_BTH_RADIO_FIND search;
    ~RadioOwner() { if (radio) CloseHandle(radio); if (search) pFindRadioClose(search); }
};
static std::vector<ULONGLONG> AudioTargets(const std::vector<BTH_DEVICE_INFO>& devices) {
    std::vector<ULONGLONG> out;
    for (const auto& d : devices) {
        if (!d.Address || !IsAudioDevice(d) || !(d.fRemembered || d.fAuthenticated)) continue;
        // A Bluetooth link alone does not imply that the playback endpoint is active.
        if (std::find(out.begin(),out.end(),d.Address)==out.end()) out.push_back(d.Address);
    }
    return out;
}

// Fixed mode queues one independent job per address, without discovery.
struct Job {
    ULONGLONG address;
    bool notify;
    HWND window;
    std::wstring result;
    bool fixedOnly=false;
    bool ready=false;
    bool observeOnly=false;
    LONG stop=0;
};
struct Discovery : Job { std::vector<ULONGLONG> targets,existing; };
static bool IsPlayingEndpointReady(ULONGLONG addr) {
    return AudioRequest(addr,false,true)==S_FALSE;
}
static Discovery* discoveryPending=nullptr;
static std::vector<Job*> active;
static bool CanStart(ULONGLONG address) {
    if (discoveryPending) return false;
    for (auto running : active) if (!address || address == running->address) return false;
    return true;
}
static void DiscoverAudio(Discovery& job) {
    BTH_FIND_RADIO_PARAMS rp = {sizeof(rp)};
    HANDLE radio=nullptr;
    auto search=pFindFirstRadio(&rp,&radio);
    RadioOwner owner{radio,search};
    if (!radio || !search) { job.result=L"没有找到蓝牙适配器"; return; }
    std::vector<BTH_DEVICE_INFO> devices;
    EnumerateDevices(radio,devices);
    job.targets=AudioTargets(devices);
    for (const auto& d:devices) if (d.fConnected) job.existing.push_back(d.Address);
    if (job.targets.empty()) job.result=L"没有找到已配对的蓝牙音频设备";
}
static DWORD WINAPI DiscoveryWorker(void* arg) {
    auto& job = *static_cast<Discovery*>(arg);
    DiscoverAudio(job);
    if (job.address && std::find(job.existing.begin(),job.existing.end(),job.address)!=job.existing.end()) job.ready=true;
    if (!job.ready && job.address && SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) {
        job.ready=IsPlayingEndpointReady(job.address);
        CoUninitialize();
    }
    PostMessageW(job.window,WM_CONNECT_DONE,1,LPARAM(arg));
    return 0;
}
// The driver may block beyond the observation window. Never borrow the UI job here.
static DWORD WINAPI SendRequest(void* arg) {
    auto addr=ULONGLONG(ULONG_PTR(arg));
    if (SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) {
        AudioRequest(addr,false);
        CoUninitialize();
    }
    return 0;
}
template<class Ready,class Pause>
static bool ObserveReady(Ready ready, Pause pause, LONG* stop=nullptr, DWORD duration=6000) {
    ULONGLONG until=GetTickCount64()+duration;
    do {
        pause();
        if (stop && InterlockedCompareExchange(stop,0,0)) return false;
        if (ready()) return true;
    } while (GetTickCount64()<until);
    return false;
}
struct LinkWatch {
    ULONGLONG address;
    HANDLE stop,ready;
    bool wasDown;
    Job* job;
};
static bool NewLink(bool& wasDown,bool connected) {
    if (!connected) wasDown=true;
    return connected && wasDown;
}
static DWORD WINAPI WatchLink(void* arg) {
    auto& watch=*static_cast<LinkWatch*>(arg);
    HANDLE radio=nullptr;
    BTH_FIND_RADIO_PARAMS rp={sizeof(rp)};
    auto search=pFindFirstRadio(&rp,&radio);
    RadioOwner owner{radio,search};
    if (!radio || !search) return 0;
    do {
        BTH_DEVICE_INFO info={}; info.dwSize=sizeof(info); info.Address=watch.address;
        if (getInfo(radio,&info)==ERROR_SUCCESS) {
            if (NewLink(watch.wasDown,info.fConnected!=FALSE)) {
                PostMessageW(watch.job->window,WM_CONNECT_DONE,2,LPARAM(watch.job));
                SetEvent(watch.ready); break;
            }
        }
    } while (WaitForSingleObject(watch.stop,60)==WAIT_TIMEOUT);
    return 0;
}
static DWORD WINAPI ConnectWorker(void* arg) {
    auto& job = *static_cast<Job*>(arg);
    HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if (SUCCEEDED(hr)) {
        bool already=IsPlayingEndpointReady(job.address);
        job.ready=already && (job.fixedOnly || job.observeOnly);
        if (job.ready) PostMessageW(job.window,WM_CONNECT_DONE,2,LPARAM(arg));
        if (!already && !InterlockedCompareExchange(&job.stop,0,0)) {
            LinkWatch watch{job.address,CreateEventW(nullptr,TRUE,FALSE,nullptr),CreateEventW(nullptr,TRUE,FALSE,nullptr),!job.fixedOnly && !job.observeOnly,&job};
            HANDLE monitor=nullptr;
            if (getInfo && watch.stop && watch.ready) monitor=CreateThread(nullptr,0,WatchLink,&watch,0,nullptr);
            HANDLE request=job.observeOnly ? nullptr : CreateThread(nullptr,0,SendRequest,(void*)ULONG_PTR(job.address),0,nullptr);
            if (request || job.observeOnly) {
                ULONGLONG start=GetTickCount64(),nextAudio=start+180;
                DWORD limit=job.fixedOnly?6000:15000;
                do {
                    if (monitor ? WaitForSingleObject(watch.ready,60)==WAIT_OBJECT_0 : (Sleep(60),false)) { job.ready=true; break; }
                    if (InterlockedCompareExchange(&job.stop,0,0)) break;
                    if (GetTickCount64()>=nextAudio) {
                        if (IsPlayingEndpointReady(job.address)) {
                            job.ready=true;
                            PostMessageW(job.window,WM_CONNECT_DONE,2,LPARAM(arg));
                            break;
                        }
                        nextAudio=GetTickCount64()+250;
                    }
                } while(GetTickCount64()-start<limit);
                if (request) CloseHandle(request);
            }
            if (monitor) {
                SetEvent(watch.stop); WaitForSingleObject(monitor,INFINITE); CloseHandle(monitor);
                if (WaitForSingleObject(watch.ready,0)==WAIT_OBJECT_0) job.ready=true;
            }
            if(watch.stop) CloseHandle(watch.stop);
            if(watch.ready) CloseHandle(watch.ready);
        }
        CoUninitialize();
    }
    PostMessageW(job.window,WM_CONNECT_DONE,0,LPARAM(arg));
    return 0;
}
static bool StartOne(ULONGLONG addr, bool fixedOnly=false, bool observeOnly=false) {
    if (!addr || !CanStart(addr)) return false;
    Job* job=new Job{addr,g_notify,g_hwnd};
    job->fixedOnly=fixedOnly;
    job->observeOnly=observeOnly;
    active.push_back(job);
    if (!QueueUserWorkItem(ConnectWorker,job,WT_EXECUTELONGFUNCTION)) {
        active.pop_back(); delete job;
        ShowBalloon(L"蓝牙托盘助手",L"无法启动连接任务");
        return false;
    }
    BeginIndicator();
    return true;
}
static void CompleteRound(bool ok) {
    if (!indicating) return;
    EndIndicator(ok);
    ShowBalloon(L"蓝牙连接结果",ok ? L"蓝牙音频设备已连接" : L"未确认有新设备连接成功");
}
static void StartAll(ULONGLONG recheck=0) {
    BeginIndicator();
    if (LoadBth()) {
        discoveryPending=new Discovery{};
        discoveryPending->address=recheck;
        discoveryPending->window=g_hwnd;
        if (QueueUserWorkItem(DiscoveryWorker,discoveryPending,WT_EXECUTELONGFUNCTION)) return;
        delete discoveryPending; discoveryPending=nullptr;
    }
    CompleteRound(false);
}
static void StartConnect(bool all) {
    LoadBth();
    if (!CanStart(0)) { ShowBalloon(L"蓝牙托盘助手",L"仍有连接请求正在处理中"); return; }
    if (all) StartAll();
    else if (g_fixedAddrs.empty()) ShowBalloonForce(L"蓝牙托盘助手",L"请先右键绑定一台固定设备");
    else if (!StartOne(g_fixedAddrs.front(),true)) StartAll();
}
static void RefreshTip() {
    g_nid.uFlags=NIF_TIP;
    wcscpy_s(g_nid.szTip,g_mode ? L"蓝牙托盘助手（中键直连固定设备）" : L"蓝牙托盘助手（中键连接全部）");
    Shell_NotifyIconW(NIM_MODIFY,&g_nid);
}
// ---- menu ----
struct BindingMenu {
    HMENU handle;
    std::vector<BTH_DEVICE_INFO> devices;
    bool loaded=false;
};
static BindingMenu* popup=nullptr;
static void PopulateBindings(BindingMenu& picker) {
    HMENU m=picker.handle;
    DeleteMenu(m,0,MF_BYPOSITION);
    picker.loaded=true;
    auto& devices=picker.devices;
    if (devices.empty()) AppendMenuW(m,MF_GRAYED,0,L"未找到已配对的音频设备");
    for (size_t i=0;i<devices.size();++i) {
        const auto& d=devices[i];
        std::wstring name=d.szName[0]?d.szName:L"(无名)";
        for(size_t pos=0;(pos=name.find(L'&',pos))!=std::wstring::npos;pos+=2) name.insert(pos,L"&");
        wchar_t suffix[32]; swprintf_s(suffix,L"  [%012llX]",d.Address);
        AppendMenuW(m,MF_STRING,IDM_PICK_ITEM+i,(name+suffix).c_str());
        if (IsBoundDevice(d,g_fixedAddrs)) CheckMenuRadioItem(m,(UINT)i,(UINT)i,(UINT)i,MF_BYPOSITION);
    }
    AppendMenuW(m,MF_SEPARATOR,0,nullptr);
    AppendMenuW(m,g_fixedAddrs.empty()?MF_GRAYED:MF_STRING,IDM_PICK_CLEAR,L"取消绑定");
}
static void LoadBindings(BindingMenu& picker) {
    if(LoadBth()) {
        BTH_FIND_RADIO_PARAMS rp={sizeof(rp)};
        HANDLE radio=nullptr;
        auto search=pFindFirstRadio(&rp,&radio);
        RadioOwner owner{radio,search};
        auto& devs=picker.devices;
        if(search && radio) EnumerateDevices(radio,devs);
        devs.erase(std::remove_if(devs.begin(),devs.end(),[](const auto& d){return !IsAudioDevice(d) && !IsBoundDevice(d,g_fixedAddrs);}),devs.end());
    }
    PopulateBindings(picker);
}

static HMENU CreateModeMenu() {
    HMENU modeMenu = CreatePopupMenu();
    AppendMenuW(modeMenu, MF_STRING, IDM_MODE_ALL, L"全部蓝牙音频设备");
    AppendMenuW(modeMenu, MF_STRING, IDM_MODE_FIXED, L"固定设备");
    CheckMenuRadioItem(modeMenu, IDM_MODE_ALL, IDM_MODE_FIXED, g_mode == 0 ? IDM_MODE_ALL : IDM_MODE_FIXED, MF_BYCOMMAND);
    return modeMenu;
}

static bool TrackTrayMenu(POINT pt) {
    BindingMenu picker{CreatePopupMenu()};
    AppendMenuW(picker.handle,MF_GRAYED,0,L"正在读取设备…");
    HMENU m = CreatePopupMenu();
    HMENU modeMenu = CreateModeMenu();

    wchar_t pickText[64];
    swprintf_s(pickText, 64, L"绑定固定设备（已选 %u/1）", (unsigned)g_fixedAddrs.size());

    AppendMenuW(m, MF_STRING, IDM_CONNECT_ALL, L"连接全部蓝牙音频设备");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)modeMenu, L"中键连接方式");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)picker.handle, pickText);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (IsAutoStart() ? MF_CHECKED : 0), IDM_AUTOSTART, L"开机自动启动");
    AppendMenuW(m, MF_STRING | (g_notify ? MF_CHECKED : 0), IDM_NOTIFY, L"显示通知气泡");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, IDM_EXIT, L"退出");

    popup=&picker;
    int cmd=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,g_hwnd,nullptr);
    popup=nullptr;
    DestroyMenu(m);
    if(cmd==IDM_PICK_CLEAR || (cmd>=IDM_PICK_ITEM && size_t(cmd-IDM_PICK_ITEM)<picker.devices.size())) {
        if(cmd==IDM_PICK_CLEAR) g_fixedAddrs.clear();
        else g_fixedAddrs.assign(1,picker.devices[cmd-IDM_PICK_ITEM].Address);
        WriteFixedPref();
        return true;
    }
    if (cmd) {
        switch (cmd) {
        case IDM_CONNECT_ALL: StartConnect(true); break;
        case IDM_MODE_ALL:
            g_mode = 0;
            WriteModePref(0); RefreshTip();
            ShowBalloon(L"蓝牙托盘助手", L"中键连接方式：全部蓝牙音频设备");
            break;
        case IDM_MODE_FIXED:
            g_mode = 1;
            WriteModePref(1); RefreshTip();
            if (g_fixedAddrs.empty()) {
                ShowBalloon(L"蓝牙托盘助手", L"中键连接方式：固定设备（尚未绑定设备，请先选择）");
            } else {
                ShowBalloon(L"蓝牙托盘助手", L"中键连接方式：固定设备");
            }
            break;

        case IDM_AUTOSTART: ToggleAutoStart(); break;
        case IDM_NOTIFY: ToggleNotify(); break;
        case IDM_EXIT: DestroyWindow(g_hwnd); break;
        }
    }
    return false;
}
static void ShowContextMenu() {
    if (popup) return;
    POINT pt; GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);
    while (TrackTrayMenu(pt)) { /* reopen at the original anchor after a binding choice */ }
    if(IsWindow(g_hwnd)) PostMessageW(g_hwnd,WM_NULL,0,0);
}

// ---- window proc ----
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TRAY) {
        if (LOWORD(lp) == WM_MBUTTONUP) {
            StartConnect(g_mode == 0);
        } else if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_RBUTTONUP) {
            ShowContextMenu();
        }
        return 0;
    }
    switch (msg) {
    case WM_INITMENUPOPUP:
        if (popup && popup->handle==(HMENU)wp && !popup->loaded) LoadBindings(*popup);
        return 0;
    case WM_TIMER:
        if (wp==flashTimer) FlashTick();

        return 0;
    case WM_CONNECT_DONE: {
        if (wp==1) {
            auto scan=reinterpret_cast<Discovery*>(lp);
            if (!scan || scan!=discoveryPending) return 0;
            discoveryPending=nullptr;
            if (scan->ready) CompleteRound(true);
            else {
                if (scan->address) StartOne(scan->address,false,true);
                for (auto addr:scan->targets) if (addr!=scan->address &&
                    std::find(scan->existing.begin(),scan->existing.end(),addr)==scan->existing.end()) StartOne(addr);
            }
            delete scan;
            if (active.empty()) CompleteRound(false);
            return 0;
        }
        auto job=reinterpret_cast<Job*>(lp);
        auto it=std::find(active.begin(),active.end(),job);
        if (it==active.end()) return 0;
        if (wp==2) {
            CompleteRound(true);
            for (auto other:active) if (other!=job && (job->observeOnly || other->observeOnly)) InterlockedExchange(&other->stop,1);
            return 0;
        }
        active.erase(it);
        if (job->ready) for (auto other:active)
            if (job->observeOnly || other->observeOnly) InterlockedExchange(&other->stop,1);
        bool ok=job->ready, fallback=job->fixedOnly && !ok && indicating;
        auto addr=job->address;
        delete job;
        if (fallback) StartAll(addr);
        else if (ok || active.empty()) CompleteRound(ok);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd,flashTimer);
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
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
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
    lightIcon=(HICON)LoadImageW(hInstance,MAKEINTRESOURCEW(102),IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),0);
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_notify = ReadNotifyPref();
    g_mode = ReadModePref();
    g_fixedAddrs = ReadFixedPref();
    auto loadStatus=[&](int id){ return (HICON)LoadImageW(hInstance,MAKEINTRESOURCEW(id),IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),0); };
    greenIcon=loadStatus(103); redIcon=loadStatus(104);
    if (AddTrayIcon()) {
        if (g_mode == 1) {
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
    if (lightIcon) DestroyIcon(lightIcon);
    if (greenIcon) DestroyIcon(greenIcon);
    if (redIcon) DestroyIcon(redIcon);
    return 0;
}
