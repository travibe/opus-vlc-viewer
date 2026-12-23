#pragma once
#include <windows.h>
#include <cwchar>

// Only called after an explicit Save. Never replace a file or write an alternate stream.
namespace report_text {
constexpr int limit=4096;
inline bool saveNew(LPCWSTR path,LPCWSTR text,int length) {
    const size_t n=wcslen(path);
    if (length<=0 || length>limit || n<5 || _wcsicmp(path+n-4,L".txt") ||
        wcschr(path+2,L':') || wcsncmp(path,L"\\\\.\\",4)==0 || wcsncmp(path,L"\\\\?\\",4)==0) return false;
    char bytes[limit*3];
    const int size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text,length,bytes,sizeof(bytes),nullptr,nullptr);
    if (!size) return false;
    HANDLE file=CreateFileW(path,GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) return false;
    DWORD written{};
    bool ok=WriteFile(file,bytes,size,&written,nullptr) && written==DWORD(size);
    return CloseHandle(file) && ok;
}
}
