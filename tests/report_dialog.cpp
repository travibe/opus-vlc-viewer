// Dialog unit test. No real clipboard, browser, shell or file picker.
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <cstdio>
static bool choose{}, confirm{};
static int visits{};
static LPCWSTR testOutput;
static BOOL pickFile(OPENFILENAMEW* ofn) {
    return choose && !wcscpy_s(ofn->lpstrFile,ofn->nMaxFile,testOutput);
}
static int ask(HWND,LPCWSTR prompt,LPCWSTR,UINT flags) {
    assert((flags&MB_DEFBUTTON2)&&wcsstr(prompt,L"public")&&wcsstr(prompt,L"account"));
    return confirm?IDYES:IDNO;
}
static HINSTANCE visit(HWND,LPCWSTR,LPCWSTR url,LPCWSTR params,LPCWSTR,int){
    ++visits;
    assert(!wcscmp(url,L"https://github.com/travibe/opus-vlc-viewer/issues/new")&&!params);
    return reinterpret_cast<HINSTANCE>(31);
}
#define GetSaveFileNameW pickFile
#define MessageBoxW ask
#define ShellExecuteW visit
#include "../viewer.cpp"
static std::wstring copied;
static LRESULT CALLBACK intercept(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR){
    if(msg==WM_COPY) {
        DWORD start{},end{}; wchar_t text[4097]{};
        SendMessageW(w,EM_GETSEL,reinterpret_cast<WPARAM>(&start),reinterpret_cast<LPARAM>(&end));
        GetWindowTextW(w,text,4097);
        copied=std::wstring(text).substr(start,end-start);
        return 0;
    }
    return DefSubclassProc(w,msg,wp,lp);
}
static INT_PTR CALLBACK testDialog(HWND dlg,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==WM_INITDIALOG) PostMessageW(dlg,WM_APP,0,0);
    if(msg!=WM_APP) return reportProc(dlg,msg,wp,lp);
    auto control=[&](int id){return GetDlgItem(dlg,id);};
    auto press=[&](int id){SendMessageW(dlg,WM_COMMAND,id,0);};
    HWND edit=control(301);
    auto contains=[&](LPCWSTR word){ wchar_t status[256]{};GetDlgItemTextW(dlg,305,status,256);return wcsstr(status,word)!=nullptr;};
    assert(edit && !(GetWindowLongW(edit,GWL_STYLE)&ES_READONLY) && SendMessageW(edit,EM_GETLIMITTEXT,0,0)==4096);
    assert(SetWindowSubclass(edit,intercept,1,0));
    // Multiline WM_SETTEXT bypasses EN_CHANGE. Exercise actual edit notifications.
    auto replace=[&](LPCWSTR value){
        SendMessageW(edit,EM_SETSEL,0,-1);
        SendMessageW(edit,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(value));
    };
    replace(L"");
    assert(!IsWindowEnabled(control(302))&&!IsWindowEnabled(control(303)));
    LPCWSTR revised=L"Edited only\r\ncafé 🎵";
    replace(revised);
    assert(IsWindowEnabled(control(302))&&IsWindowEnabled(control(303)));
    press(302);
    assert(copied==revised);
    press(303);
    assert(!std::filesystem::exists(testOutput));
    choose=true; press(303);
    assert(contains(L"Saved"));
    replace(L"do not replace");
    press(303);
    assert(contains(L"failed"));
    std::ifstream stream(std::filesystem::path(testOutput),std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(stream)),std::istreambuf_iterator<char>());
    assert(bytes==u8"Edited only\r\ncafé 🎵");
    press(304);
    assert(visits==0);
    confirm=true;press(304);
    assert(visits==1&&contains(L"unavailable"));
    press(IDCANCEL);
    return TRUE;
}
int wmain(int argc,wchar_t** argv){
    if(argc!=2 || std::filesystem::exists(argv[1])) return 2;
    testOutput=argv[1];
    auto name=L"Reports-"+std::to_wstring(GetCurrentProcessId());
    auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    assert(desktop&&SetThreadDesktop(desktop));
    module=GetModuleHandleW(nullptr);
    assert(DialogBoxParamW(module,MAKEINTRESOURCEW(102),nullptr,testDialog,reinterpret_cast<LPARAM>(L"Remove this line"))==0 && visits==1);
    HWND host=CreateWindowW(L"STATIC",L"Preview",WS_VISIBLE|WS_OVERLAPPEDWINDOW,0,0,640,480,nullptr,nullptr,module,nullptr);
    assert(host && showEditor(host,L"private draft"));
    HWND panel=panelDialog(host);
    assert(panel && inlineEditor(panel));
    auto press=[&](int id){SendMessageW(panel,WM_COMMAND,id,0);};
    auto file=std::wstring(testOutput)+L".inline.txt";
    assert(!std::filesystem::exists(file));
    SetDlgItemTextW(panel,301,L"Edited only");
    press(303);
    SetDlgItemTextW(panel,307,file.c_str());
    press(309);
    assert(!std::filesystem::exists(file) && IsWindow(panel));
    press(303);
    SetDlgItemTextW(panel,307,L"relative.txt");
    press(308);
    assert(IsWindowVisible(GetDlgItem(panel,307)));
    SetDlgItemTextW(panel,307,file.c_str());
    press(308);
    assert(std::filesystem::exists(file));
    SetDlgItemTextW(panel,301,L"do not replace");
    press(303); press(308);
    std::ifstream saved(std::filesystem::path(file),std::ios::binary);
    std::string content((std::istreambuf_iterator<char>(saved)),std::istreambuf_iterator<char>());
    assert(content=="Edited only");
    press(304); press(309);
    assert(visits==1 && IsWindow(panel));
    press(304); press(308);
    assert(visits==2 && IsWindow(panel));
    press(IDCANCEL);
    assert(!panelDialog(host) && IsWindow(host));
    DestroyWindow(host);
    puts("PASS inline cancel, path validation, save, no overwrite and browser consent");
    puts("PASS editable dialog, copy selection, cancel, exact UTF-8 save, no overwrite, public warning, no prefill, missing browser, discard");
}
