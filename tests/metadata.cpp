#include <windows.h>
#include <objbase.h>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include "viewer plugins.h"
#include "../media_types.h"

// Pass the DLL, a 640x360 25fps English/Spanish MP4 and a tagged MP3.
// Only a freshly created temporary copy of the MP4 is edited.
int wmain(int argc, wchar_t** argv) {
    assert(argc == 4);
    namespace fs = std::filesystem;
    assert(SUCCEEDED(CoInitialize(nullptr)));
    HMODULE dll = LoadLibraryW(fs::absolute(argv[1]).c_str());
    assert(dll);
    auto identify = reinterpret_cast<PFNDVPIDENTIFYFILEW>(GetProcAddress(dll,"DVP_IdentifyFileW"));
    auto read = reinterpret_cast<PFNDVPGETFILEINFOFILEW>(GetProcAddress(dll,"DVP_GetFileInfoFileW"));
    auto write = reinterpret_cast<PFNDVPSETMETADATA>(GetProcAddress(dll,"DVP_SetMetaData"));
    assert(identify && read && write);
    HANDLE abort = CreateEventW(nullptr,TRUE,FALSE,nullptr);
    VIEWERPLUGINFILEINFOW file{};
    file.cbSize = sizeof(file);
    std::wstring extensions = std::wstring(videoExts) + L";" + audioExts + L";";
    unsigned count = 0;
    for (size_t pos = 0; pos < extensions.size();) {
        auto end = extensions.find(L';',pos);
        auto path = L"example" + extensions.substr(pos,end-pos);
        file.dwFlags = DVPFIF_WantFileInfo;
        assert(identify(nullptr,path.data(),&file,abort));
        assert((file.dwFlags & DVPFIF_CanReturnFileInfo) && (file.dwFlags & DVPFIF_CanReturnViewer));
        file.dwFlags = DVPFIF_Thumbnail;
        assert(!identify(nullptr,path.data(),&file,abort));
        ++count;
        pos = end+1;
    }
    wchar_t title[80]{}, languages[128]{}, codec[40]{};
    DVPFILEINFOMOVIEW movie{};
    movie.hdr = {sizeof(movie),DVPMajorType_Movie,0};
    movie.lpszTitle = title;
    movie.cchTitleMax = _countof(title);
    movie.lpszAudioLanguages = languages;
    movie.cchAudioLanguagesMax = _countof(languages);
    movie.lpszVideoCodec = codec;
    movie.cchVideoCodecMax = _countof(codec);
    file.dwFlags = DVPFIF_WantFileInfo;
    assert(identify(nullptr,argv[2],&file,abort));
    SetEvent(abort);
    assert(!read(nullptr,argv[2],&file,&movie.hdr,abort));
    ResetEvent(abort);
    assert(read(nullptr,argv[2],&file,&movie.hdr,abort));
    assert(movie.szVideoSize.cx == 640 && movie.szVideoSize.cy == 360);
    assert(movie.flFrameRate == 25 && movie.dwAudioSampleRate == 48000 && movie.dwAudioStreamCount == 2);
    assert(movie.dwVideoStreamCount == 1 && movie.dwDuration == 12 && movie.dwFrames == 300);
    assert(wcsstr(languages,L"English") && wcsstr(languages,L"Spanish"));
    assert(*codec && movie.dwDataRate && movie.dwAudioBitRate);
    auto start = std::chrono::steady_clock::now();
    for (int i=0; i<100; ++i) assert(read(nullptr,argv[2],&file,&movie.hdr,abort));
    auto elapsed = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start);
    printf("%u extensions; 100 repeated local MP4 requests %.1f ms\n",count,elapsed.count());
    DVPFILEINFOMUSICW music{};
    music.hdr = {sizeof(music),DVPMajorType_Sound,0};
    music.lpszTitle = title;
    music.cchTitleMax = _countof(title);
    file.dwFlags = DVPFIF_WantFileInfo;
    assert(identify(nullptr,argv[3],&file,abort));
    assert(read(nullptr,argv[3],&file,&music.hdr,abort));
    assert(*title && music.iYear == 2024 && music.iTrackNum == 3 && music.iTrackTotal == 12);
    assert(music.iDiscNum == 2 && music.iDiscTotal == 3 && music.dwSampleRate == 44100);
    assert(music.dwBitRate == 192000 && music.iNumChannels == 2);
    auto temp = fs::temp_directory_path() / (L"OpusVlcTagTest-" + std::to_wstring(GetCurrentProcessId()) + L".mp4");
    assert(fs::copy_file(argv[2], temp));
    wchar_t change[] = L"New test title";
    DVPSETMETADATA edit{nullptr,L"Title",MetaType_String,sizeof(change),
                        reinterpret_cast<DWORD_PTR>(change),MetaStatus_NotSupported};
    assert(write(temp.c_str(),&edit) == S_OK && edit.osm_status == MetaStatus_Ok);
    auto filename = temp.wstring();
    file.dwFlags = DVPFIF_WantFileInfo;
    assert(identify(nullptr,filename.data(),&file,abort));
    *title = 0;
    assert(read(nullptr,filename.data(),&file,&movie.hdr,abort));
    assert(!wcscmp(title,change));
    fs::remove(temp);
    CloseHandle(abort);
    reinterpret_cast<PFNDVPUNINIT>(GetProcAddress(dll,"DVP_Uninit"))();
    FreeLibrary(dll);
    CoUninitialize();
    puts("Audio and video, cancellation, streams, tags and MP4 title write/read passed");
}
