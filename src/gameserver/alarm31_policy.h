#pragma once
#include <cstdint>
namespace otalarm31 {
// Alarm-only recovery policy: never repeatedly clear the goal/restart a moving tree.
constexpr uint64_t SampleMs=1000, StalledMs=4000, HardStalledMs=9000, RetryMs=5000;
constexpr float ProgressCm=45.0f, CombatCm=450.0f;
enum class Action { None, Wake, Move, Restart };
struct Watch {
    uint64_t sampled=0, stationarySince=0, nextAction=0;
    bool initialized=false, initialWakePending=true;
    float pos[3]{};
    unsigned recoveries=0;
};
inline void Reset(Watch& w) { w=Watch{}; }
inline bool SampleDue(const Watch& w,uint64_t now) {return !w.initialized||now>=w.sampled+SampleMs;}
inline void Sample(Watch& w,uint64_t now,const float* at){
    const float x=at[0]-w.pos[0],y=at[1]-w.pos[1],z=at[2]-w.pos[2];
    if(!w.initialized||x*x+y*y+z*z>=ProgressCm*ProgressCm){
        w.stationarySince=now; w.recoveries=0;
        for(int i=0;i<3;i++)w.pos[i]=at[i];
    }
    w.initialized=true;w.sampled=now;
}
inline Action Decide(const Watch& w,uint64_t now,float distance,bool sleeping,int moveStatus,bool disabled,bool changed){
    if(changed||sleeping){if(changed||now>=w.nextAction)return Action::Wake;return Action::None;}
    if(!w.initialized||distance<=CombatCm||now<w.nextAction)return Action::None;
    const auto age=now-w.stationarySince;
    if(age<StalledMs)return Action::None;
    // Do not abort path-following for a waiting, paused or moving AI just because it is momentarily stationary.
    if(disabled||age>=HardStalledMs)return Action::Restart;
    if(moveStatus==0&&w.recoveries==0)return Action::Move;
    return Action::None;
}
inline void Acted(Watch& w,uint64_t now,Action a){
    w.nextAction=now+RetryMs;
    if(a==Action::Wake)w.initialWakePending=false;
    if(a==Action::Move||a==Action::Restart){++w.recoveries;w.stationarySince=now;}
}
}
