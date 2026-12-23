// Use the same lookup, binding and playback functions as the shipping helper.
// Supply a private copy of a trusted VLC installation and a silent generated clip.
#include "../player.cpp"
#include <filesystem>
#include <cstdio>
#include <stdexcept>
namespace fs=std::filesystem;
static void check(bool ok,const char* label) {
    if (!ok) throw std::runtime_error(label);
    printf("PASS %s\n",label);
}
struct TestRegistration {
    std::wstring key=L"Software\\OpusVlcLocationTest-"+std::to_wstring(GetCurrentProcessId());
    HKEY root{};
    TestRegistration(){
        DWORD created{};
        check(!RegCreateKeyExW(HKEY_CURRENT_USER,key.c_str(),0,nullptr,REG_OPTION_VOLATILE,
            KEY_ALL_ACCESS,nullptr,&root,&created) && created==REG_CREATED_NEW_KEY,"isolated root");
    }
    ~TestRegistration(){RegCloseKey(root); RegDeleteTreeW(HKEY_CURRENT_USER,key.c_str());}
    void set(const std::wstring& dir,LPCWSTR subkey=L"SOFTWARE\\VideoLAN\\VLC",LPCWSTR value=L"InstallDir") {
        HKEY k{};
        if(RegCreateKeyExW(root,subkey,0,nullptr,REG_OPTION_VOLATILE,
            KEY_ALL_ACCESS,nullptr,&k,nullptr)) throw std::runtime_error("key");
        auto rc=RegSetValueExW(k,value,0,REG_SZ,reinterpret_cast<const BYTE*>(dir.c_str()),
            DWORD((dir.size()+1)*sizeof(wchar_t)));
        RegCloseKey(k);
        if(rc) throw std::runtime_error("value");
    }
};
int wmain(int argc,wchar_t** argv) {
    try {
        if(argc!=5) return 2;
        TestRegistration reg;
        auto dir=fs::absolute(argv[1]).wstring();
        auto desktop=fs::absolute(argv[4]).wstring();
        const auto standard=(fs::path(dir).parent_path()/L"Missing default").wstring();
        const wchar_t* app=L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\vlc.exe";
        const wchar_t* uninstall=L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VLC media player";
        check(vlcDirectory(reg.root,standard)==standard,"missing registration");
        for(auto path:{L"",L"not-absolute",L".\\VLC",L"\\\\host\\VLC",L"\\\\?\\C:\\VLC",L"C:\\missing\\VLC",
                       L"C:\\..\\Tools",L"C:\\VLC;D:\\other",L"C:\\",L"C:vlc",L"C:\\Tools\\..\\VLC"}) {
            reg.set(path);
            check(vlcDirectory(reg.root,standard)==standard,"invalid registration falls back");
        }
        reg.set(std::wstring(400,L'A'));
        check(vlcDirectory(reg.root,standard)==standard,"oversized registration");
        reg.set(dir+std::wstring(1,L'\0')+L"other");
        check(vlcDirectory(reg.root,standard)==standard,"embedded null rejected");
        reg.set(standard);
        for (auto suffix:{L"\\vlc.exe --option",L"\\other.exe",L"\\vlc.exe;D:\\other"}) {
            reg.set(dir+suffix,app,nullptr);
            check(vlcDirectory(reg.root,standard)==standard,"invalid App Paths entry ignored");
        }
        reg.set(dir+L"\\",uninstall,L"InstallLocation");
        check(vlcDirectory(reg.root,standard)==dir,"installer location after stale and invalid records");
        reg.set(L"",uninstall,L"InstallLocation");
        reg.set(L"\""+dir+L"\\VLC.EXE\"",app,nullptr);
        check(vlcDirectory(reg.root,standard)==dir,"quoted executable after stale default");
        reg.set(desktop);
        check(vlcDirectory(reg.root,standard)==desktop,"installer takes priority over App Paths");
        reg.set(standard);
        reg.set(desktop,uninstall,L"InstallLocation");
        check(vlcDirectory(reg.root,standard)==dir,"App Paths takes priority over uninstall entry");
        reg.set(L"",uninstall,L"InstallLocation");
        reg.set(L"",app,nullptr);
        std::wstring mode=argv[3];
        if(mode==L"installer") reg.set(dir+L"\\");
        else if(mode==L"app") reg.set(dir+L"\\vlc.exe",app,nullptr);
        else if(mode==L"location") reg.set(dir,uninstall,L"InstallLocation");
        else if(mode==L"fallback") {
            reg.set((fs::path(dir).parent_path()/L"Partial").wstring());
            check(vlcDirectory(reg.root,standard)==standard,"incomplete installation rejected");
            dir=desktop;
        }
        else return 2;
        check(vlcDirectory(reg.root,desktop)==dir,"expected installation selected");
        Vlc v;
        // Exercise the real machine lookup in this test process only.
        // The isolated hive would otherwise hide Windows' own Program Files lookup.
        reg.set(fs::path(desktop).parent_path().parent_path().wstring(),
            L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion",L"ProgramFilesDir");
        check(!RegOverridePredefKey(HKEY_LOCAL_MACHINE,reg.root),"private machine registry");
        wchar_t pf[MAX_PATH]{};
        auto hr=SHGetFolderPathW(nullptr,CSIDL_PROGRAM_FILES,nullptr,SHGFP_TYPE_CURRENT,pf);
        check(SUCCEEDED(hr) && fs::path(pf)==fs::path(desktop).parent_path().parent_path(),
            "Windows Program Files lookup under isolated hive");
        bool loaded=v.load();
        check(!RegOverridePredefKey(HKEY_LOCAL_MACHINE,nullptr),"restore machine registry");
        check(loaded,"LibVLC bindings");
        for(auto dll:{L"libvlc.dll",L"libvlccore.dll"}) {
            wchar_t path[MAX_PATH]{};
            HMODULE module=GetModuleHandleW(dll);
            check(module && GetModuleFileNameW(module,path,MAX_PATH) && fs::equivalent(path,fs::path(dir)/dll),
                "module loaded from selected installation");
        }
        wchar_t path[MAX_PATH]{};
        check(GetEnvironmentVariableW(L"VLC_PLUGIN_PATH",path,MAX_PATH) &&
              fs::equivalent(path,fs::path(dir)/L"plugins"),"plugin path matches");
        check(SUCCEEDED(CoInitialize(nullptr)),"COM");
        auto s=std::make_unique<Session>();
        s->surface=reinterpret_cast<UINT64>(CreateWindowW(L"STATIC",L"Test",WS_POPUP,0,0,640,360,nullptr,nullptr,nullptr,nullptr));
        check(s->surface!=0,"hidden surface");
        s->seekTo=-1; s->mute=1; s->ratePercent=100;
        auto frames=std::make_unique<PreviewFrames>();
        auto clip=fs::absolute(argv[2]);
        play(nullptr,nullptr,v,*s,frames.get(),true,true,false,clip.c_str(),false,true,true);
        printf("state=%ld frames=%ld aspect=%ld\n",s->state,s->frames,frames->displayAspectMillionths);
        check(s->state==Finished&&s->frames>10&&frames->latest>0,"decoded frames and reached end");
        check(abs(frames->displayAspectMillionths-1777778)<5,"16:9 display aspect");
        DestroyWindow(reinterpret_cast<HWND>(s->surface));
        CoUninitialize();
        return 0;
    } catch(const std::exception& e) {fprintf(stderr,"FAIL %s\n",e.what());return 1;}
}
