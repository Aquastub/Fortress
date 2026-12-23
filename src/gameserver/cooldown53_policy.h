#pragma once
#include <cstdint>
#include <map>
#include <string>
namespace ot53 {
// Conservative fallback minimums, not measured OT6.5 cooldown durations. The original GE can be longer.
inline uint64_t BackupDelay(const std::string& path){
    if(path.rfind("/Game/Abilities/Player/",0)!=0||path.find("/Gadgets/")==std::string::npos)return 0;
    for(auto consumable:{"/M80/","/BottleRocket/","/RomanCandle/"})if(path.find(consumable)!=std::string::npos)return 0;
    if(path.find("/FragGrenade/")!=std::string::npos||path.find("/ThrowingStars/")!=std::string::npos)return 6000;
    return 10000;
}
class CooldownGate {
    uintptr_t world=0,pawn=0;std::map<uintptr_t,uint64_t> ready;
    void Scope(uintptr_t w,uintptr_t p){if(world!=w||pawn!=p){ready.clear();world=w;pawn=p;}}
public:
    bool Blocked(uintptr_t w,uintptr_t p,uintptr_t source,uint64_t now){Scope(w,p);auto i=ready.find(source);return i!=ready.end()&&now<i->second;}
    void Arm(uintptr_t w,uintptr_t p,uintptr_t source,uint64_t now,uint64_t delay){Scope(w,p);ready[source]=now+delay;}
};
}
