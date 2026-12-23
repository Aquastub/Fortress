#pragma once
#include <algorithm>
#include <cstdint>
#include <cmath>
namespace shield_recovery {
struct State {
    uint64_t changed=0, lastTick=0; float health=0, shield=0; bool armed=false;
    void Arm(uint64_t now,float hp,float s) {changed=lastTick=now;health=hp;shield=s;armed=true;}
    float Tick(uint64_t now,float hp,float s,float maximum,uint64_t delay,float rate) {
        if(!armed || !std::isfinite(hp) || !std::isfinite(s) || !std::isfinite(maximum) || hp<=0 || s>=maximum || maximum<=0) {armed=false;return s;}
        if(now<lastTick) {armed=false;return s;}
        if(hp<health-0.01f || std::fabs(s-shield)>0.01f) changed=now; // new damage OR native regen: give it priority
        health=hp;shield=s;
        auto elapsed=(std::min)(now-lastTick,uint64_t{1000});lastTick=now;
        if(now-changed<delay || !std::isfinite(rate) || rate<=0) return s;
        shield=(std::min)(maximum,s+rate*(static_cast<float>(elapsed)/1000.0f));
        if(shield>=maximum) armed=false;
        return shield;
    }
};
}
