#pragma once
#include "ambient_policy.h"
#include "polish40_policy.h"
namespace otnight {
constexpr float ChaseScale=2.5f, DamageScale=ot40::NightDamageScale;
constexpr unsigned GroupMs=1000;
inline float PlayerBuffer(bool night){return night?4500.0f:otambient::PlayerBuffer;}
inline float GroupBuffer(bool night){return night?450.0f:otambient::GroupBuffer;}
inline float ScaleDamage(float value,bool night,bool hostile){return night&&hostile&&std::isfinite(value)&&value>0.0f&&value<1000000.0f?value*DamageScale:value;}
inline bool IsNight(int phase) {return phase==3;}
inline int Target(int players,bool night){return ot41::Ambient(players,night);}
inline float Range(float day,bool night){return day*(night?ChaseScale:1.0f);}
}
