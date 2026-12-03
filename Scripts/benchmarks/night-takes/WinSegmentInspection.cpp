// Open the exported Standard MIDI File in the Windows DirectMusic segment loader.
#include <windows.h>
#include <dmusici.h>
#include <cstddef>
// Layout of DMUS_TEMPO_PARAM in dmusicf.h (the MinGW C++ header also contains a conflicting chord typedef).
struct SegmentTempo { MUSIC_TIME time; double bpm; };
static_assert(offsetof(SegmentTempo,bpm)==8);
#include <iostream>
int wmain(int argc,wchar_t** argv)
{
    if(argc<2 || FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)))return 2;
    IDirectMusicLoader8* loader=nullptr;
    HRESULT r=CoCreateInstance(CLSID_DirectMusicLoader,nullptr,CLSCTX_INPROC_SERVER,IID_IDirectMusicLoader8,reinterpret_cast<void**>(&loader));
    if(FAILED(r)){std::wcerr<<L"loader: 0x"<<std::hex<<r<<L"\n";return 3;}
    int result=0;
    for(int i=1;i<argc;++i)
    {
        IDirectMusicSegment8* segment=nullptr;
        r=loader->LoadObjectFromFile(CLSID_DirectMusicSegment,IID_IDirectMusicSegment8,argv[i],reinterpret_cast<void**>(&segment));
        if(FAILED(r)){std::wcerr<<L"segment: 0x"<<std::hex<<r<<L"\n";result=4;break;}
        MUSIC_TIME length=0;r=segment->GetLength(&length);
        SegmentTempo tempo{};MUSIC_TIME next=0;
        auto tempoResult=segment->GetParam(GUID_TempoParam,0xffffffff,DMUS_SEG_ALLTRACKS,0,&next,&tempo);
        if(FAILED(r)||length<=0){result=5;segment->Release();break;}
        std::wcout<<argv[i]<<L"\t"<<length<<L"\t"<<double(length)/DMUS_PPQ<<L"\t"<<(SUCCEEDED(tempoResult)?tempo.bpm:0.)<<L"\n";
        segment->Release();
    }
    loader->Release();CoUninitialize();return result;
}
