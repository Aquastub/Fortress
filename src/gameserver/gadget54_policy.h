#pragma once
#include <string_view>
namespace ot54 {
// Actual ammo assets in CL-2870186. Non-ammo class skills keep their authored cooldown.
inline constexpr const char* AmmoFor(std::string_view cls) {
    if(cls=="GA_Commando_FragGrenade_C") return "AmmoDataFragGrenades";
    if(cls=="GA_Ninja_ThrowingStars_C") return "AmmoDataThrowingStar";
    if(cls=="GA_Ninja_SmokeBomb_C") return "AmmoDataSmokeBomb";
    if(cls=="GA_M80_C"||cls=="GA_Weapon_M80_C") return "AmmoDataM80";
    if(cls=="GA_BottleRocket_C"||cls=="GA_Weapon_BottleRocket_C") return "AmmoDataBottleRockets";
    if(cls=="GA_Generic_BotTurret_C"||cls=="GA_BotTurret_C") return "AmmoDataBotTurret";
    if(cls=="GA_Generic_ProximityMines_C"||cls=="GA_ProximityMines_C") return "AmmoDataProximityMines";
    return nullptr;
}
inline constexpr int Outstanding(int expected,int initial,int current){
    const int nativeSpent=initial>current?initial-current:0;
    return expected>nativeSpent?expected-nativeSpent:0;
}
inline constexpr int Charge(int expected,int initial,int current){
    const int due=Outstanding(expected,initial,current);
    return current<=0?0:due<current?due:current;
}
}
