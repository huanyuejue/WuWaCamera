#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <Xinput.h>
#include <safetyhook.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include "PsTouchpad.hpp"
#include "FirstPersonSettings.hpp"

namespace wuwa_freecam {
inline constexpr WORD toggle_chord=static_cast<WORD>(XINPUT_GAMEPAD_LEFT_THUMB|XINPUT_GAMEPAD_RIGHT_THUMB);
// I let the mod's own polling read the real controller while the game receives neutral gamepad input.
inline thread_local int pad_read_bypass_depth{};
struct PadReadBypass {
    PadReadBypass(){++pad_read_bypass_depth;}
    ~PadReadBypass(){--pad_read_bypass_depth;}
};
struct PadObservation {
    uint64_t tick{};
    bool connected{},playstation{},enter_allowed{};
    WORD buttons{};
    int lx{},ly{},rx{},ry{},lt{},rt{};
};

struct Pose { float location[3]{}; float rotation[3]{}; };
struct View { Pose pose{}; float fov{}; };
inline bool valid_view(const View& value){
    if(!std::isfinite(value.fov)||value.fov<=1.0f||value.fov>=179.0f)return false;
    for(const float v:value.pose.location)if(!std::isfinite(v)||std::abs(v)>1.0e8f)return false;
    for(const float v:value.pose.rotation)if(!std::isfinite(v)||std::abs(v)>3600.0f)return false;
    return true;
}

// I own the free camera and the temporary input gates that keep the game from
// reacting to the controls I consume for the camera.
class Controller {
    using GetState=DWORD (WINAPI*)(DWORD,XINPUT_STATE*);
    using RawGetData=UINT (WINAPI*)(HRAWINPUT,UINT,LPVOID,PUINT,UINT);
    using RawGetBuffer=UINT (WINAPI*)(PRAWINPUT,PUINT,UINT);
    static constexpr float mouse_degrees_per_pixel=0.12f;
    static constexpr float pad_yaw_degrees_per_second=130.0f;
    static constexpr float pad_pitch_degrees_per_second=100.0f;
    static constexpr float pad_deadzone=0.16f;
    static inline Controller* hook_owner_{};

    std::array<safetyhook::InlineHook,4> pad_hooks_{};
    std::array<GetState,4> pad_originals_{};
    GetState pad_reader_{},raw_reader_{};
    bool pad_hook_tried_{},pad_hook_installed_{};
    safetyhook::InlineHook raw_data_hook_,raw_buffer_hook_;
    RawGetData raw_data_original_{};
    RawGetBuffer raw_buffer_original_{};
    bool raw_data_hook_installed_{},raw_buffer_hook_installed_{};
    using ReadFileFn=BOOL (WINAPI*)(HANDLE,LPVOID,DWORD,LPDWORD,LPOVERLAPPED);
    using GetOverlappedFn=BOOL (WINAPI*)(HANDLE,LPOVERLAPPED,LPDWORD,BOOL);
    using GetOverlappedExFn=BOOL (WINAPI*)(HANDLE,LPOVERLAPPED,LPDWORD,DWORD,BOOL);
    using HidGetAttributes=BOOLEAN(WINAPI*)(HANDLE,void*);
    safetyhook::InlineHook readfile_hook_,overlapped_hook_,overlapped_ex_hook_;
    ReadFileFn readfile_original_{};
    GetOverlappedFn overlapped_original_{};
    GetOverlappedExFn overlapped_ex_original_{};
    HidGetAttributes hid_get_attributes_{};
    bool hid_gate_hook_installed_{},hid_gate_hook_failed_{};
    std::atomic<uint64_t> diag_hid_gate_reads_{};
    struct HidHandleInfo { HANDLE handle{}; int kind{}; };
    std::mutex hid_handle_mutex_;
    std::array<HidHandleInfo,24> hid_handles_{};
    size_t hid_handle_count_{};
    struct PendingHidRead { OVERLAPPED* overlapped{}; HANDLE handle{}; void* buffer{}; DWORD bytes{}; };
    std::mutex pending_read_mutex_;
    std::array<PendingHidRead,24> pending_reads_{};
    size_t pending_read_count_{};

    std::atomic<bool> active_{},exit_requested_{},pad_gate_{},armed_{};
    std::atomic<uint64_t> panel_gate_until_{0};
    std::atomic<uint64_t> panel_release_until_{0};
    std::atomic<uint64_t> panel_hid_gate_until_{0};
    std::atomic<uint64_t> panel_hid_release_until_{0};
    std::atomic<bool> observed_pad_neutral_{false};
    std::atomic<int> pending_mouse_x_{},pending_mouse_y_{};
    std::atomic<uint32_t> toggle_keyboard_{static_cast<uint32_t>(VK_F8)};
    std::atomic<WORD> toggle_chord_{toggle_chord};
    std::atomic<uint64_t> diag_raw_records_{},diag_raw_motion_{},diag_wm_mouse_{},diag_wheel_{},diag_hid_records_{};

    // I touch these only on the game window thread.
    std::array<bool,256> held_keys_{};
    std::array<bool,5> held_mouse_{};
    bool cursor_look_{},cursor_known_{},cursor_restore_valid_{};
    int cursor_center_x_{},cursor_center_y_{},cursor_last_x_{},cursor_last_y_{};
    POINT cursor_restore_{};
    std::atomic<uint64_t> diag_key_attempts_{},diag_key_entries_{},diag_pad_reads_{},diag_pad_chords_{},diag_pad_entries_{},diag_exit_key_{},diag_exit_pad_{};
    std::atomic<int> exit_cause_{0};
    std::atomic<bool> use_hid_{false};
    std::atomic<WORD> entry_buttons_{0};
    std::atomic<bool> enter_allowed_{false};
    std::atomic<bool> idle_hid_chord_down_{false};
    std::atomic<bool> idle_pad_chord_down_{false};
    std::atomic<bool> pad_chord_release_required_{false};
    mutable std::mutex observed_mutex_;
    PadObservation observed_pad_{};

    // I touch these only on the view thread, which already holds the pipeline mutex.
    View view_{};
    bool has_view_{};
    uint64_t last_tick_{};
    float speed_cm_{800.0f},boost_cm_{3200.0f},slow_cm_{200.0f},limit_cm_{5000.0f};
    bool pad_latches_ready_{},pad_b_was_down_{},pad_chord_was_down_{};
    uint64_t pad_gate_tail_until_{};

    struct Input {
        float forward{},strafe{},vertical{};
        float yaw_degrees{},pitch_degrees{};
        bool boost{},slow{};
    };

    static DWORD WINAPI pad_hook_1_4(DWORD slot,XINPUT_STATE* state){return hook_owner_?hook_owner_->on_pad_read(0,slot,state):ERROR_DEVICE_NOT_CONNECTED;}
    static DWORD WINAPI pad_hook_1_3(DWORD slot,XINPUT_STATE* state){return hook_owner_?hook_owner_->on_pad_read(1,slot,state):ERROR_DEVICE_NOT_CONNECTED;}
    static DWORD WINAPI pad_hook_1_4_ex(DWORD slot,XINPUT_STATE* state){return hook_owner_?hook_owner_->on_pad_read(2,slot,state):ERROR_DEVICE_NOT_CONNECTED;}
    static DWORD WINAPI pad_hook_1_3_ex(DWORD slot,XINPUT_STATE* state){return hook_owner_?hook_owner_->on_pad_read(3,slot,state):ERROR_DEVICE_NOT_CONNECTED;}
    static UINT WINAPI raw_data_hook_callback(HRAWINPUT raw,UINT command,LPVOID data,PUINT size,UINT header){return hook_owner_?hook_owner_->on_raw_get_data(raw,command,data,size,header):0;}
    static UINT WINAPI raw_buffer_hook_callback(PRAWINPUT data,PUINT size,UINT header){return hook_owner_?hook_owner_->on_raw_get_buffer(data,size,header):0;}
    static bool panel_input_active(){
        return wuwa_settings::settings_panel_visible.load(std::memory_order_acquire)||
            wuwa_settings::overlay_panel_active.load(std::memory_order_acquire);
    }
    void remember_panel_gate(uint64_t now){
        const uint64_t target=now+250;
        uint64_t previous=panel_gate_until_.load(std::memory_order_relaxed);
        while(previous<target&&!panel_gate_until_.compare_exchange_weak(previous,target,std::memory_order_release,std::memory_order_relaxed)){}
    }
    bool panel_gate_active(uint64_t now){
        for(;;){
            uint64_t expected=panel_gate_until_.load(std::memory_order_acquire);
            if(!expected)return false;
            if(now<expected)return true;
            if(panel_gate_until_.compare_exchange_strong(expected,0,std::memory_order_acq_rel))return false;
        }
    }
    void remember_panel_hid_gate(uint64_t now){
        const uint64_t target=now+250;
        uint64_t previous=panel_hid_gate_until_.load(std::memory_order_relaxed);
        while(previous<target&&!panel_hid_gate_until_.compare_exchange_weak(previous,target,std::memory_order_release,std::memory_order_relaxed)){}
    }
    bool panel_hid_gate_active(uint64_t now){
        for(;;){
            uint64_t expected=panel_hid_gate_until_.load(std::memory_order_acquire);
            if(!expected)return false;
            if(now<expected)return true;
            if(panel_hid_gate_until_.compare_exchange_strong(expected,0,std::memory_order_acq_rel))return false;
        }
    }
    bool panel_hid_blocked(uint64_t now){
        if(!panel_hid_gate_active(now))return false;
        if(observed_pad_neutral_.load(std::memory_order_acquire)){
            panel_hid_gate_until_.store(0,std::memory_order_release);
            panel_hid_release_until_.store(0,std::memory_order_relaxed);
            return false;
        }
        auto release_until=panel_hid_release_until_.load(std::memory_order_relaxed);
        if(!release_until){
            release_until=now+2000;
            panel_hid_release_until_.store(release_until,std::memory_order_relaxed);
        }
        if(now<release_until)remember_panel_hid_gate(now);
        return true;
    }
    static BOOL WINAPI read_file_hook_callback(HANDLE file,LPVOID buffer,DWORD count,LPDWORD read,LPOVERLAPPED overlapped){
        auto* self=hook_owner_;
        if(!self||!self->readfile_original_)return FALSE;
        const auto now=GetTickCount64();
        const bool panel=panel_input_active();
        if(panel){
            self->remember_panel_gate(now);
            self->remember_panel_hid_gate(now);
            self->panel_hid_release_until_.store(0,std::memory_order_relaxed);
        }
        const bool hid_tail=!panel&&self->panel_hid_blocked(now);
        const bool gate=self->active_.load(std::memory_order_acquire)||self->pad_gate_.load(std::memory_order_acquire)||panel||self->panel_gate_active(now)||hid_tail;
        const bool own=file==wuwa_touchpad::own_handle.load(std::memory_order_acquire);
        const bool target=gate&&!own&&self->sony_hid_kind(file)>0;
        if(overlapped){if(target)self->remember_hid_read(overlapped,file,buffer,count);else self->forget_hid_read(overlapped);}
        const BOOL result=self->readfile_original_(file,buffer,count,read,overlapped);
        const DWORD error=GetLastError();
        if(target){
            if(result){
                if(overlapped)self->forget_hid_read(overlapped);
                self->neutralize_hid_read(file,buffer,count);
            }else if(error!=ERROR_IO_PENDING&&overlapped)self->forget_hid_read(overlapped);
        }
        SetLastError(error);
        return result;
    }
    static BOOL WINAPI get_overlapped_hook_callback(HANDLE file,LPOVERLAPPED overlapped,LPDWORD transferred,BOOL wait){
        auto* self=hook_owner_;
        if(!self||!self->overlapped_original_)return FALSE;
        const BOOL result=self->overlapped_original_(file,overlapped,transferred,wait);
        const DWORD error=GetLastError();
        self->finish_hid_read(file,overlapped,result,error);
        SetLastError(error);
        return result;
    }
    static BOOL WINAPI get_overlapped_ex_hook_callback(HANDLE file,LPOVERLAPPED overlapped,LPDWORD transferred,DWORD ms,BOOL alertable){
        auto* self=hook_owner_;
        if(!self||!self->overlapped_ex_original_)return FALSE;
        const BOOL result=self->overlapped_ex_original_(file,overlapped,transferred,ms,alertable);
        const DWORD error=GetLastError();
        self->finish_hid_read(file,overlapped,result,error);
        SetLastError(error);
        return result;
    }
    void ensure_hid_gate_hook(){
        if(hid_gate_hook_installed_||hid_gate_hook_failed_)return;
        HMODULE module=GetModuleHandleW(L"kernelbase.dll");
        if(!module)module=GetModuleHandleW(L"kernel32.dll");
        if(!module)return;
        if(!hid_get_attributes_){
            const HMODULE hid=LoadLibraryW(L"hid.dll");
            if(hid)hid_get_attributes_=reinterpret_cast<HidGetAttributes>(GetProcAddress(hid,"HidD_GetAttributes"));
        }
        const auto read=GetProcAddress(module,"ReadFile");
        if(!read){hid_gate_hook_failed_=true;return;}
        hook_owner_=this;
        safetyhook::InlineHook read_hook=safetyhook::create_inline(reinterpret_cast<void*>(read),reinterpret_cast<void*>(&Controller::read_file_hook_callback),safetyhook::InlineHook::StartDisabled);
        if(!read_hook){hid_gate_hook_failed_=true;return;}
        const auto read_original=read_hook.original<ReadFileFn>();
        if(!read_original){hid_gate_hook_failed_=true;return;}
        safetyhook::InlineHook overlapped_hook;
        GetOverlappedFn overlapped_original{};
        if(const auto address=GetProcAddress(module,"GetOverlappedResult")){
            overlapped_hook=safetyhook::create_inline(reinterpret_cast<void*>(address),reinterpret_cast<void*>(&Controller::get_overlapped_hook_callback),safetyhook::InlineHook::StartDisabled);
            if(overlapped_hook)overlapped_original=overlapped_hook.original<GetOverlappedFn>();
            if(!overlapped_original)overlapped_hook.reset();
        }
        safetyhook::InlineHook overlapped_ex_hook;
        GetOverlappedExFn overlapped_ex_original{};
        if(const auto address=GetProcAddress(module,"GetOverlappedResultEx")){
            overlapped_ex_hook=safetyhook::create_inline(reinterpret_cast<void*>(address),reinterpret_cast<void*>(&Controller::get_overlapped_ex_hook_callback),safetyhook::InlineHook::StartDisabled);
            if(overlapped_ex_hook)overlapped_ex_original=overlapped_ex_hook.original<GetOverlappedExFn>();
            if(!overlapped_ex_original)overlapped_ex_hook.reset();
        }
        readfile_original_=read_original;overlapped_original_=overlapped_original;overlapped_ex_original_=overlapped_ex_original;
        if(!read_hook.enable()){readfile_original_=nullptr;overlapped_original_=nullptr;overlapped_ex_original_=nullptr;hid_gate_hook_failed_=true;return;}
        readfile_hook_=std::move(read_hook);
        if(overlapped_original){
            overlapped_hook_=std::move(overlapped_hook);
            if(!overlapped_hook_.enable()){overlapped_hook_.reset();overlapped_original_=nullptr;}
        }
        if(overlapped_ex_original){
            overlapped_ex_hook_=std::move(overlapped_ex_hook);
            if(!overlapped_ex_hook_.enable()){overlapped_ex_hook_.reset();overlapped_ex_original_=nullptr;}
        }
        hid_gate_hook_installed_=true;
    }
    int sony_hid_kind(HANDLE handle){
        if(!handle)return 0;
        {
            std::scoped_lock lock(hid_handle_mutex_);
            for(size_t i=0;i<hid_handle_count_;++i)if(hid_handles_[i].handle==handle)return hid_handles_[i].kind;
        }
        int kind=0;
        struct Attributes{DWORD size;USHORT vendor;USHORT product;USHORT version;};
        if(hid_get_attributes_){
            Attributes attributes{};attributes.size=sizeof(attributes);
            if(hid_get_attributes_(handle,&attributes)&&attributes.vendor==0x054C){
                if(attributes.product==0x0ce6||attributes.product==0x0df2)kind=2;
                else if(attributes.product==0x05c4||attributes.product==0x09cc)kind=1;
            }
        }
        {
            std::scoped_lock lock(hid_handle_mutex_);
            if(hid_handle_count_<hid_handles_.size())hid_handles_[hid_handle_count_++]={handle,kind};
            else hid_handles_[0]={handle,kind};
        }
        return kind;
    }
    bool neutralize_hid_read(HANDLE handle,void* buffer,DWORD bytes){
        if(!buffer||bytes<10)return false;
        const int kind=sony_hid_kind(handle);
        if(kind==0)return false;
        BYTE* data=static_cast<BYTE*>(buffer);
        bool any=kind==2?wuwa_touchpad::neutral_sony_report(true,data,bytes):
                        wuwa_touchpad::neutral_sony_report(false,data,bytes);
        if(!any)any=wuwa_touchpad::neutral_sony_report_auto(data,bytes);
        if(any)++diag_hid_gate_reads_;
        return any;
    }
    void remember_hid_read(OVERLAPPED* overlapped,HANDLE handle,void* buffer,DWORD bytes){
        std::scoped_lock lock(pending_read_mutex_);
        for(size_t i=0;i<pending_read_count_;++i)if(pending_reads_[i].overlapped==overlapped){pending_reads_[i]={overlapped,handle,buffer,bytes};return;}
        if(pending_read_count_<pending_reads_.size())pending_reads_[pending_read_count_++]={overlapped,handle,buffer,bytes};
        else pending_reads_[0]={overlapped,handle,buffer,bytes};
    }
    void forget_hid_read(OVERLAPPED* overlapped){
        std::scoped_lock lock(pending_read_mutex_);
        for(size_t i=0;i<pending_read_count_;++i)if(pending_reads_[i].overlapped==overlapped){
            pending_reads_[i]=pending_reads_[--pending_read_count_];pending_reads_[pending_read_count_]={};return;
        }
    }
    void finish_hid_read(HANDLE file,OVERLAPPED* overlapped,BOOL result,DWORD error){
        if(!overlapped)return;
        if(!result){
            if(error!=ERROR_IO_INCOMPLETE)forget_hid_read(overlapped);
            return;
        }
        PendingHidRead pending{};
        {
            std::scoped_lock lock(pending_read_mutex_);
            bool found=false;
            for(size_t i=0;i<pending_read_count_;++i)if(pending_reads_[i].overlapped==overlapped){
                pending=pending_reads_[i];pending_reads_[i]=pending_reads_[--pending_read_count_];pending_reads_[pending_read_count_]={};found=true;break;
            }
            if(!found)return;
        }
        if(pending.handle==file)neutralize_hid_read(pending.handle,pending.buffer,pending.bytes);
    }
    UINT on_raw_get_data(HRAWINPUT raw,UINT command,LPVOID data,PUINT size,UINT header);
    UINT on_raw_get_buffer(PRAWINPUT data,PUINT size,UINT header);
    void capture_raw_mouse(RAWINPUT* packet);
    bool neutralize_raw_hid(RAWINPUT* packet);

    DWORD on_pad_read(size_t index,DWORD slot,XINPUT_STATE* state){
        const auto original=pad_originals_[index];
        if(!original||!state)return ERROR_DEVICE_NOT_CONNECTED;
        const DWORD result=original(slot,state);
        if(result!=ERROR_SUCCESS)return result;
        const auto now=GetTickCount64();
        if(pad_read_bypass_depth>0){
            if(panel_input_active()){
                remember_panel_gate(now);
                panel_release_until_.store(0,std::memory_order_relaxed);
                idle_pad_chord_down_.store(false,std::memory_order_release);
                pad_chord_release_required_.store(true,std::memory_order_release);
            }
            return result;
        }
        const bool panel=panel_input_active();
        if(panel){
            remember_panel_gate(now);
            panel_release_until_.store(0,std::memory_order_relaxed);
            pad_chord_release_required_.store(true,std::memory_order_release);
        }
        if(pad_gate_.load(std::memory_order_acquire)||active_.load(std::memory_order_acquire)||panel){
            idle_pad_chord_down_.store(false,std::memory_order_release);
            state->Gamepad=XINPUT_GAMEPAD{};
            return result;
        }
        if(panel_gate_active(now)){
            const auto& pad=state->Gamepad;
            const bool neutral=pad.wButtons==0&&pad.bLeftTrigger<32&&pad.bRightTrigger<32&&
                std::abs(pad.sThumbLX)<9000&&std::abs(pad.sThumbLY)<9000&&std::abs(pad.sThumbRX)<9000&&std::abs(pad.sThumbRY)<9000;
            if(neutral){
                panel_gate_until_.store(0,std::memory_order_release);
                panel_release_until_.store(0,std::memory_order_relaxed);
            }else{
                idle_pad_chord_down_.store(false,std::memory_order_release);
                pad_chord_release_required_.store(true,std::memory_order_release);
                auto release_until=panel_release_until_.load(std::memory_order_relaxed);
                if(!release_until){
                    release_until=now+2000;
                    panel_release_until_.store(release_until,std::memory_order_relaxed);
                }
                if(now<release_until)remember_panel_gate(now);
                state->Gamepad=XINPUT_GAMEPAD{};
                return result;
            }
        }
        const WORD chord=toggle_chord_.load(std::memory_order_relaxed);
        const bool chord_down=chord&&(state->Gamepad.wButtons&chord)==chord;
        if(!chord_down)pad_chord_release_required_.store(false,std::memory_order_release);
        const bool chord_was_down=idle_pad_chord_down_.exchange(chord_down,std::memory_order_acq_rel);
        if(chord_down&&!chord_was_down&&!armed_.load(std::memory_order_acquire)&&
           enter_allowed_.load(std::memory_order_acquire)&&!pad_gate_.load(std::memory_order_acquire)&&
           !pad_chord_release_required_.load(std::memory_order_acquire))
            wuwa_settings::notify_freecam(3,GetTickCount64());
        if(armed_.load(std::memory_order_acquire)&&chord_down&&!pad_chord_release_required_.load(std::memory_order_acquire)){
            use_hid_.store(false,std::memory_order_release);
            entry_buttons_.store(state->Gamepad.wButtons,std::memory_order_relaxed);
            if(arm_enter()){++diag_pad_entries_;state->Gamepad=XINPUT_GAMEPAD{};}
        }
        return result;
    }
    bool ensure_pad_hook(){
        if(pad_hook_tried_)return pad_hook_installed_;
        pad_hook_tried_=true;
        hook_owner_=this;
        ensure_hid_gate_hook();
        const wchar_t* names[2]{L"xinput1_4.dll",L"xinput1_3.dll"};
        for(size_t i=0;i<2;++i){
            HMODULE module=LoadLibraryExW(names[i],nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            if(!module)continue;
            const auto address=GetProcAddress(module,"XInputGetState");
            if(!address)continue;
            if(!raw_reader_)raw_reader_=reinterpret_cast<GetState>(address);
            void* targets[2]{
                i==0?reinterpret_cast<void*>(&Controller::pad_hook_1_4):reinterpret_cast<void*>(&Controller::pad_hook_1_3),
                i==0?reinterpret_cast<void*>(&Controller::pad_hook_1_4_ex):reinterpret_cast<void*>(&Controller::pad_hook_1_3_ex)};
            FARPROC entries[2]{address,GetProcAddress(module,reinterpret_cast<LPCSTR>(MAKEINTRESOURCEA(100)))};
            for(size_t j=0;j<2;++j){
                const size_t index=i*2+j;
                if(!entries[j])continue;
                safetyhook::InlineHook hook=safetyhook::create_inline(reinterpret_cast<void*>(entries[j]),targets[j],safetyhook::InlineHook::StartDisabled);
                if(!hook)continue;
                const auto original=hook.original<GetState>();
                if(!original)continue;
                pad_originals_[index]=original;
                pad_hooks_[index]=std::move(hook);
                if(!pad_hooks_[index].enable()){pad_originals_[index]=nullptr;pad_hooks_[index].reset();continue;}
                if(!pad_hook_installed_)pad_reader_=pad_originals_[index];
                pad_hook_installed_=true;
            }
        }
        if(!pad_hook_installed_)pad_reader_=raw_reader_;
        HMODULE user=GetModuleHandleW(L"user32.dll");
        if(user){
            FARPROC data=GetProcAddress(user,"GetRawInputData"),buffer=GetProcAddress(user,"GetRawInputBuffer");
            if(data){
                safetyhook::InlineHook hook=safetyhook::create_inline(reinterpret_cast<void*>(data),reinterpret_cast<void*>(&Controller::raw_data_hook_callback),safetyhook::InlineHook::StartDisabled);
                if(hook){const auto original=hook.original<RawGetData>();if(original){raw_data_original_=original;raw_data_hook_=std::move(hook);if(raw_data_hook_.enable())raw_data_hook_installed_=true;else{raw_data_original_=nullptr;raw_data_hook_.reset();}}}
            }
            if(buffer){
                safetyhook::InlineHook hook=safetyhook::create_inline(reinterpret_cast<void*>(buffer),reinterpret_cast<void*>(&Controller::raw_buffer_hook_callback),safetyhook::InlineHook::StartDisabled);
                if(hook){const auto original=hook.original<RawGetBuffer>();if(original){raw_buffer_original_=original;raw_buffer_hook_=std::move(hook);if(raw_buffer_hook_.enable())raw_buffer_hook_installed_=true;else{raw_buffer_original_=nullptr;raw_buffer_hook_.reset();}}}
            }
        }
        return pad_hook_installed_;
    }
    bool arm_enter(){
        if(!armed_.load(std::memory_order_acquire)||exit_requested_.load(std::memory_order_acquire))return false;
        bool expected=false;
        if(!active_.compare_exchange_strong(expected,true,std::memory_order_acq_rel))return false;
        if(pad_hook_installed_)pad_gate_.store(true,std::memory_order_release);
        exit_requested_.store(false,std::memory_order_release);exit_cause_.store(0,std::memory_order_release);
        pending_mouse_x_.store(0,std::memory_order_relaxed);
        pending_mouse_y_.store(0,std::memory_order_relaxed);
        return true;
    }
    bool read_pad_state(XINPUT_STATE& state)const{
        if(!pad_reader_)return false;
        bool any{};
        for(DWORD slot=0;slot<XUSER_MAX_COUNT;++slot){
            XINPUT_STATE current{};
            if(pad_reader_(slot,&current)==ERROR_SUCCESS){state=current;any=true;}
        }
        return any;
    }
    bool current_gamepad(XINPUT_GAMEPAD& pad) const {
        if(panel_input_active())return false;
        if(use_hid_.load(std::memory_order_acquire)){
            std::scoped_lock lock(observed_mutex_);
            const auto now=GetTickCount64();
            if(observed_pad_.connected&&observed_pad_.tick&&now>=observed_pad_.tick&&now-observed_pad_.tick<=300){
                pad=XINPUT_GAMEPAD{};
                pad.wButtons=observed_pad_.buttons;
                pad.sThumbLX=static_cast<SHORT>(std::clamp(observed_pad_.lx,-32768,32767));
                pad.sThumbLY=static_cast<SHORT>(std::clamp(observed_pad_.ly,-32768,32767));
                pad.sThumbRX=static_cast<SHORT>(std::clamp(observed_pad_.rx,-32768,32767));
                pad.sThumbRY=static_cast<SHORT>(std::clamp(observed_pad_.ry,-32768,32767));
                pad.bLeftTrigger=static_cast<BYTE>(std::clamp(observed_pad_.lt,0,255));
                pad.bRightTrigger=static_cast<BYTE>(std::clamp(observed_pad_.rt,0,255));
                return true;
            }
        }
        XINPUT_STATE state{};
        if(read_pad_state(state)){pad=state.Gamepad;return true;}
        return false;
    }
    void latch_gamepad(){
        pad_latches_ready_=false;pad_b_was_down_=false;pad_chord_was_down_=false;
        WORD buttons=entry_buttons_.exchange(0,std::memory_order_acq_rel);
        bool any=buttons!=0;
        XINPUT_GAMEPAD pad{};
        if(current_gamepad(pad)){buttons|=pad.wButtons;any=true;}
        if(!panel_input_active()&&pad_reader_){
            XINPUT_STATE live{};
            for(DWORD slot=0;slot<XUSER_MAX_COUNT;++slot)
                if(pad_reader_(slot,&live)==ERROR_SUCCESS){buttons|=live.Gamepad.wButtons;any=true;}
        }
        if(!any)return;
        const WORD chord=toggle_chord_.load(std::memory_order_relaxed);
        pad_b_was_down_=(buttons&XINPUT_GAMEPAD_B)!=0;
        pad_chord_was_down_=chord&&(buttons&chord)==chord;
        pad_latches_ready_=true;
    }
    static uint32_t async_modifiers(){
        const bool ctrl=((GetAsyncKeyState(VK_CONTROL)|GetAsyncKeyState(VK_LCONTROL)|GetAsyncKeyState(VK_RCONTROL))&0x8000)!=0;
        const bool shift=((GetAsyncKeyState(VK_SHIFT)|GetAsyncKeyState(VK_LSHIFT)|GetAsyncKeyState(VK_RSHIFT))&0x8000)!=0;
        const bool alt=((GetAsyncKeyState(VK_MENU)|GetAsyncKeyState(VK_LMENU)|GetAsyncKeyState(VK_RMENU))&0x8000)!=0;
        return (ctrl?1u:0u)|(shift?2u:0u)|(alt?4u:0u);
    }
    static float deadzone(float value){
        const float magnitude=std::abs(value);
        if(magnitude<=pad_deadzone)return 0.0f;
        return std::copysign((magnitude-pad_deadzone)/(1.0f-pad_deadzone),value);
    }
    bool on_key_message(UINT message,WPARAM wparam,LPARAM lparam,bool can_enter);
    bool on_mouse_message(UINT message,WPARAM wparam,LPARAM lparam);
    Input sample_input(float dt);
    void step_input(const Input& input,float dt);

public:
    struct Options { int fov{100},speed_mps{8},boost_mps{32},slow_mps{2},range_m{50}; bool cursor_look{}; int cursor_center_x{},cursor_center_y{}; };
    Controller()=default;
    Controller(const Controller&)=delete;
    Controller& operator=(const Controller&)=delete;

    bool active()const{return active_.load(std::memory_order_acquire);}
    bool exit_requested()const{return exit_requested_.load(std::memory_order_acquire);}
    bool pad_hook_installed()const{return pad_hook_installed_;}
    bool raw_hook_installed()const{return raw_data_hook_installed_||raw_buffer_hook_installed_;}
    uint64_t raw_records()const{return diag_raw_records_.load(std::memory_order_relaxed);}
    uint64_t raw_motion_records()const{return diag_raw_motion_.load(std::memory_order_relaxed);}
    uint64_t wm_mouse_messages()const{return diag_wm_mouse_.load(std::memory_order_relaxed);}
    uint64_t raw_wheel_records()const{return diag_wheel_.load(std::memory_order_relaxed);}
    uint64_t hid_records()const{return diag_hid_records_.load(std::memory_order_relaxed);}
    uint64_t hid_gate_reads()const{return diag_hid_gate_reads_.load(std::memory_order_relaxed);}
    bool hid_gate_hook_installed()const{return hid_gate_hook_installed_;}
    bool armed()const{return armed_.load(std::memory_order_acquire);}
    bool pad_gate()const{return pad_gate_.load(std::memory_order_acquire);}
    UINT configured_key()const{return toggle_keyboard_.load(std::memory_order_relaxed)&0xffffu;}
    uint32_t configured_modifiers()const{return toggle_keyboard_.load(std::memory_order_relaxed)>>16;}
    WORD configured_chord()const{return toggle_chord_.load(std::memory_order_relaxed);}
    int exit_cause()const{return exit_cause_.load(std::memory_order_acquire);}
    uint64_t diag_key_attempts()const{return diag_key_attempts_.load(std::memory_order_relaxed);}
    uint64_t diag_key_entries()const{return diag_key_entries_.load(std::memory_order_relaxed);}
    uint64_t diag_pad_reads()const{return diag_pad_reads_.load(std::memory_order_relaxed);}
    uint64_t diag_pad_chords()const{return diag_pad_chords_.load(std::memory_order_relaxed);}
    uint64_t diag_pad_entries()const{return diag_pad_entries_.load(std::memory_order_relaxed);}
    uint64_t diag_exit_key()const{return diag_exit_key_.load(std::memory_order_relaxed);}
    uint64_t diag_exit_pad()const{return diag_exit_pad_.load(std::memory_order_relaxed);}
#ifdef WUWA_SIDE_FIXTURE
    void fixture_freecam_step(float forward,float strafe,float vertical,float yaw,float pitch,bool boost,bool slow,float dt){
        Input input{forward,strafe,vertical,yaw,pitch,boost,slow};
        step_input(input,dt);
    }
#endif
    void configure_activation(UINT key,uint32_t modifiers,WORD chord){
        toggle_keyboard_.store(static_cast<uint32_t>(key)|(modifiers<<16),std::memory_order_relaxed);
        toggle_chord_.store(chord,std::memory_order_relaxed);
    }
    void observe_hid(const PadObservation& obs){
        {
            std::scoped_lock lock(observed_mutex_);
            observed_pad_=obs;
        }
        observed_pad_neutral_.store(obs.connected&&obs.buttons==0&&obs.lt<32&&obs.rt<32&&
            std::abs(obs.lx)<9000&&std::abs(obs.ly)<9000&&std::abs(obs.rx)<9000&&std::abs(obs.ry)<9000,std::memory_order_release);
        enter_allowed_.store(obs.enter_allowed,std::memory_order_release);
        const WORD chord=toggle_chord_.load(std::memory_order_relaxed);
        const bool chord_down=obs.connected&&obs.playstation&&chord&&(obs.buttons&chord)==chord;
        if(obs.connected&&obs.playstation&&!chord_down)pad_chord_release_required_.store(false,std::memory_order_release);
        if(!obs.enter_allowed&&chord_down)pad_chord_release_required_.store(true,std::memory_order_release);
        const bool chord_was_down=idle_hid_chord_down_.exchange(chord_down,std::memory_order_acq_rel);
        if(chord_down&&!chord_was_down&&obs.enter_allowed&&!active_.load(std::memory_order_acquire)&&
           !armed_.load(std::memory_order_acquire)&&!pad_gate_.load(std::memory_order_acquire)&&
           !pad_chord_release_required_.load(std::memory_order_acquire))
            wuwa_settings::notify_freecam(3,GetTickCount64());
        if(!obs.connected||!obs.playstation)return;
        if(obs.enter_allowed&&!active_.load(std::memory_order_acquire)&&armed_.load(std::memory_order_acquire)&&!pad_gate_.load(std::memory_order_acquire)){
            if(chord_down&&!pad_chord_release_required_.load(std::memory_order_acquire)){
                use_hid_.store(true,std::memory_order_release);
                entry_buttons_.store(obs.buttons,std::memory_order_relaxed);
                if(arm_enter())++diag_pad_entries_;
            }
        }
    }

    void request_exit(){if(active_.load(std::memory_order_acquire)){exit_cause_.store(3,std::memory_order_release);exit_requested_.store(true,std::memory_order_release);}}

    // I arm entering only while the pipeline accepts the current gameplay view.
    void set_armed(bool value){
        if(value&&!active_.load(std::memory_order_acquire)){ensure_pad_hook();ensure_hid_gate_hook();armed_.store(true,std::memory_order_release);}
        else armed_.store(false,std::memory_order_release);
    }

    bool on_window_message(UINT message,WPARAM wparam,LPARAM lparam,bool can_enter){
        if(message==WM_KILLFOCUS||(message==WM_ACTIVATEAPP&&!wparam)||message==WM_CANCELMODE){
            held_keys_.fill(false);held_mouse_.fill(false);
            pending_mouse_x_.store(0,std::memory_order_relaxed);pending_mouse_y_.store(0,std::memory_order_relaxed);
            if(active_.load(std::memory_order_acquire)){exit_cause_.store(4,std::memory_order_release);exit_requested_.store(true,std::memory_order_release);}
            return false;
        }
        switch(message){
        case WM_KEYDOWN:case WM_KEYUP:case WM_SYSKEYDOWN:case WM_SYSKEYUP:
            return on_key_message(message,wparam,lparam,can_enter);
        case WM_CHAR:case WM_SYSCHAR:case WM_DEADCHAR:case WM_SYSDEADCHAR:
            return active_.load(std::memory_order_acquire);
        default:
            return on_mouse_message(message,wparam,lparam);
        }
    }

    // I clear the gate only after the held buttons settle so releasing the exit chord cannot fire a game action.
    void service_idle(){
        if(pad_gate_.load(std::memory_order_acquire)&&!active_.load(std::memory_order_acquire)){
            auto is_neutral=[](const XINPUT_GAMEPAD& pad){
                return pad.wButtons==0&&pad.bLeftTrigger<32&&pad.bRightTrigger<32&&
                    std::abs(pad.sThumbLX)<9000&&std::abs(pad.sThumbLY)<9000&&
                    std::abs(pad.sThumbRX)<9000&&std::abs(pad.sThumbRY)<9000;
            };
            XINPUT_GAMEPAD pad{};
            bool neutral=!current_gamepad(pad)||is_neutral(pad);
            if(pad_reader_){
                XINPUT_STATE live{};
                for(DWORD slot=0;slot<XUSER_MAX_COUNT;++slot)
                    if(pad_reader_(slot,&live)==ERROR_SUCCESS&&!is_neutral(live.Gamepad))neutral=false;
            }
            if(neutral||GetTickCount64()>=pad_gate_tail_until_)pad_gate_.store(false,std::memory_order_release);
        }
        if(panel_input_active())return;
        if(active_.load(std::memory_order_acquire)||!armed_.load(std::memory_order_acquire)||!pad_hook_installed_||pad_gate_.load(std::memory_order_acquire))return;
        XINPUT_GAMEPAD pad{};
        const WORD chord=toggle_chord_.load(std::memory_order_relaxed);
        if(chord&&current_gamepad(pad)){
            ++diag_pad_reads_;
            const bool chord_down=(pad.wButtons&chord)==chord;
            if(!chord_down)pad_chord_release_required_.store(false,std::memory_order_release);
            if(chord_down&&!pad_chord_release_required_.load(std::memory_order_acquire)){
                ++diag_pad_chords_;
                entry_buttons_.store(pad.wButtons,std::memory_order_relaxed);
                if(arm_enter())++diag_pad_entries_;
            }
        }
    }

    void begin_session(const View& start,const std::array<float,3>& origin,const Options& options){
        view_=start;
        view_.fov=static_cast<float>(std::clamp(options.fov,1,179));
        view_.pose.rotation[0]=std::clamp(view_.pose.rotation[0],-89.0f,89.0f);
        view_.pose.rotation[1]=std::remainder(view_.pose.rotation[1],360.0f);
        view_.pose.rotation[2]=0.0f;
        has_view_=true;last_tick_=0;
        speed_cm_=static_cast<float>(std::clamp(options.speed_mps,1,30))*100.0f;
        boost_cm_=static_cast<float>(std::clamp(options.boost_mps,1,100))*100.0f;
        slow_cm_=static_cast<float>(std::clamp(options.slow_mps,1,20))*100.0f;
        const float configured_range_cm=static_cast<float>(std::clamp(options.range_m,10,100))*100.0f;
        const float dx=view_.pose.location[0]-origin[0],dy=view_.pose.location[1]-origin[1],dz=view_.pose.location[2]-origin[2];
        const float initial=std::sqrt(dx*dx+dy*dy+dz*dz);
        // I keep an already wider entry view inside the effective bound so entering never snaps the camera inward.
        limit_cm_=std::max(configured_range_cm,initial);
        cursor_look_=options.cursor_look;cursor_known_=false;cursor_restore_valid_=false;
        cursor_center_x_=options.cursor_center_x;cursor_center_y_=options.cursor_center_y;
        if(cursor_look_){
            POINT cursor{};
            if(GetCursorPos(&cursor)){cursor_restore_=cursor;cursor_restore_valid_=true;cursor_last_x_=cursor.x;cursor_last_y_=cursor.y;cursor_known_=true;}
        }
        latch_gamepad();
    }
    View update(uint64_t now,const std::array<float,3>& origin){
        if(!has_view_)return view_;
        float dt=0.0f;
        if(last_tick_&&now>last_tick_)dt=std::min(static_cast<float>(now-last_tick_)*0.001f,0.1f);
        last_tick_=now;
        step_input(sample_input(dt),dt);
        const float dx=view_.pose.location[0]-origin[0],dy=view_.pose.location[1]-origin[1],dz=view_.pose.location[2]-origin[2];
        const float distance=std::sqrt(dx*dx+dy*dy+dz*dz);
        if(distance>limit_cm_&&distance>0.0001f){
            const float scale=limit_cm_/distance;
            view_.pose.location[0]=origin[0]+dx*scale;
            view_.pose.location[1]=origin[1]+dy*scale;
            view_.pose.location[2]=origin[2]+dz*scale;
        }
        return view_;
    }
    View current()const{return view_;}
    bool has_view()const{return has_view_;}

    // I let the pipeline drop the takeover without touching the game's saved selection.
    void complete_exit(){
        pad_gate_tail_until_=GetTickCount64()+2000;
        active_.store(false,std::memory_order_release);
        exit_requested_.store(false,std::memory_order_release);
        armed_.store(false,std::memory_order_release);
        pending_mouse_x_.store(0,std::memory_order_relaxed);pending_mouse_y_.store(0,std::memory_order_relaxed);
        entry_buttons_.store(0,std::memory_order_relaxed);
        pad_chord_release_required_.store(true,std::memory_order_release);
        DWORD foreground_pid{};const HWND foreground=GetForegroundWindow();
        const bool own_foreground=foreground&&GetWindowThreadProcessId(foreground,&foreground_pid)&&foreground_pid==GetCurrentProcessId();
        if(cursor_look_&&cursor_restore_valid_&&own_foreground)SetCursorPos(cursor_restore_.x,cursor_restore_.y);
        cursor_look_=false;cursor_known_=false;cursor_restore_valid_=false;
        has_view_=false;last_tick_=0;pad_latches_ready_=false;
    }
    void abort(){
        complete_exit();
        pad_gate_.store(false,std::memory_order_release);
    }
};

inline bool Controller::on_key_message(UINT message,WPARAM wparam,LPARAM lparam,bool can_enter){
    const bool down=message==WM_KEYDOWN||message==WM_SYSKEYDOWN;
    const bool up=message==WM_KEYUP||message==WM_SYSKEYUP;
    if(!down&&!up)return false;
    const UINT key=static_cast<UINT>(wparam);
    const bool repeated=(static_cast<uintptr_t>(lparam)&(uintptr_t{1}<<30))!=0;
    const uint32_t packed=toggle_keyboard_.load(std::memory_order_relaxed);
    const UINT configured_key=packed&0xffffu;
    const uint32_t configured_modifiers=packed>>16;
    if(active_.load(std::memory_order_acquire)){
        if(key<held_keys_.size())held_keys_[key]=down;
        if(down&&!repeated&&(key==configured_key||key==VK_ESCAPE)){exit_cause_.store(1,std::memory_order_release);++diag_exit_key_;exit_requested_.store(true,std::memory_order_release);}
        return true;
    }
    if(key>=held_keys_.size())return false;
    if(down&&!repeated&&key==configured_key){
        ++diag_key_attempts_;
        const bool modifiers_ok=async_modifiers()==configured_modifiers;
        if(can_enter&&armed_.load(std::memory_order_acquire)&&modifiers_ok){
        held_keys_.fill(false);held_mouse_.fill(false);
        if(arm_enter()){
            ++diag_key_entries_;
            held_keys_[key]=true;
            return true;
        }
        }else if(can_enter&&modifiers_ok&&!armed_.load(std::memory_order_acquire)){
            wuwa_settings::notify_freecam(3,GetTickCount64());
        }
        if(active_.load(std::memory_order_acquire))return true;
    }
    if(held_keys_[key]){
        if(up)held_keys_[key]=false;
        return true;
    }
    return false;
}

inline bool Controller::neutralize_raw_hid(RAWINPUT* packet){
    if(!packet||packet->header.dwType!=RIM_TYPEHID)return false;
    int product=-1;
    if(packet->header.hDevice){
        RID_DEVICE_INFO info{};info.cbSize=sizeof(info);UINT length=sizeof(info);
        if(GetRawInputDeviceInfoW(packet->header.hDevice,RIDI_DEVICEINFO,&info,&length)==UINT(-1))return false;
        if(info.dwType!=RIM_TYPEHID||info.hid.dwVendorId!=0x054C||info.hid.usUsagePage!=1||info.hid.usUsage!=5)return false;
        product=info.hid.dwProductId;
    }
    RAWHID& hid=packet->data.hid;
    if(!hid.dwSizeHid||!hid.dwCount||!hid.bRawData)return false;
    bool any=false;
    for(DWORD i=0;i<hid.dwCount;++i){
        BYTE* report=hid.bRawData+i*hid.dwSizeHid;
        if(product>=0){
            const bool dualsense=product==0x0ce6||product==0x0df2;
            if(!dualsense&&product!=0x05c4&&product!=0x09cc)continue;
            any|=wuwa_touchpad::neutral_sony_report(dualsense,report,hid.dwSizeHid);
        }else any|=wuwa_touchpad::neutral_sony_report_auto(report,hid.dwSizeHid);
    }
    if(any)++diag_hid_records_;
    return any;
}

inline void Controller::capture_raw_mouse(RAWINPUT* packet){
    if(!packet||packet->header.dwType!=RIM_TYPEMOUSE)return;
    ++diag_raw_records_;
    auto& mouse=packet->data.mouse;
    if(!(mouse.usFlags&MOUSE_MOVE_ABSOLUTE)&&(mouse.lLastX||mouse.lLastY)){
        pending_mouse_x_.fetch_add(mouse.lLastX,std::memory_order_relaxed);
        pending_mouse_y_.fetch_add(mouse.lLastY,std::memory_order_relaxed);
        ++diag_raw_motion_;
    }
    if(mouse.usButtonFlags&RI_MOUSE_WHEEL)++diag_wheel_;
    mouse.lLastX=0;mouse.lLastY=0;mouse.usButtonFlags=0;mouse.usButtonData=0;
}

inline UINT Controller::on_raw_get_data(HRAWINPUT raw,UINT command,LPVOID data,PUINT size,UINT header){
    const auto original=raw_data_original_;
    if(!original)return 0;
    const UINT result=original(raw,command,data,size,header);
    if(result==static_cast<UINT>(-1)||result==0||!data||command!=RID_INPUT)return result;
    if(result<sizeof(RAWINPUTHEADER))return result;
    auto* packet=reinterpret_cast<RAWINPUT*>(data);
    const bool active=active_.load(std::memory_order_acquire);
    if(packet->header.dwType==RIM_TYPEHID){
        const auto now=GetTickCount64();
        const bool panel=panel_input_active();
        if(panel){
            remember_panel_gate(now);
            remember_panel_hid_gate(now);
            panel_hid_release_until_.store(0,std::memory_order_relaxed);
        }
        const bool hid_tail=!panel&&panel_hid_blocked(now);
        if(active||pad_gate_.load(std::memory_order_acquire)||panel||panel_gate_active(now)||hid_tail)neutralize_raw_hid(packet);
        return result;
    }
    if(!active||packet->header.dwType!=RIM_TYPEMOUSE||result<offsetof(RAWINPUT,data)+sizeof(RAWMOUSE))return result;
    // I accumulate each raw handle once on the game's read before returning a neutral mouse record.
    thread_local std::array<uintptr_t,8> recent{};
    thread_local size_t next{};
    const uintptr_t handle=reinterpret_cast<uintptr_t>(raw);
    bool duplicate=false;
    if(handle)for(const auto value:recent)if(value==handle){duplicate=true;break;}
    if(duplicate){
        auto& mouse=packet->data.mouse;
        mouse.lLastX=0;mouse.lLastY=0;mouse.usButtonFlags=0;mouse.usButtonData=0;
    }else{
        capture_raw_mouse(packet);
        if(handle)recent[next++%recent.size()]=handle;
    }
    return result;
}

inline UINT Controller::on_raw_get_buffer(PRAWINPUT data,PUINT size,UINT header){
    const auto original=raw_buffer_original_;
    if(!original)return 0;
    const UINT count=original(data,size,header);
    if(!count||!data||!size)return count;
    const bool active=active_.load(std::memory_order_acquire);
    const auto now=GetTickCount64();
    const bool panel=panel_input_active();
    if(panel){
        remember_panel_gate(now);
        remember_panel_hid_gate(now);
        panel_hid_release_until_.store(0,std::memory_order_relaxed);
    }
    const bool hid_tail=!panel&&panel_hid_blocked(now);
    const bool hid_gate=active||pad_gate_.load(std::memory_order_acquire)||panel||panel_gate_active(now)||hid_tail;
    BYTE* cursor=reinterpret_cast<BYTE*>(data);
    const BYTE* const end=cursor+*size;
    for(UINT i=0;i<count;++i){
        if(cursor+sizeof(RAWINPUTHEADER)>end)break;
        auto* packet=reinterpret_cast<RAWINPUT*>(cursor);
        const UINT entry=packet->header.dwSize;
        if(entry<sizeof(RAWINPUTHEADER)||cursor+entry>end)break;
        if(packet->header.dwType==RIM_TYPEMOUSE){if(active)capture_raw_mouse(packet);}
        else if(packet->header.dwType==RIM_TYPEHID&&hid_gate)neutralize_raw_hid(packet);
        const uintptr_t advance=(static_cast<uintptr_t>(entry)+7u)&~static_cast<uintptr_t>(7u);
        if(advance>static_cast<uintptr_t>(end-cursor))break;
        cursor+=advance;
    }
    return count;
}

inline bool Controller::on_mouse_message(UINT message,WPARAM wparam,LPARAM lparam){
    const bool active=active_.load(std::memory_order_acquire);
    if(message==WM_INPUT){
        if(!active)return false;
        ++diag_wm_mouse_;
        if(raw_data_hook_installed_)return true;
        RAWINPUT packet{};UINT size=sizeof(packet);
        const UINT received=GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam),RID_INPUT,&packet,&size,sizeof(RAWINPUTHEADER));
        if(received!=static_cast<UINT>(-1)&&received>=offsetof(RAWINPUT,data)+sizeof(RAWMOUSE)&&
           packet.header.dwType==RIM_TYPEMOUSE&&packet.header.dwSize==received){
            const auto& mouse=packet.data.mouse;
            if(!(mouse.usFlags&MOUSE_MOVE_ABSOLUTE)&&(mouse.lLastX||mouse.lLastY)){
                pending_mouse_x_.fetch_add(mouse.lLastX,std::memory_order_relaxed);
                pending_mouse_y_.fetch_add(mouse.lLastY,std::memory_order_relaxed);
            }
        }
        return true;
    }
    if(message==WM_MOUSEMOVE)return active;
    if(message==WM_MOUSEWHEEL||message==WM_MOUSEHWHEEL){
        if(!active)return false;
        return true;
    }
    int button=-1;
    switch(message){
    case WM_LBUTTONDOWN:case WM_LBUTTONUP:case WM_LBUTTONDBLCLK:button=0;break;
    case WM_RBUTTONDOWN:case WM_RBUTTONUP:case WM_RBUTTONDBLCLK:button=1;break;
    case WM_MBUTTONDOWN:case WM_MBUTTONUP:case WM_MBUTTONDBLCLK:button=2;break;
    case WM_XBUTTONDOWN:case WM_XBUTTONUP:case WM_XBUTTONDBLCLK:button=3+(HIWORD(wparam)==XBUTTON2?1:0);break;
    default:return false;
    }
    const bool is_down=message==WM_LBUTTONDOWN||message==WM_RBUTTONDOWN||message==WM_MBUTTONDOWN||
        message==WM_XBUTTONDOWN||message==WM_LBUTTONDBLCLK||message==WM_RBUTTONDBLCLK||message==WM_MBUTTONDBLCLK||message==WM_XBUTTONDBLCLK;
    if(active){
        held_mouse_[button]=is_down;
        return true;
    }
    if(held_mouse_[button]){
        if(!is_down)held_mouse_[button]=false;
        return true;
    }
    return false;
}

inline Controller::Input Controller::sample_input(float dt){
    Input input{};
    int dx=pending_mouse_x_.exchange(0,std::memory_order_relaxed),dy=pending_mouse_y_.exchange(0,std::memory_order_relaxed);
    if(cursor_look_){
        dx=0;dy=0;
        POINT cursor{};
        if(GetCursorPos(&cursor)){
            if(cursor_known_){dx=cursor.x-cursor_last_x_;dy=cursor.y-cursor_last_y_;}
            cursor_last_x_=cursor.x;cursor_last_y_=cursor.y;cursor_known_=true;
            if(cursor_center_x_||cursor_center_y_){
                if(SetCursorPos(cursor_center_x_,cursor_center_y_)){cursor_last_x_=cursor_center_x_;cursor_last_y_=cursor_center_y_;}
            }
        }
    }
    input.yaw_degrees+=dx*mouse_degrees_per_pixel;
    input.pitch_degrees-=dy*mouse_degrees_per_pixel;
    const auto down=[&](int key){return (GetAsyncKeyState(key)&0x8000)!=0;};
    input.forward=static_cast<float>(down('W'))-static_cast<float>(down('S'));
    input.strafe=static_cast<float>(down('D'))-static_cast<float>(down('A'));
    input.vertical=static_cast<float>(down('E'))-static_cast<float>(down('Q'));
    const uint32_t modifiers=async_modifiers();
    input.boost=(modifiers&2u)!=0u;
    input.slow=(modifiers&1u)!=0u;
    if(pad_gate_.load(std::memory_order_acquire)||active_.load(std::memory_order_acquire)){
        XINPUT_GAMEPAD pad{};
        if(current_gamepad(pad)){
            input.forward+=deadzone(pad.sThumbLY/32768.0f);
            input.strafe+=deadzone(pad.sThumbLX/32768.0f);
            input.yaw_degrees+=deadzone(pad.sThumbRX/32768.0f)*pad_yaw_degrees_per_second*dt;
            input.pitch_degrees+=deadzone(pad.sThumbRY/32768.0f)*pad_pitch_degrees_per_second*dt;
            input.vertical+=static_cast<float>(static_cast<int>(pad.bRightTrigger)-static_cast<int>(pad.bLeftTrigger))/255.0f;
            input.boost=input.boost||(pad.wButtons&XINPUT_GAMEPAD_RIGHT_SHOULDER)!=0;
            input.slow=input.slow||(pad.wButtons&XINPUT_GAMEPAD_LEFT_SHOULDER)!=0;
            const bool b=(pad.wButtons&XINPUT_GAMEPAD_B)!=0;
            const WORD chord_mask=toggle_chord_.load(std::memory_order_relaxed);
            const bool chord=chord_mask!=0&&(pad.wButtons&chord_mask)==chord_mask;
            if(pad_latches_ready_){
                if((b&&!pad_b_was_down_)||(chord&&!pad_chord_was_down_)){exit_cause_.store(2,std::memory_order_release);++diag_exit_pad_;exit_requested_.store(true,std::memory_order_release);}
            }
            pad_b_was_down_=b;pad_chord_was_down_=chord;pad_latches_ready_=true;
        }
    }
    return input;
}

inline void Controller::step_input(const Input& input,float dt){
    view_.pose.rotation[0]=std::clamp(view_.pose.rotation[0]+input.pitch_degrees,-89.0f,89.0f);
    view_.pose.rotation[1]=std::remainder(view_.pose.rotation[1]+input.yaw_degrees,360.0f);
    view_.pose.rotation[2]=0.0f;
    if(dt<=0.0f)return;
    constexpr float radians=0.017453292519943295f;
    const float pitch=view_.pose.rotation[0]*radians,yaw=view_.pose.rotation[1]*radians;
    const float cp=std::cos(pitch),sp=std::sin(pitch),cy=std::cos(yaw),sy=std::sin(yaw);
    const float forward[3]{cp*cy,cp*sy,sp};
    const float right[3]{-sy,cy,0.0f};
    float move[3]{forward[0]*input.forward+right[0]*input.strafe,
                  forward[1]*input.forward+right[1]*input.strafe,
                  forward[2]*input.forward+input.vertical};
    const float length=std::sqrt(move[0]*move[0]+move[1]*move[1]+move[2]*move[2]);
    if(length>1.0f){move[0]/=length;move[1]/=length;move[2]/=length;}
    const float speed=input.slow?slow_cm_:(input.boost?boost_cm_:speed_cm_);
    const float distance=speed*dt;
    for(size_t i=0;i<3;++i)view_.pose.location[i]+=move[i]*distance;
}

inline Controller freecam;
}
