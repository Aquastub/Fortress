#pragma once
#include <string>
#include "population41_policy.h"
namespace othorde {
constexpr unsigned PollMs=500, ReinforceMs=1000;
constexpr int GroupSize=ot41::HordeBatch;
constexpr int MaxAlive=ot41::HordePool;
constexpr const char* EnemyKind="husk";
constexpr float ChaseRadius=15000.0f;
inline bool Near(const float* a,const float* b,float radius) {float x=a[0]-b[0],y=a[1]-b[1],z=a[2]-b[2];return x*x+y*y+z*z<=radius*radius;}
// Names passed here are lowercase. Match a car/vehicle alarm, not unrelated mission or UI alarms.
inline bool IsCarAlarm(const std::string& sound,const std::string& component,const std::string& owner) {
    auto has=[](const std::string& s,const char* token){return s.find(token)!=std::string::npos;};
    const bool alarm=has(sound,"alarm")||has(component,"alarm");
    const bool car=has(sound,"caralarm")||has(sound,"car_alarm")||has(sound,"car-alarm")||has(sound,"/car/")||has(sound,"vehicle")||has(owner,"car_")||has(owner,"_car")||has(owner,"/car/")||has(owner," car.")||has(owner,"car_c")||has(owner,"vehicle")||has(owner,"sedan")||has(owner,"automobile");
    return alarm&&car;
}
inline int Target(int normal,int cap,bool alarm) {return alarm||normal>cap?cap:normal;}
}
