// Windows x64 SDK benchmark. Only the test host is placed in the measurement job.
// No external window handles, desktop input, real file deletion or installed DLLs.
#include <windows.h>
#include <psapi.h>
#include <objbase.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>
#include <stdexcept>
#include "viewer plugins.h"
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
static double ms() { return std::chrono::duration<double,std::milli>(Clock::now().time_since_epoch()).count(); }
static void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
static void logValue(const std::string& metric, double value) {
    printf("%s,%.6f\n",metric.c_str(),value);
}
static void pump(double duration) {
    const double end=ms()+duration;
    do {
        MSG m;
        while (PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        if (ms() < end) MsgWaitForMultipleObjectsEx(0,nullptr,1,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
    } while (ms() < end);
}
// Volatile, per-process registry override. Does not touch the user's viewer settings.
struct Preferences {
    std::wstring name=L"Software\\OpusVlcBench-"+std::to_wstring(GetCurrentProcessId());
    HKEY key{};
    Preferences() {
        DWORD disposition{};
        require(RegCreateKeyExW(HKEY_CURRENT_USER,name.c_str(),0,nullptr,REG_OPTION_VOLATILE,
            KEY_ALL_ACCESS,nullptr,&key,&disposition)==0 && disposition==REG_CREATED_NEW_KEY,"private settings");
        require(RegOverridePredefKey(HKEY_CURRENT_USER,key)==0,"registry isolation");
        // All generated fixtures are video only. No preferences need writing.
    }
    ~Preferences() {
        RegOverridePredefKey(HKEY_CURRENT_USER,nullptr);
        RegCloseKey(key);
        RegDeleteTreeW(HKEY_CURRENT_USER,name.c_str());
    }
};
struct Job {
    HANDLE h=CreateJobObjectW(nullptr,nullptr);
    Job() { require(h && AssignProcessToJobObject(h,GetCurrentProcess()),"private job"); }
    ~Job() { CloseHandle(h); }
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION stats() {
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION a{};
        require(QueryInformationJobObject(h,JobObjectBasicAccountingInformation,&a,sizeof a,nullptr)!=0,"job count");
        return a;
    }
    void drained() {
        auto end=ms()+2500;
        while (stats().ActiveProcesses>1 && ms()<end) pump(5);
        require(stats().ActiveProcesses==1,"helper still running after clear");
    }
};
static void memory(const std::string& phase) {
    DWORD handles=0;
    PROCESS_MEMORY_COUNTERS_EX mem{};
    require(GetProcessHandleCount(GetCurrentProcess(),&handles) &&
      GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof mem),"process counters");
    logValue(phase+"_private_mib",mem.PrivateUsage/1048576.);
    logValue(phase+"_handles",handles);
    logValue(phase+"_gdi",GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS));
}
static void metadata(HMODULE dll, const fs::path& folder, bool sweep, bool patterns) {
    auto read=reinterpret_cast<PFNDVPGETFILEINFOFILEW>(GetProcAddress(dll,"DVP_GetFileInfoFileW"));
    require(read!=nullptr,"metadata export");
    HANDLE cancel=CreateEventW(nullptr,TRUE,TRUE,nullptr);
    require(cancel!=nullptr,"cancel event");
    std::vector<std::wstring> files;
    for(int i=0;i<(patterns ? 576 : sweep ? 128 : 64);++i) files.push_back((folder/(std::to_wstring(i)+L".mp4")).wstring());
    auto query=[&](int i, bool abort) {
        VIEWERPLUGINFILEINFOW info{};
        info.cbSize=sizeof info;
        info.dwFlags=DVPFIF_WantFileInfo;
        DVPFILEINFOMOVIEW movie{};
        movie.hdr={sizeof movie,DVPMajorType_Movie,0};
        double t=ms();
        bool ok=read(nullptr,files[i].data(),&info,&movie.hdr,abort?cancel:nullptr)!=FALSE;
        double dt=ms()-t;
        require(abort ? !ok : ok && movie.szVideoSize.cx==320 && movie.szVideoSize.cy==180,"metadata result");
        return dt;
    };
    logValue("meta_init_ms",query(0,false));
    if(patterns) {
        // Separate path ranges prevent cross-workload hits. File 0 warmed MediaInfo.
        auto run=[&](std::string label,const std::vector<int>& trace) {
            IO_COUNTERS start{},end{};
            std::vector<double> times;
            require(GetProcessIoCounters(GetCurrentProcess(),&start)!=FALSE,"pattern IO start");
            for(int i:trace) times.push_back(query(i,false));
            require(GetProcessIoCounters(GetCurrentProcess(),&end)!=FALSE,"pattern IO end");
            for(double dt:times) logValue(label+"_ms",dt);
            logValue(label+"_read_bytes",(end.ReadTransferCount-start.ReadTransferCount)/double(trace.size()));
            memory(label);
        };
        int offset=1;
        for(int n:{32,33,64,65}) {
            std::vector<int> trace;
            for(int i=0;i<n;++i) query(offset+i,false);
            for(int i=0;i<3*n;++i) trace.push_back(offset+i%n);
            run("loop"+std::to_string(n),trace);
            offset+=n;
        }
        std::vector<int> back,hot,scan;
        for(int i=0;i<85;++i) query(offset+i,false);
        for(int i=84;i>=0;--i) back.push_back(offset+i);
        run("back85",back);
        offset+=85;
        for(int i=0;i<8;++i) query(offset+i,false);
        for(int j=0;j<20;++j) {
            for(int i=0;i<8;++i) hot.push_back(offset+8+j*8+i);
            for(int i=0;i<8;++i) hot.push_back(offset+i);
        }
        run("hot8",hot);
        offset+=168;
        for(int i=0;i<128;++i) scan.push_back(offset+i);
        run("scan128",scan);
        for(int i=0;i<100;++i) logValue("meta_cancel_ms",query(0,true));
        CloseHandle(cancel);
        return;
    }
    std::vector<int> sizes{1,16,32,33,64};
    if(sweep) sizes.insert(sizes.end(),{65,128});
    for(int count : sizes) {
        // Prime each set, then measure equal-length cycles with fresh output buffers.
        for(int i=0;i<count;++i) query(i,false);
        std::string label="meta_"+std::to_string(count);
        IO_COUNTERS start{},end{};
        std::vector<double> times;
        require(GetProcessIoCounters(GetCurrentProcess(),&start)!=FALSE,"IO start");
        const int samples = sweep ? 3*count : 192;
        for(int i=0;i<samples;++i) times.push_back(query(i%count,false));
        require(GetProcessIoCounters(GetCurrentProcess(),&end)!=FALSE,"IO end");
        for(double v:times) logValue(label+"_ms",v);
        logValue(label+"_read_bytes",(end.ReadTransferCount-start.ReadTransferCount)/double(samples));
        if(sweep) memory(label);
    }
    for(int i=0;i<100;++i) logValue("meta_cancel_ms",query(0,true));
    CloseHandle(cancel);
}
struct Canvas {
    HDC dc=CreateCompatibleDC(nullptr);
    HBITMAP bitmap{};
    HGDIOBJ old{};
    Canvas() {
        HDC screen=GetDC(nullptr);
        bitmap=CreateCompatibleBitmap(screen,1024,540);
        ReleaseDC(nullptr,screen);
        require(dc && bitmap,"GDI bitmap");
        old=SelectObject(dc,bitmap);
    }
    ~Canvas() { SelectObject(dc,old); DeleteObject(bitmap); DeleteDC(dc); }
    bool draw(HWND surface, bool inspect=false) {
        RECT r{}; GetClientRect(surface,&r);
        if (inspect) PatBlt(dc,0,0,r.right,r.bottom,BLACKNESS);
        SendMessageW(surface,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(dc),PRF_CLIENT);
        GdiFlush();
        if(!inspect) return true;
        // Generated video has a solid red center marker.
        COLORREF c=GetPixel(dc,r.right/2,r.bottom/2);
        return GetRValue(c)>150 && GetBValue(c)<80 && GetGValue(c)<80;
    }
};
static void playback(HMODULE dll, const fs::path& folder, Job& job) {
    auto create=reinterpret_cast<PFNDVPCREATEVIEWER>(GetProcAddress(dll,"DVP_CreateViewer"));
    require(create!=nullptr,"viewer export");
    HWND host=CreateWindowExW(WS_EX_NOACTIVATE,L"STATIC",L"Bench",WS_POPUP,0,0,1024,540,nullptr,nullptr,nullptr,nullptr);
    require(host!=nullptr,"hidden host");
    HWND sibling=CreateWindowW(L"STATIC",L"List",WS_CHILD,0,0,5,5,host,nullptr,nullptr,nullptr);
    RECT area{0,0,680,400};
    HWND pane=create(host,&area,4);
    require(pane && sibling,"viewer creation");
    HWND surface=GetDlgItem(pane,0);
    require(surface!=nullptr,"picture surface");
    Canvas canvas;
    std::wstring a=(folder/L"video.mp4").wstring(),b=(folder/L"other.mkv").wstring();
    auto select=[&](bool second) {
        double t=ms();
        require(SendMessageW(pane,DVPLUGINMSG_LOADW,0,reinterpret_cast<LPARAM>((second?b:a).data()))!=0,"load");
        return ms()-t;
    };
    auto frame=[&](double start) {
        do {
            pump(3);
            if(canvas.draw(surface,true)) return ms()-start;
        } while (ms()-start<8000);
        throw std::runtime_error("no rendered center marker");
    };
    auto clear=[&](bool forDelete, const wchar_t* target=nullptr) {
        double start=ms();
        SendMessageW(pane,forDelete?DVPLUGINMSG_CLEARFORDELETE:DVPLUGINMSG_CLEAR,0,0);
        double elapsed=ms()-start;
        if (forDelete) {
            require(target!=nullptr,"missing target");
            HANDLE file=CreateFileW(target,GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);
            logValue("immediate_exclusive_open",file!=INVALID_HANDLE_VALUE);
            if (file!=INVALID_HANDLE_VALUE) CloseHandle(file);
        }
        job.drained();
        return elapsed;
    };
    auto geometry=[&](const std::string& phase, bool draw) {
        auto baseline=job.stats();
        const double start=ms();
        for(int i=0;i<180;++i) {
            int size=620+2*(i%60);
            double t=ms();
            require(MoveWindow(pane,0,0,size,400,FALSE)!=0,"resize");
            double moved=ms();
            if(draw) canvas.draw(surface);
            double painted=ms();
            logValue(phase+"_layout_ms",moved-t);
            if(draw) logValue(phase+"_paint_ms",painted-moved);
            pump(5);
            logValue(phase+"_loop_ms",ms()-t);
        }
        auto finish=job.stats();
        double cpu=double(finish.TotalUserTime.QuadPart+finish.TotalKernelTime.QuadPart-
                          baseline.TotalUserTime.QuadPart-baseline.TotalKernelTime.QuadPart)/10000;
        logValue(phase+"_cpu_core_pct",100*cpu/(ms()-start));
    };
    geometry("empty",false);
    double t=ms();
    select(false);
    logValue("first_start_ms",frame(t));
    pump(320);
    geometry("playing",true);
    SendMessageW(pane,WM_COMMAND,101,reinterpret_cast<LPARAM>(GetDlgItem(pane,101)));
    pump(450);
    wchar_t play[32]{};
    GetWindowTextW(GetDlgItem(pane,101),play,32);
    require(!wcscmp(play,L"Play"),"pause acknowledgement");
    geometry("paused",true);
    clear(false);
    memory("before");
    // A sibling in this hidden host owns capture, just as a selection drag would.
    SetCapture(sibling);
    require(GetCapture()==sibling,"sibling capture");
    auto prior=job.stats().TotalProcesses;
    for(int i=0;i<50;++i) { select(i%2); pump(4); }
    pump(300);
    require(job.stats().TotalProcesses==prior,"launch while captured");
    ReleaseCapture();
    logValue("after_capture_ms",frame(ms()));
    require(job.stats().TotalProcesses==prior+1,"expected one launch after drag");
    clear(false);
    prior=job.stats().TotalProcesses;
    for(int i=0;i<1000;++i) {
        logValue("rapid_load_ms",select(i%2));
        if(i%4==0) pump(1);
    }
    logValue("after_burst_ms",frame(ms()));
    logValue("burst_helpers",job.stats().TotalProcesses-prior);
    require(job.stats().TotalProcesses==prior+1,"multiple launches during burst");
    clear(false);
    for(int i=0;i<24;++i) {
        double begin=ms();
        bool mkv=(i%4==1 || i%4==2);
        select(mkv);
        logValue(mkv?"mkv_start_ms":"mp4_start_ms",frame(begin));
        pump(100);
        bool del=(i%2!=0);
        logValue(del?"delete_release_ms":"normal_clear_ms",clear(del,(mkv?b:a).c_str()));
        if(del) {
            auto& name=mkv?b:a;
            HANDLE f=CreateFileW(name.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);
            require(f!=INVALID_HANDLE_VALUE,"file still locked after drain"); CloseHandle(f);
        }
        if(i%6==5) memory("batch"+std::to_string((i+1)/6));
    }
    DestroyWindow(host);
    job.drained();
}
int wmain(int argc,wchar_t** argv) {
    try {
        bool patterns = argc==4 && !wcscmp(argv[3],L"--patterns");
        bool sweep = argc==4 && !wcscmp(argv[3],L"--metadata-only");
        require((argc==3 || sweep || patterns) && SUCCEEDED(CoInitialize(nullptr)),"usage or COM");
        Preferences prefs;
        Job job;
        HMODULE lib=LoadLibraryW(fs::absolute(argv[1]).c_str());
        require(lib,"DLL load");
        auto done=reinterpret_cast<PFNDVPUNINIT>(GetProcAddress(lib,"DVP_Uninit"));
        require(done!=nullptr,"uninit export");
        puts("metric,value");
        metadata(lib,fs::absolute(argv[2]),sweep,patterns);
        require(job.stats().TotalProcesses==1,"unexpected metadata subprocess");
        fflush(stdout);
        if(!sweep && !patterns) playback(lib,fs::absolute(argv[2]),job);
        done(); FreeLibrary(lib); CoUninitialize();
        return 0;
    } catch(const std::exception& ex) { fprintf(stderr,"FAIL: %s (%lu)\n",ex.what(),GetLastError()); return 1; }
}
