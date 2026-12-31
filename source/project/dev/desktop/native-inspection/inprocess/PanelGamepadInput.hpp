#pragma once
#include <Windows.h>
#include <Xinput.h>
#include <cstdint>
#include <atomic>
#include <initializer_list>

namespace wuwa_panel_pad {
inline std::atomic<bool> playstation{};
inline std::atomic<WORD> observed_buttons{};
inline constexpr WORD camera_chord=XINPUT_GAMEPAD_LEFT_SHOULDER|XINPUT_GAMEPAD_LEFT_THUMB;
inline constexpr WORD hud_chord=XINPUT_GAMEPAD_LEFT_SHOULDER|XINPUT_GAMEPAD_RIGHT_THUMB;
class RevealHold {
    bool down_{},fired_{};
    uint64_t start_{};
public:
    bool update(bool down,bool enabled,uint64_t now){
        if(down&&!down_){start_=now;fired_=false;}
        down_=down;
        if(!enabled)fired_=true;
        if(!down||fired_||now-start_<600)return false;
        fired_=true;
        return true;
    }
};
enum class Gesture { none, tap, hold };
class Chord {
    bool down_{},pending_{};
    uint64_t start_{};
public:
    void cancel(){pending_=false;down_=true;}
    Gesture update(WORD buttons,WORD binding,bool allowed,uint64_t now){
        const bool down=(buttons&binding)==binding;
        const bool pressed=down&&!down_;
        down_=down;
        // A third button must not turn a quick adjustment or a second chord into a tap.
        if(!allowed||(buttons&~binding)){pending_=false;return Gesture::none;}
        if(pressed){pending_=true;start_=now;}
        if(!pending_)return Gesture::none;
        if(now-start_>=600){pending_=false;return Gesture::hold;}
        if(!down){pending_=false;return Gesture::tap;}
        return Gesture::none;
    }
};
class Source {
    using GetState=DWORD (WINAPI*)(DWORD,XINPUT_STATE*);
    HMODULE module_{};
    GetState get_state_{};
    bool tried_{};
    DWORD active_slot_=XUSER_MAX_COUNT;
public:
    Source()=default;
    Source(const Source&)=delete;
    Source&operator=(const Source&)=delete;
    // I leave the XInput module loaded for the life of the process, matching the
    // existing look source and keeping unload out of DLL teardown.
    bool connected{},moving{};
    WORD poll(bool* disconnected=nullptr){
        connected=moving=false;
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
        // A held chord does not provide a complete sample of every connected pad.
        XINPUT_STATE state{};
        if(active_slot_!=XUSER_MAX_COUNT){
            const bool lost=get_state_(active_slot_,&state)!=ERROR_SUCCESS;
            if(lost&&disconnected)*disconnected=true;
            if(lost||!state.Gamepad.wButtons)active_slot_=XUSER_MAX_COUNT;
            moving=true;
            return lost?0:state.Gamepad.wButtons;
        }
        for(DWORD slot=0;slot<XUSER_MAX_COUNT;++slot){
            if(get_state_(slot,&state)!=ERROR_SUCCESS)continue;
            connected=true;
            const auto& pad=state.Gamepad;
            moving|=std::abs(int(pad.sThumbLX))>3000||std::abs(int(pad.sThumbLY))>3000;
            if(state.Gamepad.wButtons){
                moving=true;
                active_slot_=slot;
                return state.Gamepad.wButtons;
            }
        }
        return 0;
    }
};
}
