#pragma once
#include <algorithm>
namespace ot41 {
// Conservative restoration defaults; not claimed as original OT6.5 values.
constexpr int DayAmbient=32, NightAmbient=48, AmbientPerExtraPlayer=5;
constexpr int DayWorld=72, NightWorld=96, MissionReserve=16, HordePool=24;
constexpr int HordeBatch=6;
constexpr unsigned RecoveryMs=350, SpawnMs=200, FrontendStableMs=2500;
inline int Ambient(int players,bool night) {
    if(players<=0)return 0;
    return (night?NightAmbient:DayAmbient)+AmbientPerExtraPlayer*((std::min)(players,4)-1);
}
inline int WorldCap(bool night){return night?NightWorld:DayWorld;}
inline int SpawnCap(bool night,bool roaming){return WorldCap(night)-(roaming?MissionReserve:0);}
inline int Available(int living,int reserved,bool night,bool roaming){return (std::max)(0,SpawnCap(night,roaming)-living-reserved);}
inline bool CanSpawn(int living,int reserved,bool night,bool roaming){return Available(living,reserved,night,roaming)>0;}
struct ReturnGate {
    unsigned long long stableSince=0;
    bool released=false;
    void Reset(){stableSince=0;released=false;}
    bool Observe(unsigned long long now,bool ready,bool tick){
        if(released)return true;
        if(!ready){stableSince=0;return false;}
        if(!stableSince)stableSince=now;
        // Prefer a real actor tick; some frontend scenes emit only native/UI callbacks.
        if(now-stableSince>=(tick?FrontendStableMs:2*FrontendStableMs))released=true;
        return released;
    }
};
}
