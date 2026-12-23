#pragma once
#include <cmath>
#include <cstdint>
namespace ot56 {
// This identity survives loss/unpossession of the old pawn, never a world change.
inline constexpr bool SameZone(uintptr_t armedWorld,uintptr_t armedState,uintptr_t armedPc,uintptr_t world,uintptr_t state,uintptr_t pc){
    return armedWorld&&armedState&&armedPc&&armedWorld==world&&armedState==state&&armedPc==pc;
}
inline constexpr bool CanQueue(bool enabled,bool zone,bool tutorial,bool solo,bool ending,bool loadedHero,uint8_t phase){
    return enabled&&zone&&!tutorial&&solo&&!ending&&loadedHero&&phase!=2&&phase!=4;
}
inline float VoidThreshold(float killZ){
    // Never use an uninitialized world setting or raise the threshold above a
    // plausible below-terrain KillZ. Preserve the existing -5000 rescue limit.
    return std::isfinite(killZ)&&killZ>=-10000000.f&&killZ<=-256.f&&killZ+128.f>-5000.f?killZ+128.f:-5000.f;
}
inline bool Below(float z,float threshold){return std::isfinite(z)&&std::isfinite(threshold)&&z<threshold;}
inline constexpr bool MayAcknowledge(bool mounted,bool widgetVisible,bool labelVisible){return mounted&&widgetVisible&&labelVisible;}
}
