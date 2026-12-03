// Open Standard MIDI Files through the Windows multimedia sequencer.
// This is an interchange probe. It does not open an audio device or synthesizer.
#include <windows.h>
#include <mmsystem.h>
#include <iostream>
#include <string>

static bool ok(MCIERROR code,const wchar_t* operation)
{
    if(!code)return true;
    wchar_t message[256]{};
    mciGetErrorStringW(code,message,256);
    std::wcerr<<operation<<L": "<<code<<L" "<<message<<L"\n";
    return false;
}
int wmain(int argc,wchar_t** argv)
{
    if(argc<2)return 2;
    for(int i=1;i<argc;++i)
    {
        MCI_OPEN_PARMSW request{};
        request.lpstrDeviceType=L"sequencer";request.lpstrElementName=argv[i];
        if(!ok(mciSendCommandW(0,MCI_OPEN,MCI_OPEN_TYPE|MCI_OPEN_ELEMENT|MCI_WAIT,reinterpret_cast<DWORD_PTR>(&request)),L"open"))return 3;
        const auto id=request.wDeviceID;
        MCI_SET_PARMS setting{};setting.dwTimeFormat=MCI_FORMAT_MILLISECONDS;
        bool good=ok(mciSendCommandW(id,MCI_SET,MCI_SET_TIME_FORMAT|MCI_WAIT,reinterpret_cast<DWORD_PTR>(&setting)),L"set milliseconds");
        auto query=[&](DWORD item,const wchar_t* operation)->DWORD_PTR {
            MCI_STATUS_PARMS status{};status.dwItem=item;
            if(!ok(mciSendCommandW(id,MCI_STATUS,MCI_STATUS_ITEM|MCI_WAIT,reinterpret_cast<DWORD_PTR>(&status)),operation))good=false;
            return status.dwReturn;
        };
        const auto duration=query(MCI_STATUS_LENGTH,L"duration");
        const auto tracks=query(MCI_STATUS_NUMBER_OF_TRACKS,L"tracks");
        const auto division=query(MCI_SEQ_STATUS_DIVTYPE,L"division");
        mciSendCommandW(id,MCI_CLOSE,MCI_WAIT,0);
        if(!good || !duration)return 4;
        std::wcout<<argv[i]<<L"\t"<<duration<<L"\t"<<tracks<<L"\t"<<division<<L"\n";
    }
    return 0;
}
