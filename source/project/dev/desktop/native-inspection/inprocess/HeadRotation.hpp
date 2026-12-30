#pragma once
#include "AnimatedEyeAnchor.hpp"
#include <algorithm>

namespace wuwa_head_rotation {
using Vec=wuwa_eye::Vec;
using Quat=std::array<float,4>;
inline Quat multiply(const Quat& a,const Quat& b){
    return {a[3]*b[0]+a[0]*b[3]+a[1]*b[2]-a[2]*b[1],
        a[3]*b[1]-a[0]*b[2]+a[1]*b[3]+a[2]*b[0],
        a[3]*b[2]+a[0]*b[1]-a[1]*b[0]+a[2]*b[3],
        a[3]*b[3]-a[0]*b[0]-a[1]*b[1]-a[2]*b[2]};
}
inline Quat inverse(Quat q){for(size_t i=0;i<3;++i)q[i]=-q[i];return q;}
inline Quat quaternion(const Vec& rotation){
    constexpr float half=0.008726646259971648f;
    const float p=-rotation[0]*half,y=rotation[1]*half,r=-rotation[2]*half;
    return multiply(multiply({0,0,std::sin(y),std::cos(y)},{0,std::sin(p),0,std::cos(p)}),
        {std::sin(r),0,0,std::cos(r)});
}
inline Vec rotate(const Quat& q,const Vec& v){wuwa_eye::Transform t;t.rotation=q;return wuwa_eye::apply(t,v);}
inline Vec angles(const Vec& forward,const Vec& up,float fallback_yaw=0){
    constexpr float degrees=57.29577951308232f,radians=0.017453292519943295f;
    const float horizontal=std::hypot(forward[0],forward[1]);
    const float p=std::atan2(forward[2],horizontal),
        y=horizontal<0.00001f?fallback_yaw*radians:std::atan2(forward[1],forward[0]);
    const Vec right{-std::sin(y),std::cos(y),0},level_up{-std::sin(p)*std::cos(y),-std::sin(p)*std::sin(y),std::cos(p)};
    auto dot=[](const Vec& a,const Vec& b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];};
    return {p*degrees,std::remainder(y*degrees,360.0f),std::atan2(dot(up,right),dot(up,level_up))*degrees};
}
inline Vec angles(const Quat& q,float fallback_yaw=0){return angles(rotate(q,{1,0,0}),rotate(q,{0,0,1}),fallback_yaw);}
inline Quat blend(Quat a,Quat b,float amount){
    float dot{};for(size_t i=0;i<4;++i)dot+=a[i]*b[i];
    if(dot<0){for(auto& x:b)x=-x;dot=-dot;}
    const float angle=std::acos(std::clamp(dot,0.0f,1.0f)),sine=std::sin(angle);
    const float left=sine>0.0001f?std::sin((1-amount)*angle)/sine:1-amount,
        right=sine>0.0001f?std::sin(amount*angle)/sine:amount;
    Quat result{};float length{};
    for(size_t i=0;i<4;++i){result[i]=a[i]*left+b[i]*right;length+=result[i]*result[i];}
    if(length<0.0001f)return {0,0,0,1};
    for(auto& x:result)x/=std::sqrt(length);return result;
}
// The calibrated face already includes mesh rotation and gravity in world space.
class Follow {
    Vec world_{};
    float player_yaw_{},look_yaw_{};
    bool steering_ready_{};
    uint64_t tick_{};
public:
    void reset(){tick_=0;steering_ready_=false;look_yaw_=0;}
    void track(const Vec& world,uint64_t now){
        if(!recent(now))steering_ready_=false;
        world_=world;tick_=now;
    }
    bool recent(uint64_t now)const{return tick_&&now>=tick_&&now-tick_<=100;}
    Vec look(const Vec& control,float actor_yaw,bool has_heading){
        // The face already carries the actor's turn. Only add the uncompleted
        // part of the player's turn, never the previous frame's camera rotation.
        const float remaining=std::remainder(control[1]-actor_yaw,360.0f);
        if(!has_heading)look_yaw_=0;
        else if(!steering_ready_||std::abs(std::remainder(control[1]-player_yaw_,360.0f))>0.0001f)
            look_yaw_=remaining;
        else if(remaining*look_yaw_<=0)look_yaw_=0;
        else if(std::abs(remaining)<std::abs(look_yaw_))look_yaw_=remaining;
        player_yaw_=control[1];steering_ready_=has_heading;
        return angles(multiply(face_frame(),quaternion({control[0],look_yaw_,0})),world_[1]);
    }
    Quat face_frame()const{return quaternion(world_);}
};
class Position {
    Vec delta_{};
    uint64_t tick_{};
    bool ready_{};
public:
    void reset(){delta_={};tick_=0;ready_=false;}
    Vec apply(const Vec& reference,const Vec& animated,uint64_t now,const Quat& frame=Quat{0,0,0,1}){
        if(!wuwa_eye::finite(reference)||!wuwa_eye::finite(animated)){reset();return reference;}
        Vec target{};float length{};
        for(size_t i=0;i<3;++i){target[i]=animated[i]-reference[i];length+=target[i]*target[i];}
        target=rotate(inverse(frame),target);
        if(length>64){const float scale=8/std::sqrt(length);for(auto& v:target)v*=scale;}
        if(!ready_||now<tick_||now-tick_>250){reset();ready_=true;tick_=now;return reference;}
        const float dt=static_cast<float>(now-tick_),alpha=-std::expm1(-dt/65.0f);tick_=now;
        Vec change{};float step{};
        for(size_t i=0;i<3;++i){change[i]=(target[i]-delta_[i])*alpha;step+=change[i]*change[i];}
        const float budget=dt*0.12f,scale=step>budget*budget&&step>0?budget/std::sqrt(step):1;
        for(size_t i=0;i<3;++i)delta_[i]+=change[i]*scale;
        const auto world_delta=rotate(frame,delta_);Vec result=reference;
        for(size_t i=0;i<3;++i)result[i]+=world_delta[i];
        return result;
    }
};
}
