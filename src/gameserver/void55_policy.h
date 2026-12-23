#pragma once
#include <cmath>
#include <cstdint>
namespace ot55 {
inline constexpr float VoidZ=-5000.f; // pre-existing world rescue threshold, before KillZ
inline bool BelowWorld(float z){return std::isfinite(z)&&z<VoidZ;}
inline constexpr bool CanVoidDeath(bool enabled,bool zone,bool tutorial,bool solo,bool ending,bool ready,bool loadedHero,uint8_t phase){
    return enabled&&zone&&!tutorial&&solo&&!ending&&ready&&loadedHero&&phase!=2&&phase!=4;
}
}
