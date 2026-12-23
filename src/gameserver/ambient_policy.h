#pragma once
#include <cmath>
#include <cstdint>
#include "population41_policy.h"
namespace otambient {
constexpr int Base=ot41::DayAmbient-ot41::AmbientPerExtraPlayer, PerPlayer=ot41::AmbientPerExtraPlayer, Cap=ot41::DayAmbient+3*PerPlayer, Grid=4, CellCount=Grid*Grid;
constexpr unsigned FirstMs=5000, GroupMs=1500, RespawnMs=12000;
struct GroupSlot {
    int group=0; std::uint64_t ready=0;
    bool Available(std::uint64_t now) const {return group==0 && now>=ready;}
    void Update(bool occupied,std::uint64_t now) {if(group && !occupied){group=0;ready=now+RespawnMs;}}
};
constexpr float PlayerBuffer=7500.0f, GroupBuffer=600.0f;
inline int Target(int players) { return ot41::Ambient(players,false); }
inline bool WithinXY(const float* a,const float* b,float radius) {float x=a[0]-b[0],y=a[1]-b[1];return x*x+y*y<radius*radius;}
inline int Cell(const float* at,const float* center,float half) {
    if(half<=0 || !std::isfinite(at[0]) || !std::isfinite(at[1])) return -1;
    float x=(at[0]-center[0]+half)/(2*half), y=(at[1]-center[1]+half)/(2*half);
    if(!(x>=0 && x<1 && y>=0 && y<1)) return -1;
    return static_cast<int>(y*Grid)*Grid+static_cast<int>(x*Grid);
}
inline void Sample(int cell,const float* center,float half,float x,float y,float z,float* out) {
    const float width=2*half/Grid;
    out[0]=center[0]-half+(cell%Grid+x)*width;
    out[1]=center[1]-half+(cell/Grid+y)*width;
    out[2]=z;
}
}
