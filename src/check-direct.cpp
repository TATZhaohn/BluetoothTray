#include <windows.h>
#include <vector>
static std::vector<void*> queued;
static BOOL WINAPI RecordJob(LPTHREAD_START_ROUTINE,void* p,ULONG) { queued.push_back(p); return TRUE; }
#define QueueUserWorkItem RecordJob
#include "BluetoothTrayDirect.cpp"
#undef QueueUserWorkItem
#include <cassert>
int main() {
    assert(SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) || AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(),DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2));
    BindingMenu picker{CreatePopupMenu()};
    HMENU parent=CreatePopupMenu();
    AppendMenuW(parent,MF_POPUP,(UINT_PTR)picker.handle,L"绑定固定设备");
    AppendMenuW(picker.handle,MF_GRAYED,0,L"读取中");
    picker.devices.resize(2); picker.devices[0].Address=1; picker.devices[1].Address=2;
    g_fixedAddrs={2}; PopulateBindings(picker);
    assert(GetSubMenu(parent,0)==picker.handle && GetMenuItemCount(picker.handle)==4);
    assert(!(GetMenuState(picker.handle,0,MF_BYPOSITION)&MF_CHECKED));
    assert(GetMenuState(picker.handle,1,MF_BYPOSITION)&MF_CHECKED);
    DestroyMenu(parent); puts("DPI v2 and binding submenu PASS");
    g_mode=1; g_notify=false; g_fixedAddrs={1};
    assert(ReadFixedPref().size()<=1);
    auto complete=[](Job* j,bool ready){ j->ready=ready; WndProc(nullptr,WM_CONNECT_DONE,0,LPARAM(j)); };
    auto scan=[](std::vector<ULONGLONG> v){assert(discoveryPending);discoveryPending->targets=v;WndProc(nullptr,WM_CONNECT_DONE,1,LPARAM(discoveryPending));};
    StartConnect(false); StartConnect(false);
    assert(active.size()==1 && active.front()->fixedOnly && indicating && light);
    int probes=0;
    bool ready=ObserveReady([&]{return ++probes==2;},[]{});
    complete(active.front(),ready); assert(!indicating && succeeded && light && ticksLeft==7 && !discoveryPending);
    assert(greenPending && greenDelayMs==500 && flashMs==250);
    FlashTick(); assert(!greenPending && light && ticksLeft==7);
    for(int i=0;i<7;++i){FlashTick();assert(light==(i%2!=0));}
    StartConnect(false);complete(active.front(),false);discoveryPending->ready=true;scan({1,2,3});
    assert(active.empty() && succeeded && !indicating);
    StartConnect(false);complete(active.front(),false);assert(indicating && light && discoveryPending);
    scan({1,2,3}); assert(active.size()==3 && active.front()->observeOnly);
    complete(active[1],true); assert(succeeded && !indicating && ticksLeft==7);
    FlashTick();while(!active.empty())complete(active.front(),false);
    assert(ticksLeft==7 && succeeded && !discoveryPending);
    StartConnect(false);complete(active.front(),false);scan({2,3});
    assert(active.front()->observeOnly && active.front()->address==1);
    complete(active.front(),true);assert(succeeded && !indicating && active.front()->stop);
    while(!active.empty())complete(active.front(),false);
    assert(succeeded && ticksLeft==7);
    puts("Late fixed endpoint after fallback PASS");
    StartConnect(false);assert(indicating && !ticksLeft);complete(active.front(),false);scan({1,2});
    while(!active.empty())complete(active.front(),false);
    assert(!succeeded && !discoveryPending && ticksLeft==7);
    assert(!greenPending && light);
    for(int i=0;i<7;++i){FlashTick();assert(light==(i%2!=0));}
    assert(!ticksLeft && !light);
    puts("Green delay 500ms, 4 pulses, 250ms phases PASS");
    StartConnect(true);scan({});assert(!succeeded && !indicating && ticksLeft==7);
    StartConnect(true);scan({1});complete(active.front(),true);assert(succeeded);
    puts("Single, fallback once, green/red, restart, all PASS");
    bool down=false;
    assert(!NewLink(down,true)); assert(!NewLink(down,false)); assert(NewLink(down,true));
    StartConnect(true);discoveryPending->existing={1};scan({1,2});
    assert(active.size()==1 && active.front()->address==2 && indicating);
    WndProc(nullptr,WM_CONNECT_DONE,2,LPARAM(active.front()));
    assert(succeeded && !indicating && ticksLeft==7);
    complete(active.front(),false);assert(succeeded);
    StartConnect(false);complete(active.front(),false);discoveryPending->existing={2};scan({1,2,3});
    assert(active.size()==2 && active.back()->address==3 && indicating);
    WndProc(nullptr,WM_CONNECT_DONE,2,LPARAM(active.back()));
    assert(!indicating && succeeded);
    while(!active.empty())complete(active.front(),false);
    assert(succeeded); puts("Existing excluded, second device and fallback early green PASS");
    for (int mode : {0,1}) {
        g_mode=mode;
        HMENU menu=CreateModeMenu();
        assert(menu && GetMenuItemCount(menu)==2);
        for (int i : {0,1}) {
            wchar_t text[64]={};
            assert(GetMenuStringW(menu,i,text,64,MF_BYPOSITION)>0);
            assert(wcscmp(text,i ? L"固定设备" : L"全部蓝牙音频设备")==0);
            assert(bool(GetMenuState(menu,i,MF_BYPOSITION)&MF_CHECKED)==(i==mode));
        }
        DestroyMenu(menu);
    }
    puts("Both menu modes PASS");
    Job a{1},b{2},c{3}; Discovery all{};
    assert(CanStart(0) && CanStart(1));
    active={&a,&b,&c};
    assert(!CanStart(0) && !CanStart(1) && !CanStart(2) && !CanStart(3));
    active.erase(active.begin());
    assert(CanStart(1) && !CanStart(2) && !CanStart(3));
    active.clear(); discoveryPending=&all; assert(!CanStart(1) && !CanStart(0)); discoveryPending=nullptr;
    std::vector<BTH_DEVICE_INFO> fake(6);
    for(int i=0;i<6;i++){fake[i].Address=i+1;fake[i].ulClassofDevice=0x400;fake[i].fAuthenticated=TRUE;}
    fake[4].Address=1; fake[5].ulClassofDevice=0x500;
    assert((AudioTargets(fake)==std::vector<ULONGLONG>{1,2,3,4}));
    assert(LoadBth()); Discovery discovery{}; DiscoverAudio(discovery);
    printf("All audio targets: %zu\n",discovery.targets.size());
    assert(SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)));
    for(auto addr:ReadFixedPref()) { assert(SUCCEEDED(AudioRequest(addr,true))); wprintf(L"Active playback: %d\n",IsPlayingEndpointReady(addr)); }
    assert(AudioRequest(0xFFFFFFFFFFFFULL,true)==HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    CoUninitialize(); puts("PASS");
}
