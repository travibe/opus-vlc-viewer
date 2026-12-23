// Simulate an unexpected exit only in a private SDK test folder.
#include "../shared.h"
int wmain(int argc,wchar_t** argv) {
    if(argc!=3) return 2;
    auto map=OpenFileMappingW(FILE_MAP_WRITE,FALSE,argv[1]);
    auto s=map?static_cast<Session*>(MapViewOfFile(map,FILE_MAP_WRITE,0,0,sizeof(Session))):nullptr;
    if(!s) return 3;
    setValue(s->state,Playing);
    Sleep(500);
    return 17;
}
