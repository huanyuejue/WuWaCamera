#include "NativeActionState.hpp"
#include "BodyMovePolicy.hpp"
#include "MechaCameraDirector.hpp"
#include <cstdio>
int main(){
 for(int step:{5,10,20,40})for(int strength:{0,100,150})for(int flags:{0,512,1024,2048,4096,8192}){
  wuwa_mecha::Director camera;
  wuwa_body_move_policy::Policy policy;
  wuwa_mecha::Vec p{};
  for(int t=0;t<5000;t+=step){
   float a=std::clamp(t-1200,0,1000)*.001f;
   int move=t<300?39:t<3300?40:t<3500?45:t<4200?44:39;
   float v=move==40?2.2f:move==44?-.5f:0.f;
   p[0]+=v*step*std::cos(a);p[1]+=v*step*std::sin(a);
   p[2]+=step*(t>2200&&t<2600?-1.f:t>=2600&&t<2900?1.f:0.f);
   auto phase=wuwa_action_state::mech_phase(move);
   auto e=camera.update(1,1,1000+t,p,{0,0,1},{0,1,0},{phase,flags},strength);
   wuwa_body_input::Frame frame{};frame.valid=true;frame.action=t>=3000&&t<3100;
   auto axes=wuwa_body_intent::frame(frame,{t<1500?-1.f:0.f,t>1000&&t<1300?.5f:0.f,-1.f,0.f});
   auto d=policy.update(t<1500?0.f:180.f,a*50.f,-100,0,axes,t<4000?1:2,1000+t,true,true,true,flags==0);
   printf("%a %a %a %a %a %a %a %a %a %a %d %d %d %s\n",e.pitch,e.yaw,e.roll,e.fov,e.lift,e.retreat,e.offset[0],e.offset[1],e.offset[2],d.yaw,d.apply,d.held,d.rebased,d.reason);
  }
 }
}
