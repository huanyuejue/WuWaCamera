#pragma once
#include <Windows.h>
#include <Xinput.h>
#include <cstdint>

namespace wuwa_panel_pad {
// I poll the public XInput state from the owner-window timer rather than
// borrowing the camera input path, so LB + R3 can still reach the settings
// panel after every camera module has been switched off.
class Source {
    using GetState=DWORD (WINAPI*)(DWORD,XINPUT_STATE*);
    HMODULE module_{};
    GetState get_state_{};
    bool tried_{};
public:
    Source()=default;
    Source(const Source&)=delete;
    Source&operator=(const Source&)=delete;
    // I leave the XInput module loaded for the life of the process, matching the
    // existing look source and keeping unload out of DLL teardown.
    WORD poll(){
        if(!tried_){
            tried_=true;
            for(const wchar_t* name:{L"xinput1_4.dll",L"xinput1_3.dll"}){
                module_=LoadLibraryExW(name,nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
                if(!module_)continue;
                get_state_=reinterpret_cast<GetState>(GetProcAddress(module_,"XInputGetState"));
                if(get_state_)break;
                FreeLibrary(module_);module_=nullptr;
            }
        }
        if(!get_state_)return 0;
        WORD buttons{};
        for(DWORD slot=0;slot<XUSER_MAX_COUNT;++slot){
            XINPUT_STATE state{};
            if(get_state_(slot,&state)==ERROR_SUCCESS)buttons|=state.Gamepad.wButtons;
        }
        return buttons;
    }
};
}
