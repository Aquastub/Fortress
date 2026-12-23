#pragma once
#include "engine.h"
#include "memory.h"
#include "mission.h"
#include "director_safety.h"
#include "gadget54_policy.h"
#include "ue.h"
#include "log.h"
#include <windows.h>
#include <map>
#include <cstring>
namespace gadget54 {
// Catch the Blueprint native exec, including calls that bypass ProcessEvent.
// Only confirmed successful commits incur stock use; native deductions win.
using Exec=void(__thiscall*)(uintptr_t,void*,void*);
inline Exec original=nullptr;
inline DWORD gameThread=0;
inline reflected::BoolField resultField{};
inline uintptr_t world=0,pawnKey=0;
struct Pending{int initial=0,expected=0;uint64_t due=0;};
inline std::map<uintptr_t,Pending> pending;
inline void Scope(uintptr_t w,uintptr_t pawn){if(world!=w||pawnKey!=pawn){pending.clear();world=w;pawnKey=pawn;}}
inline uintptr_t Avatar(uintptr_t ability){
    auto fn=engine::FindFunctionOn(mem::ReadOr<uint32_t>(ability+ue::obj::Class),"GetAvatarActorFromActorInfo");
    auto r=otsafety::FieldOf(fn,"ReturnValue","ObjectProperty",4);
    if(otsafety::Params(fn)!=4||!r||r.off!=0)return 0;
    uint32_t avatar=0;engine::ProcessEvent(ability,fn,&avatar);return avatar;
}
inline uintptr_t Ammo(uintptr_t ability){
    auto cls=mem::ReadOr<uint32_t>(ability+ue::obj::Class);
    if(!engine::IsLive(cls))return 0;
    const auto name=ot54::AmmoFor(engine::Name(cls));if(!name)return 0;
    const auto path=ue::PathName(cls);
    if(path.rfind("/Game/Abilities/Player/",0)!=0)return 0;
    std::wstring leaf(name,name+std::strlen(name));
    auto def=engine::Load(L"/Game/Weapons/AmmoItemData/"+leaf+L"."+leaf);
    return engine::IsLive(def)&&engine::IsA(def,"FortAmmoItemDefinition")?def:0;
}
inline void Tick(bool force=false){
    if(!engine::Ready()||endzone::ReturnLoading())return;
    auto pc=engine::LocalPlayerController(),pawn=engine::PawnOf(pc);
    Scope(engine::World(),pawn);
    if(!engine::IsLive(pc)||!engine::IsLive(pawn)||net::IsClient())return;
    const auto now=GetTickCount64();
    for(auto it=pending.begin();it!=pending.end();){
        if(!engine::IsLive(it->first)){it=pending.erase(it);continue;}
        if(!force&&now<it->second.due){++it;continue;}
        auto def=it->first;auto p=it->second;it=pending.erase(it);
        const int before=player::CountItems(pc,def),due=ot54::Charge(p.expected,p.initial,before);
        const int removed=due?player::RemoveItems(pc,def,due):0;
        LOG("gadget54: %s committed=%d initial=%d before=%d fallback removed=%d after=%d",engine::Name(def).c_str(),p.expected,p.initial,before,removed,player::CountItems(pc,def));
    }
}
inline void __fastcall Commit(uintptr_t ability,void*,void* stack,void* result){
    auto run=[&](){original(ability,stack,result);};
    static thread_local bool inside=false;
    if(GetCurrentThreadId()!=gameThread||inside||!result||!stack||!engine::IsLive(ability)||!engine::IsA(ability,"GameplayAbility")||net::IsClient()||endzone::Transitioning()||!game::g_on.inventory){run();return;}
    auto pc=engine::LocalPlayerController(),pawn=engine::PawnOf(pc);
    if(!engine::IsLive(pc)||!engine::IsLive(pawn)||!engine::IsA(pawn,"FortPlayerPawn")||!engine::IsA(engine::GameState(),"FortGameStateZone")){run();return;}
    auto def=Ammo(ability);if(!def||Avatar(ability)!=pawn){run();return;}
    const auto w=engine::World();Scope(w,pawn);
    const int before=player::CountItems(pc,def);auto it=pending.find(def);
    const int reserved=it==pending.end()?0:ot54::Outstanding(it->second.expected,it->second.initial,before);
    // A no-argument native Blueprint exec must still consume EX_EndFunctionParms.
    // If the exact frame shape is not recognized, do not advance a guessed pointer.
    if(before<=reserved){
        const auto frame=reinterpret_cast<uintptr_t>(stack);auto code=mem::ReadOr<uint32_t>(frame+0x10);
        if(code&&mem::ReadOr<uint8_t>(code)==0x16&&mem::Readable(frame+0x10,4)){
            engine::At<uint32_t>(frame,0x10)=code+1;reflected::Set(resultField,reinterpret_cast<uintptr_t>(result),false);
            LOG("gadget54: blocked empty %s",engine::Name(def).c_str());return;
        }
        // Cannot safely skip the generated thunk: preserve its native VM contract.
        run();LOG("gadget54: empty-stock guard unavailable for this native frame");return;
    }
    struct Guard{bool& flag;Guard(bool& b):flag(b){flag=true;}~Guard(){flag=false;}} guard(inside);
    run();
    if(!reflected::Get(resultField,reinterpret_cast<uintptr_t>(result))||engine::World()!=w||!engine::IsLive(pawn)||engine::PawnOf(pc)!=pawn||!engine::IsLive(def))return;
    auto& p=pending[def];if(!p.expected)p.initial=before;
    ++p.expected;p.due=GetTickCount64()+1250;
    LOG("gadget54: successful %s commit, stock before=%d pending=%d",engine::Name(def).c_str(),before,p.expected);
}
inline void Install(){
    if(original)return;
    auto fn=engine::FindFunction("/Script/GameplayAbilities.GameplayAbility.K2_CommitAbility");
    if(!fn)return;
    auto ret=reflected::Boolean(fn,"ReturnValue",otsafety::Params(fn));
    const int bytes=otsafety::Params(fn);
    if(!ret||ret.offset!=0||(bytes!=1&&bytes!=4))return;
    const auto retProp=engine::FindPropertyOn(fn,"ReturnValue");
    unsigned n=0;for(auto prop=mem::ReadOr<uint32_t>(fn+0x24);prop;prop=mem::ReadOr<uint32_t>(prop+0x1c)){
        if(++n>64||!engine::IsLive(prop))return;
        if((mem::ReadOr<uint64_t>(prop+0x28)&0x80)&&prop!=retProp)return;
    }
    const auto pointer=mem::ReadOr<uint32_t>(fn+0x74);bool executable=false;
    for(const auto& section:mem::ModuleSections(GetModuleHandleW(nullptr)))if((section.characteristics&IMAGE_SCN_MEM_EXECUTE)&&pointer>=section.base&&pointer-section.base<section.size){executable=true;break;}
    if(!executable||!(mem::ReadOr<uint32_t>(fn+0x58)&0x400))return;
    gameThread=GetCurrentThreadId();resultField=ret;original=reinterpret_cast<Exec>(pointer);
    engine::At<uint32_t>(fn,0x74)=static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&Commit));
    LOG("gadget54: native successful-commit stock hook installed");
}
}
