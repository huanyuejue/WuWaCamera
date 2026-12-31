#pragma once
#include <Windows.h>
#include <Xinput.h>
#include <cstdint>
#include <cstdlib>
#include <atomic>
#include <vector>

namespace wuwa_touchpad {
inline std::atomic<HANDLE> own_handle{nullptr};
enum class Direction { none, up, down };
class Swipe {
    int contact_=-1, start_x_{}, start_y_{}, dx_{}, up_{};
    uint64_t start_{};
    bool blocked_{};
public:
    // Commit on lift so a later click or second finger can still cancel the gesture.
    Direction sample(const BYTE* points,bool click,uint64_t now){
        const BYTE* point=nullptr;
        for(int i=0;i<2;++i){
            const auto* next=points+4*i;
            if(next[0]&0x80)continue;
            if(point)blocked_=true;
            point=next;
        }
        if(click)blocked_=true;
        if(!point){
            const bool swipe=!blocked_&&contact_>=0&&now-start_<=600&&std::abs(up_)>=230&&std::abs(up_)>std::abs(dx_)*3/2;
            const auto direction=up_>0?Direction::up:Direction::down;
            *this={};
            blocked_=click;
            return swipe?direction:Direction::none;
        }
        const int x=point[1]|((point[2]&15)<<8), y=(point[2]>>4)|(point[3]<<4);
        if(contact_<0){
            contact_=point[0];
            start_x_=x;
            start_y_=y;
            start_=now;
        }
        if(contact_!=point[0])blocked_=true;
        dx_=x-start_x_;
        up_=start_y_-y;
        return Direction::none;
    }
    Direction report(bool dualsense,const BYTE* data,DWORD size,uint64_t now){
        if(!size)return Direction::none;
        const bool usb=data[0]==1&&size==64;
        if(dualsense){
            if(!usb&&(data[0]!=0x31||size!=78))return Direction::none;
            const auto* body=data+(usb?1:2);
            return sample(body+32,(body[9]&2)!=0,now);
        }
        if(!usb&&(data[0]!=0x11||size!=78))return Direction::none;
        const auto* body=data+(usb?1:3);
        const int count=body[32];
        if(count>(usb?3:4))return Direction::none;
        Direction swipe=Direction::none;
        for(int i=0;i<count;++i){
            const auto dir=sample(body+34+9*i,(body[6]&2)!=0,now);
            if(dir!=Direction::none)swipe=dir;
        }
        return swipe;
    }
};

// Map the Sony face buttons by physical position. Basic Bluetooth reports use the legacy layout.
inline WORD pad_buttons(bool dualsense,const BYTE* data,DWORD size){
    if(size<8)return 0;
    const BYTE* b=nullptr;
    if(data[0]==1)b=data+(dualsense&&size==64?8:5);
    else if(dualsense&&data[0]==0x31&&size==78)b=data+9;
    else if(!dualsense&&data[0]==0x11&&size==78)b=data+7;
    else return 0;
    constexpr WORD hat[]{1,9,8,10,2,6,4,5,0,0,0,0,0,0,0,0};
    WORD mask=hat[b[0]&15];
    if(b[0]&0x10)mask|=XINPUT_GAMEPAD_X;
    if(b[0]&0x20)mask|=XINPUT_GAMEPAD_A;
    if(b[0]&0x40)mask|=XINPUT_GAMEPAD_B;
    if(b[0]&0x80)mask|=XINPUT_GAMEPAD_Y;
    if(b[1]&1)mask|=XINPUT_GAMEPAD_LEFT_SHOULDER;
    if(b[1]&2)mask|=XINPUT_GAMEPAD_RIGHT_SHOULDER;
    if(b[1]&0x10)mask|=XINPUT_GAMEPAD_BACK;
    if(b[1]&0x20)mask|=XINPUT_GAMEPAD_START;
    if(b[1]&0x40)mask|=XINPUT_GAMEPAD_LEFT_THUMB;
    if(b[1]&0x80)mask|=XINPUT_GAMEPAD_RIGHT_THUMB;
    return mask;
}
struct Axes { int lx=128,ly=128,rx=128,ry=128,lt=0,rt=0; };
inline bool pad_axes(bool dualsense,const BYTE* data,DWORD size,Axes& out){
    if(!data)return false;
    const BYTE* stick=nullptr;int left_trigger=-1,right_trigger=-1;
    if(data[0]==1&&size>=10){
        stick=data+1;left_trigger=dualsense?5:8;right_trigger=dualsense?6:9;
    }else if(dualsense&&data[0]==0x31&&size>=78){
        stick=data+2;left_trigger=6;right_trigger=7;
    }else if(!dualsense&&data[0]==0x11&&size>=78){
        stick=data+3;left_trigger=10;right_trigger=11;
    }
    if(!stick||left_trigger<0||right_trigger<0)return false;
    const Axes next{stick[0],stick[1],stick[2],stick[3],data[left_trigger],data[right_trigger]};
    out=next;return true;
}
// I write a neutral report only into the game's RawInput copy; my own touchpad handle keeps reading real input.
inline bool neutral_sony_report(bool dualsense,BYTE* data,DWORD size){
    if(!data||size<10)return false;
    int sticks=-1,triggers_l=-1,triggers_r=-1,buttons=-1;
    if(data[0]==1&&size>=10){
        sticks=1;buttons=dualsense?8:5;triggers_l=dualsense?5:8;triggers_r=dualsense?6:9;
    }else if(dualsense&&data[0]==0x31&&size>=78){
        sticks=2;triggers_l=6;triggers_r=7;buttons=9;
    }else if(!dualsense&&data[0]==0x11&&size>=78){
        sticks=3;triggers_l=10;triggers_r=11;buttons=7;
    }else return false;
    for(int i=0;i<4;++i)data[sticks+i]=0x80;
    data[triggers_l]=0;data[triggers_r]=0;
    data[buttons]=0x08;
    if(size>static_cast<DWORD>(buttons+1))data[buttons+1]=0;
    if(size>static_cast<DWORD>(buttons+2))data[buttons+2]=0;
    return true;
}
inline bool neutral_sony_report_auto(BYTE* data,DWORD size){
    if(!data||size<10)return false;
    if(data[0]==0x31)return neutral_sony_report(true,data,size);
    if(data[0]==0x11)return neutral_sony_report(false,data,size);
    // Report id 0x01 is shared by DS4 and DualSense USB layouts; without a device handle I cannot neutralize both safely.
    return false;
}
inline bool left_centered(bool dualsense,const BYTE* data,DWORD size){
    if(size<8)return false;
    const BYTE* stick=nullptr;
    if(data[0]==1)stick=data+1;
    else if(dualsense&&data[0]==0x31&&size==78)stick=data+2;
    else if(!dualsense&&data[0]==0x11&&size==78)stick=data+3;
    return stick&&std::abs(int(stick[0])-128)<=10&&std::abs(int(stick[1])-128)<=10;
}
class Reader {
    HANDLE device_=INVALID_HANDLE_VALUE;
    OVERLAPPED read_{};
    BYTE buffer_[78]{}; // One Bluetooth report, never two 64-byte USB reports.
    bool pending_{},dualsense_{};
    uint64_t next_scan_{},centered_tick_{};
    Swipe gesture_;
    WORD buttons_{};
    Axes axes_{};
    void connect(){
        UINT count=0;
        if(GetRawInputDeviceList(nullptr,&count,sizeof(RAWINPUTDEVICELIST))!=0||!count)return;
        std::vector<RAWINPUTDEVICELIST> devices(count);
        const UINT found=GetRawInputDeviceList(devices.data(),&count,sizeof(RAWINPUTDEVICELIST));
        if(found==UINT(-1))return;
        for(UINT i=0;i<found;++i){
            if(devices[i].dwType!=RIM_TYPEHID)continue;
            HANDLE id=devices[i].hDevice;
            RID_DEVICE_INFO info{};
            UINT length=info.cbSize=sizeof(info);
            if(GetRawInputDeviceInfoW(id,RIDI_DEVICEINFO,&info,&length)==UINT(-1))continue;
            const auto& hid=info.hid;
            if(hid.dwVendorId!=0x054c||hid.usUsagePage!=1||hid.usUsage!=5)continue;
            const auto pid=hid.dwProductId;
            dualsense_=pid==0x0ce6||pid==0x0df2;
            if(!dualsense_&&pid!=0x05c4&&pid!=0x09cc)continue;
            wchar_t path[512]{};
            length=512;
            if(GetRawInputDeviceInfoW(id,RIDI_DEVICENAME,path,&length)==UINT(-1))continue;
            // A separate read-only handle leaves the game's raw-input registration and output reports alone.
            device_=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
            if(device_!=INVALID_HANDLE_VALUE){own_handle.store(device_,std::memory_order_release);return;}
        }
    }
public:
    Reader()=default;
    Reader(const Reader&)=delete;
    Reader& operator=(const Reader&)=delete;
    ~Reader(){close();}
    void close(){
        if(device_==INVALID_HANDLE_VALUE)return;
        if(pending_){
            CancelIoEx(device_,&read_);
            DWORD bytes{};
            GetOverlappedResult(device_,&read_,&bytes,TRUE);
            pending_=false;
        }
        CloseHandle(device_);
        if(own_handle.load(std::memory_order_relaxed)==device_)own_handle.store(nullptr,std::memory_order_release);
        device_=INVALID_HANDLE_VALUE;
        gesture_={};
        buttons_=0;axes_={};centered_tick_=0;
    }
    bool connected()const{return device_!=INVALID_HANDLE_VALUE;}
    WORD buttons()const{return buttons_;}
    Axes axes()const{return axes_;}
    bool centered(uint64_t now)const{return centered_tick_&&now-centered_tick_<=100;}
    Direction poll(uint64_t now,bool track_swipe=true){
        if(!track_swipe)gesture_={};
        if(device_==INVALID_HANDLE_VALUE){
            if(now<next_scan_)return Direction::none;
            next_scan_=now+2000;
            connect();
            if(device_==INVALID_HANDLE_VALUE)return Direction::none;
        }
        Direction swipe=Direction::none;
        // One outstanding read. Drain queued samples without waiting on the window thread.
        for(int i=0;i<64;++i){
            DWORD bytes{};
            if(pending_){
                if(!GetOverlappedResult(device_,&read_,&bytes,FALSE)){
                    if(GetLastError()==ERROR_IO_INCOMPLETE)break;
                    pending_=false;
                    close();
                    break;
                }
                pending_=false;
            }else{
                read_={};
                if(!ReadFile(device_,buffer_,sizeof(buffer_),&bytes,&read_)){
                    if(GetLastError()==ERROR_IO_PENDING)pending_=true;
                    else close();
                    break;
                }
            }
            buttons_=pad_buttons(dualsense_,buffer_,bytes);
            Axes axes;
            if(pad_axes(dualsense_,buffer_,bytes,axes))axes_=axes;
            centered_tick_=left_centered(dualsense_,buffer_,bytes)?now:0;
            if(track_swipe){
                const auto dir=gesture_.report(dualsense_,buffer_,bytes,now);
                if(dir!=Direction::none)swipe=dir;
            }
        }
        return swipe;
    }
};
}
