#pragma once
#include <cstdint>
#include <cmath>

namespace wuwa_body_input {
struct Frame {uint64_t epoch{},movement_revision{},action_revision{};bool valid{},forward{},backward{},left{},right{},action{},look{};};
}

namespace wuwa_body_intent {
struct Sample {
    float forward{},right{},world_x{},world_y{};
    bool straight_back(float control_yaw)const {
        if(forward>=-0.0001f||std::abs(right)>0.0001f)return false;
        const float radians=control_yaw*0.017453292519943295f;
        return world_x*std::cos(radians)+world_y*std::sin(radians)<0;
    }
    bool valid()const {
        return std::isfinite(forward)&&std::isfinite(right)&&std::isfinite(world_x)&&std::isfinite(world_y)&&
            std::abs(forward)<=2&&std::abs(right)<=2&&std::hypot(world_x,world_y)<=2;
    }
};
inline wuwa_body_input::Frame frame(wuwa_body_input::Frame base,const Sample& sample){
    // These are game-processed axes, never the retained direction cache or device bytes.
    constexpr float epsilon=0.0001f;
    base.valid=base.valid&&sample.valid();
    base.forward=sample.forward>epsilon;base.backward=sample.forward< -epsilon;
    base.left=sample.right< -epsilon;base.right=sample.right>epsilon;
    return base;
}
}
