#pragma once
#include "engine.h"
#include "memory.h"
#include "director_safety.h"
#include "ue.h"
#include "log.h"
#include "mission.h"
#include "cooldown53_policy.h"
// Exact original GE packages identified in the OT6.5 PAK; never overwrite an authored non-null cooldown.
namespace cooldown53 {
inline void Restore(uintptr_t gadget,uintptr_t abilityClass){
    if(!engine::IsLive(gadget)||!engine::IsChildOf(abilityClass,"GameplayAbility"))return;
    const auto cdo=mem::ReadOr<uint32_t>(abilityClass+0xA8);
    if(!engine::IsLive(cdo)||!engine::IsA(cdo,"GameplayAbility"))return;
    auto f=otsafety::FieldOf(abilityClass,"CooldownGameplayEffectClass","ClassProperty",4);
    if(!f)f=otsafety::FieldOf(abilityClass,"CooldownGameplayEffectClass","ObjectProperty",4);
    if(!f||!mem::Readable(cdo+f.off,4))return;
    if(auto existing=mem::ReadOr<uint32_t>(cdo+f.off);existing){LOG("cooldown53: %s has authored cooldown %s",engine::Name(gadget).c_str(),engine::Name(existing).c_str());return;}
    const auto path=ue::PathName(gadget);
    static const struct {const char* folder; const wchar_t* effect;} rules[]={
        {"/Game/Abilities/Player/Commando/Gadgets/FragGrenade/",L"/Game/Abilities/Player/Commando/Gadgets/FragGrenade/GE_Commando_FragGrenadeCooldown.GE_Commando_FragGrenadeCooldown_C"},
        {"/Game/Abilities/Player/Commando/Gadgets/GoinCommando/",L"/Game/Abilities/Player/Commando/Gadgets/GoinCommando/GE_Commando_GoinCommandoCooldown.GE_Commando_GoinCommandoCooldown_C"},
        {"/Game/Abilities/Player/Commando/Gadgets/IncendiaryRounds/",L"/Game/Abilities/Player/Commando/Gadgets/IncendiaryRounds/GE_Commando_IncendiaryRoundsCooldown.GE_Commando_IncendiaryRoundsCooldown_C"},
        {"/Game/Abilities/Player/Commando/Gadgets/Shockwave/",L"/Game/Abilities/Player/Commando/Gadgets/Shockwave/GE_Commando_ShockwaveCooldown.GE_Commando_ShockwaveCooldown_C"},
        {"/Game/Abilities/Player/Constructor/Gadgets/BASE/",L"/Game/Abilities/Player/Constructor/Gadgets/BASE/GE_Constructor_BASECooldown.GE_Constructor_BASECooldown_C"},
        {"/Game/Abilities/Player/Constructor/Gadgets/BullRush/",L"/Game/Abilities/Player/Constructor/Gadgets/BullRush/GE_Constructor_BullRushCooldown.GE_Constructor_BullRushCooldown_C"},
        {"/Game/Abilities/Player/Constructor/Gadgets/PlasmaPulse/",L"/Game/Abilities/Player/Constructor/Gadgets/PlasmaPulse/GE_Constructor_PlasmaPulseCooldown.GE_Constructor_PlasmaPulseCooldown_C"},
        {"/Game/Abilities/Player/Generic/Gadgets/AdrenalineRush/",L"/Game/Abilities/Player/Generic/Gadgets/AdrenalineRush/GE_Generic_AdrenalineRushCooldown.GE_Generic_AdrenalineRushCooldown_C"},
        {"/Game/Abilities/Player/Generic/Gadgets/AirStrike/",L"/Game/Abilities/Player/Generic/Gadgets/AirStrike/GE_AirStrike_Cooldown.GE_AirStrike_Cooldown_C"},
        {"/Game/Abilities/Player/Generic/Gadgets/Banner/",L"/Game/Abilities/Player/Generic/Gadgets/Banner/GE_Generic_BannerCooldown.GE_Generic_BannerCooldown_C"},
        {"/Game/Abilities/Player/Generic/Gadgets/Bot_Turret/",L"/Game/Abilities/Player/Generic/Gadgets/Bot_Turret/GE_Generic_BotTurretCooldown.GE_Generic_BotTurretCooldown_C"},
        {"/Game/Abilities/Player/Generic/Gadgets/BottleRocket/",L"/Game/Abilities/Player/Generic/Gadgets/BottleRocket/GE_BottleRocketCooldown.GE_BottleRocketCooldown_C"},
        {"/Game/Abilities/Player/Generic/Gadgets/M80/",L"/Game/Abilities/Player/Generic/Gadgets/M80/GE_M80Cooldown.GE_M80Cooldown_C"},
        {"/Game/Abilities/Player/Generic/Gadgets/PlasmaBomb/",L"/Game/Abilities/Player/Generic/Gadgets/PlasmaBomb/GE_PlasmaBomb_Cooldown.GE_PlasmaBomb_Cooldown_C"},
        {"/Game/Abilities/Player/Generic/Gadgets/Proximity_Mines/",L"/Game/Abilities/Player/Generic/Gadgets/Proximity_Mines/GE_Generic_ProximityMinesCooldown.GE_Generic_ProximityMinesCooldown_C"},
        {"/Game/Abilities/Player/Generic/Gadgets/QuickBuilder/",L"/Game/Abilities/Player/Generic/Gadgets/QuickBuilder/GE_QuickBuilderCooldown.GE_QuickBuilderCooldown_C"},
        {"/Game/Abilities/Player/Generic/Gadgets/RomanCandle/",L"/Game/Abilities/Player/Generic/Gadgets/RomanCandle/GE_RomanCandleCooldown.GE_RomanCandleCooldown_C"},
        {"/Game/Abilities/Player/Generic/Gadgets/SlowField/",L"/Game/Abilities/Player/Generic/Gadgets/SlowField/GE_SlowFieldCooldown.GE_SlowFieldCooldown_C"},
        {"/Game/Abilities/Player/Generic/Gadgets/SupplyDrop/",L"/Game/Abilities/Player/Generic/Gadgets/SupplyDrop/GE_SupplyDrop_Cooldown.GE_SupplyDrop_Cooldown_C"},
        {"/Game/Abilities/Player/Generic/Gadgets/Teleporter/",L"/Game/Abilities/Player/Generic/Gadgets/Teleporter/GE_Teleporter_Cooldown.GE_Teleporter_Cooldown_C"},
        {"/Game/Abilities/Player/Ninja/Gadgets/DragonSlash/",L"/Game/Abilities/Player/Ninja/Gadgets/DragonSlash/GE_Ninja_DragonSlashCooldown.GE_Ninja_DragonSlashCooldown_C"},
        {"/Game/Abilities/Player/Ninja/Gadgets/SmokeBomb/",L"/Game/Abilities/Player/Ninja/Gadgets/SmokeBomb/GE_Ninja_SmokeBomb_Cooldown.GE_Ninja_SmokeBomb_Cooldown_C"},
        {"/Game/Abilities/Player/Ninja/Gadgets/ThrowingStars/",L"/Game/Abilities/Player/Ninja/Gadgets/ThrowingStars/GE_Ninja_ThrowingStarsCooldown.GE_Ninja_ThrowingStarsCooldown_C"},
        {"/Game/Abilities/Player/Outlander/Gadgets/AntiMaterialCharge/",L"/Game/Abilities/Player/Outlander/Gadgets/AntiMaterialCharge/GE_Outlander_AntiMaterialChargeCooldown.GE_Outlander_AntiMaterialChargeCooldown_C"},
        {"/Game/Abilities/Player/Outlander/Gadgets/Fragment/",L"/Game/Abilities/Player/Outlander/Gadgets/Fragment/GE_Explorer_FragmentCooldown.GE_Explorer_FragmentCooldown_C"},
        {"/Game/Abilities/Player/Outlander/Gadgets/GravitySphere/",L"/Game/Abilities/Player/Outlander/Gadgets/GravitySphere/GE_Outlander_GravitySphereCooldown.GE_Outlander_GravitySphereCooldown_C"},
        {"/Game/Abilities/Player/Outlander/Gadgets/MatterCollector/",L"/Game/Abilities/Player/Outlander/Gadgets/MatterCollector/GE_Outlander_MatterCollector_Cooldown.GE_Outlander_MatterCollector_Cooldown_C"},
        {"/Game/Abilities/Player/Outlander/Gadgets/PhaseShift/",L"/Game/Abilities/Player/Outlander/Gadgets/PhaseShift/GE_Outlander_PhaseShiftCooldown.GE_Outlander_PhaseShiftCooldown_C"},
    };
    for(const auto& r:rules){if(path.rfind(r.folder,0)!=0)continue;
        const auto effect=engine::Load(r.effect);
        if(!engine::IsChildOf(effect,"GameplayEffect")||!engine::IsLive(cdo))return;
        if(mem::ReadOr<uint32_t>(cdo+f.off)==0){engine::At<uint32_t>(cdo,f.off)=static_cast<uint32_t>(effect);LOG("cooldown53: restored authored %s for %s",engine::Name(effect).c_str(),engine::Name(gadget).c_str());}return;
    }
}
// Backup gate for successful reflected activations only. Native cooldown effects remain
// authoritative; no gadget item is consumed and failed activations never arm the timer.
struct Activation {uintptr_t world=0,pawn=0,source=0;uint64_t delay=0;reflected::BoolField result{};};
inline ot53::CooldownGate g_gate;
inline Activation Inspect(uintptr_t asc,uintptr_t fn,void* params){
    if(!params||net::IsClient()||endzone::Transitioning()||!engine::IsA(engine::GameState(),"FortGameStateZone")||!engine::IsLive(asc)||!engine::IsA(asc,"AbilitySystemComponent"))return {};
    auto pawn=engine::PawnOf(engine::LocalPlayerController());if(!engine::IsLive(pawn)||mem::ReadOr<uint32_t>(pawn+0x770)!=asc)return {};
    auto h=otsafety::FieldOf(fn,"AbilityToActivate","StructProperty",4);if(!h)h=otsafety::FieldOf(fn,"AbilityHandle","StructProperty",4);if(!h)return {};
    auto st=mem::ReadOr<uint32_t>(h.prop+0x50);if(!engine::IsLive(st)||engine::Name(st)!="GameplayAbilitySpecHandle")st=mem::ReadOr<uint32_t>(h.prop+0x44);if(!engine::IsLive(st)||engine::Name(st)!="GameplayAbilitySpecHandle")return {};
    auto value=mem::ReadOr<int32_t>(reinterpret_cast<uintptr_t>(params)+h.off);if(value<=0)return {};
    auto a=mem::ReadOr<engine::TArray>(asc+0x220);if(a.num<1||a.num>1024||a.max<a.num||!mem::Readable(a.data,a.num*0x50))return {};
    for(int i=0;i<a.num;++i){const auto spec=a.data+i*0x50;if(mem::ReadOr<int32_t>(spec+0xC)!=value)continue;
        auto source=mem::ReadOr<uint32_t>(spec+0x1C);if(!engine::IsLive(source)||!engine::IsA(source,"FortGadgetItemDefinition"))return {};
        const auto path=ue::PathName(source);auto delay=ot53::BackupDelay(path);if(!delay)return {};
        return {engine::World(),pawn,source,delay,reflected::Boolean(fn,"ReturnValue",otsafety::Params(fn))};
    }return {};
}
inline bool Block(const Activation& a,void* params){if(!a.source)return false;if(!g_gate.Blocked(a.world,a.pawn,a.source,GetTickCount64()))return false;if(a.result)reflected::Set(a.result,reinterpret_cast<uintptr_t>(params),false);return true;}
inline void Finish(const Activation& a,void* params){if(a.source&&a.result&&engine::World()==a.world&&engine::IsLive(a.pawn)&&reflected::Get(a.result,reinterpret_cast<uintptr_t>(params))){g_gate.Arm(a.world,a.pawn,a.source,GetTickCount64(),a.delay);LOG("cooldown53: successful %s activation, backup cooldown %llu ms",engine::Name(a.source).c_str(),(unsigned long long)a.delay);}}
}
