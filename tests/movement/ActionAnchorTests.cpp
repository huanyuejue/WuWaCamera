#include "NativeActionState.hpp"
#include <vector>
#include <sstream>
#include <iostream>
#include <stdexcept>
namespace {
size_t checks{};
void check(bool value,const char* text){++checks;if(!value)throw std::runtime_error(text);}
constexpr uintptr_t image=0x140000000ULL;
bool bad_code{},bad_enum{},bad_derived{};
bool fixture_reader(uintptr_t address,void* out,size_t count){
    if(address==image+wuwa_action_state::observed_movement_type_rva+0x5b8&&count==8){const uintptr_t predicate=image+wuwa_action_state::derived_swimming_rva;std::memcpy(out,&predicate,count);return true;}
    if(address==image+wuwa_action_state::derived_swimming_rva&&count==25){auto bytes=wuwa_action_state::derived_swimming_bytes;if(bad_derived)bytes[0]^=1;std::memcpy(out,bytes.data(),count);return true;}
    if(address==image+0x4eda400&&count==8){auto bytes=wuwa_action_state::getter_bytes;if(bad_code)bytes[0]^=1;std::memcpy(out,bytes.data(),count);return true;}
    if(address==image+0x529f0c0&&count==11){std::memcpy(out,wuwa_action_state::swimming_bytes.data(),count);return true;}
    if(address==image+0x76933b0&&count==32){std::array<uint64_t,4> values{image+0x76934b0,0,image+0x76934d0,bad_enum?2ULL:1ULL};std::memcpy(out,values.data(),count);return true;}
    return wuwa_anchor::copy(address,out,count);
}
template<class T>void put(std::vector<unsigned char>& data,size_t offset,T value){std::memcpy(data.data()+offset,&value,sizeof(value));}
}
int wmain()try{
    std::vector<unsigned char> pawn(0x400),pawn_type(0x800),movement(0x200),movement_type(0x600),root(0x300);
    const auto actor=reinterpret_cast<uintptr_t>(pawn.data()),component=reinterpret_cast<uintptr_t>(movement.data());
    put(pawn,0,reinterpret_cast<uintptr_t>(pawn_type.data()));put(pawn,0x318,component);
    put(pawn_type,0x738,image+0x4eda400);put(movement,0,reinterpret_cast<uintptr_t>(movement_type.data()));
    put(movement_type,0x5b8,image+0x529f0c0);put(movement,0xc0,reinterpret_cast<uintptr_t>(root.data()));
    wuwa_anchor::Snapshot anchor;anchor.actor_readable=true;anchor.pawn=actor;anchor.root=reinterpret_cast<uintptr_t>(root.data());
    using Kind=wuwa_action_anchor::Kind;
    wuwa_action_state::Source source(&fixture_reader);
    auto state=[&](uint8_t mode,uint8_t custom){put(movement,0x188,static_cast<uint16_t>(mode|(static_cast<unsigned>(custom)<<8)));return source.read(anchor,image,1000);};
    check(state(1,0).kind==Kind::ground,"Walking mapping failed");
    check(state(2,0).kind==Kind::ground,"Nav walking mapping failed");
    check(state(3,0).kind==Kind::other,"Falling was classified as climb");
    check(state(4,0).kind==Kind::swim,"Native swim mapping failed");
    check(state(6,0).kind==Kind::climb,"Kuro climb enum mapping failed");
    check(state(6,1).kind==Kind::swim,"Kuro swim enum mapping failed");
    check(state(6,2).kind==Kind::other,"Glide was classified as swim");
    check(!state(6,16).valid,"Non-mecha accepted hover");
    check(source.read(anchor,image,1001,true).mech_hover(),"Missing 4.0 hover");
    check(!state(6,17).valid&&source.read(anchor,image,1002,true).mech_flight(),"4.0 jet flight scope");
    check(state(6,18).kind==Kind::dive&&!source.read(anchor,image,1003,true).valid,"Unexpected diving state");
    put(movement,0xc0,uintptr_t{0x10000});check(!state(4,0).valid,"Foreign updated component accepted");
    put(movement,0xc0,anchor.root);put(movement_type,0x5b8,image+0x529f0c1);
    check(!state(4,0).valid,"Unknown native predicate override accepted");put(movement_type,0x5b8,image+0x529f0c0);
    bad_code=true;wuwa_action_state::Source code_changed(&fixture_reader);
    check(!code_changed.read(anchor,image,1000).valid,"Modified native layout code accepted");bad_code=false;
    bad_enum=true;wuwa_action_state::Source enum_changed(&fixture_reader);
    check(enum_changed.read(anchor,image,1000).kind==Kind::swim,"Custom mismatch blocked standard swim");
    put(movement,0x188,uint16_t{6+18*256});
    check(!enum_changed.read(anchor,image,1001).valid,"Different custom enum metadata accepted");
    bad_enum=false;
    check(enum_changed.read(anchor,image,1002).kind==Kind::dive,"Custom verification did not recover");
    bad_derived=true;wuwa_action_state::Source mixed(&fixture_reader);
    check(mixed.read(anchor,image,1003).valid,"Unused override blocked standard movement");
    put(movement,0,image+wuwa_action_state::observed_movement_type_rva);
    bad_derived=false;
    check(state(6,0).kind==Kind::climb&&state(6,1).kind==Kind::swim,"Observed game movement subclass remained blocked");
    bad_derived=true;
    check(!mixed.read(anchor,image,1004).valid,"Cached standard predicate admitted changed override");
    wuwa_action_state::Source derived_changed(&fixture_reader);
    check(!derived_changed.read(anchor,image,1000).valid,"Modified derived predicate bytes accepted");bad_derived=false;
    std::ostringstream states;source.report(states);check(states.str().find("\"action_visual_state_verified\":false")!=std::string::npos,"Offline fields were certified as game action verification");
    wuwa_self::Geometry geometry;geometry.actor=actor;geometry.mesh=2;geometry.asset=3;geometry.valid=true;geometry.count=2;
    geometry.parts[0]={{0,0,60},{0,0,60},9,"HEAD"};geometry.parts[1]={{0,0,30},{0,0,50},8,"NECK_CHEST"};
    wuwa_action_anchor::Policy policy;wuwa_action_anchor::Identity id{actor,2,3,1};
    const wuwa_self::Vec initial{0,0,60};
    check(!policy.update(id,Kind::ground,initial,geometry,1000).used,"Walking camera was changed");
    check(policy.update(id,Kind::climb,initial,geometry,1016).used,"Climb did not enter dedicated anchor");
    for(uint64_t frame=1;frame<=600;++frame){
        const float moved=static_cast<float>(frame)*0.25f,jitter=4*std::sin(static_cast<float>(frame)*0.4f);
        geometry.parts[1].a={moved,0,30+moved};geometry.parts[1].b={moved,0,50+moved};
        geometry.parts[0].a=geometry.parts[0].b={moved,0,60+moved+jitter};
        const auto head=geometry.parts[0].a;
        const auto result=policy.update(id,frame<301?Kind::climb:Kind::swim,head,geometry,1016+frame*16);
        check(result.used,"Action reference stopped during locomotion");
        check(wuwa_collision::distance(result.reference,{moved,0,60+moved})<0.001f,"Action anchor inherited head jitter or froze in world space");
        check(wuwa_collision::distance(result.reference,head)<=16.001f,"Action anchor escaped the current head neighborhood");
    }
    const auto chest=geometry.parts[1].a;auto head=wuwa_self::add(chest,{0,0,38});
    for(uint64_t frame=1;frame<=80;++frame)(void)policy.update(id,Kind::ground,head,geometry,10616+frame*16);
    const auto recovered=policy.update(id,Kind::ground,head,geometry,11912);
    check(wuwa_collision::distance(recovered.reference,head)<0.05f,"Action exit failed to return to current head");
    geometry.actor=actor+8;id.actor=actor+8;id.generation=2;
    const auto swapped=policy.update(id,Kind::swim,wuwa_self::add(chest,{0,0,20}),geometry,12000);
    check(wuwa_collision::distance(swapped.reference,wuwa_self::add(chest,{0,0,20}))<0.001f,"New actor reused another character's calibration");
    const auto bounded=policy.update(id,Kind::swim,wuwa_self::add(chest,{0,0,-30}),geometry,12016);
    check(bounded.bounded&&wuwa_collision::distance(bounded.reference,wuwa_self::add(chest,{0,0,-30}))<=16.001f,
        "Extreme body pose carried the camera away from the head");
    std::cout<<"{\"status\":\"PASS\",\"assertions\":"<<checks
        <<",\"ECharPositionState\":{\"MechAllTerrain\":"<<wuwa_action_state::mech_position<<"}"
        <<",\"ECharMoveState\":{\"MechHover\":"<<wuwa_action_state::mech_hover
        <<",\"MechJetFlight\":"<<wuwa_action_state::mech_jet<<",\"MechHoverMoving\":"<<wuwa_action_state::mech_moving
        <<",\"MechHoverMoveStop\":"<<wuwa_action_state::mech_stop<<"}"
        <<",\"scope\":\"OWN_MEMORY_ACTION_FIELDS_AND_CHEST_ANCHOR_NOT_GAME\",\"game_tested\":false}\n";
    return 0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
