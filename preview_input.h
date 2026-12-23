#pragma once

// A single media item and player use this local stream. Only the helper does I/O.
// Serializing open, read, seek and retire prevents stale callbacks from reopening
// the file, or closing a handle while the kernel still has a read in flight.
class PreviewInput {
    SRWLOCK gate=SRWLOCK_INIT;
    struct Guard {
        SRWLOCK* lock;
        explicit Guard(SRWLOCK& g): lock(&g){AcquireSRWLockExclusive(lock);}
        ~Guard(){ReleaseSRWLockExclusive(lock);}
    };
    HANDLE file=INVALID_HANDLE_VALUE;
    bool retired=false;
    LPCWSTR path;
    bool drop() {
        if(file==INVALID_HANDLE_VALUE)return true;
        if(!CloseHandle(file))return false;
        file=INVALID_HANDLE_VALUE;
        return true;
    }
public:
    explicit PreviewInput(LPCWSTR p):path(p){}
    ~PreviewInput(){drop();}
    PreviewInput(const PreviewInput&)=delete;
    PreviewInput& operator=(const PreviewInput&)=delete;
    bool retire(){
        Guard lock(gate);
        retired=true;
        return drop();
    }
    static int open(void* opaque,void** data,uint64_t* size) {
        auto& in=*static_cast<PreviewInput*>(opaque);
        Guard lock(in.gate);
        if(in.retired||in.file!=INVALID_HANDLE_VALUE)return -1;
        in.file=CreateFileW(in.path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        LARGE_INTEGER bytes{};
        if(in.file==INVALID_HANDLE_VALUE||GetFileType(in.file)!=FILE_TYPE_DISK||
           !GetFileSizeEx(in.file,&bytes)||bytes.QuadPart<=0){in.drop();return -1;}
        *size=static_cast<uint64_t>(bytes.QuadPart);*data=opaque;
        return 0;
    }
    static ssize_t read(void* opaque,unsigned char* buf,size_t length) {
        auto& in=*static_cast<PreviewInput*>(opaque);
        Guard lock(in.gate);
        if(in.retired||in.file==INVALID_HANDLE_VALUE)return -1;
        DWORD n=0;
        auto chunk=static_cast<DWORD>(std::min<size_t>(length,256*1024));
        return ReadFile(in.file,buf,chunk,&n,nullptr)?static_cast<ssize_t>(n):-1;
    }
    static int seek(void* opaque,uint64_t offset) {
        auto& in=*static_cast<PreviewInput*>(opaque);
        Guard lock(in.gate);
        if(in.retired||in.file==INVALID_HANDLE_VALUE||offset>INT64_MAX)return -1;
        LARGE_INTEGER pos{};pos.QuadPart=static_cast<LONGLONG>(offset);
        return SetFilePointerEx(in.file,pos,nullptr,FILE_BEGIN)?0:-1;
    }
    static void close(void* opaque) {
        auto& in=*static_cast<PreviewInput*>(opaque);
        Guard lock(in.gate);
        in.drop();
    }
};
