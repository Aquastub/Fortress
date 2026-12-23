#pragma once
#include <cstdint>
#include <cmath>
namespace otalarm32 {
constexpr uint64_t SampleMs=500, StalledMs=2500, HardStalledMs=8000, RetryMs=3000;
constexpr float ProgressCm=45.f, CombatCm=240.f;
enum class Action {None, Initialize, Repath, Repair};
struct Watch {
    uint64_t sampled=0, stationarySince=0, nextAction=0;
    bool initialized=false, initialWakePending=true, speedChecked=false;
    float pos[3]{};unsigned recoveries=0;
};
inline void Reset(Watch& w){w=Watch{};}
inline bool SampleDue(const Watch& w,uint64_t now){return !w.initialized||now>=w.sampled+SampleMs;}
inline void Sample(Watch& w,uint64_t now,const float* at){
    const float x=at[0]-w.pos[0],y=at[1]-w.pos[1];
    if(!w.initialized||x*x+y*y>=ProgressCm*ProgressCm){w.stationarySince=now;w.recoveries=0;for(int i=0;i<3;++i)w.pos[i]=at[i];}
    w.initialized=true;w.sampled=now;
}
inline Action Decide(const Watch& w,uint64_t now,float distance,bool sleeping,int moveStatus,int movement){
    if(w.initialWakePending)return Action::Initialize;
    if(!w.initialized||now<w.nextAction)return Action::None;
    if(sleeping)return Action::Initialize;
    if(distance<=CombatCm)return Action::None;
    const auto age=now-w.stationarySince;
    if(age<StalledMs)return Action::None;
    // A reported active path does not imply the pawn is translating. Retry actual movement.
    // Original EMovementMode: None=0, Walking=1, NavWalking=2, Falling=3.
    if(movement==0||movement==2||movement==3||age>=HardStalledMs||w.recoveries>=2)return Action::Repair;
    (void)moveStatus;return Action::Repath;
}
inline void Acted(Watch& w,uint64_t now,Action a){
    if(a==Action::None)return;
    w.initialWakePending=false;w.nextAction=now+RetryMs;
    if(a!=Action::Initialize)++w.recoveries;
}
inline bool UninitializedSpeeds(float a,float b,float c){return std::isfinite(a)&&std::isfinite(b)&&std::isfinite(c)&&a==0.f&&b==0.f&&c==0.f;}
// A short native input fallback is only for a grounded, nearby stalled pursuer.
inline bool DirectEligible(int mode,float horizontal,float vertical,bool visible){return (mode==1||mode==2)&&std::isfinite(horizontal)&&std::isfinite(vertical)&&horizontal>CombatCm&&horizontal<=2500.f&&std::abs(vertical)<=180.f&&visible;}
// Stratified irregular groups. The group is a scatter, not a circle of evenly spaced pawns.
inline void Scatter(int i,float u,float v,float yaw,float* xy){
    const int column=i%5,row=i/5;
    const float x=(column-2.f+u*.72f-.36f)*260.f;
    const float y=(row-2.f+v*.72f-.36f)*280.f;
    const float a=yaw*.01745329252f;
    xy[0]=x*std::cos(a)-y*std::sin(a);xy[1]=x*std::sin(a)+y*std::cos(a);
}
}
