#pragma once
#include <cmath>
#include <cstdint>
namespace otsurvival34 {
// Five probes across a clear capsule footprint, nearly horizontal and on the same level.
constexpr float MinUpNormal=0.996f; // about 5 degrees from horizontal
constexpr float MaxFootprintHeightDelta=12.f;
constexpr float MaxNavXYDelta=30.f;
constexpr float MinProbeRadius=90.f;
constexpr unsigned ProbeCount=4;
constexpr unsigned NoticeMs=8000;
inline bool FlatNormal(float z){return std::isfinite(z)&&z>=MinUpNormal&&z<=1.01f;}
inline bool SameLevel(float center,float edge){return std::isfinite(center)&&std::isfinite(edge)&&std::abs(center-edge)<=MaxFootprintHeightDelta;}
inline bool NearNav(float x,float y,float a,float b){return std::isfinite(x)&&std::isfinite(y)&&std::isfinite(a)&&std::isfinite(b)&&std::hypot(x-a,y-b)<=MaxNavXYDelta;}
inline bool ClockValid(float hour,int phase){return std::isfinite(hour)&&hour>=0.f&&hour<24.f&&phase>=0&&phase<=3;}
struct FirstHusks {
    bool spawned=false; std::uint64_t visibleUntil=0;
    bool Record(std::uint64_t now){if(spawned)return false;spawned=true;visibleUntil=now+NoticeMs;return true;}
    bool Visible(std::uint64_t now) const {return spawned&&now<visibleUntil;}
};
inline constexpr wchar_t StormNotice[]=L"The Storm has spawned Husks. Stay alert!";
}
