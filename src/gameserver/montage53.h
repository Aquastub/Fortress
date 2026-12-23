#pragma once
#include "engine.h"
#include "memory.h"
#include <cstring>
#include <cmath>
// Same verified CL-2870186 ABI as the successful frontend idle playback.
namespace montage53 {
inline float Play(uintptr_t pawn,uintptr_t montage){
    if(!engine::IsLive(pawn)||!engine::IsA(pawn,"FortPlayerPawn")||!engine::IsLive(montage)||!engine::IsA(montage,"AnimMontage"))return 0.f;
    static const bool verified=[](){const unsigned char a[]={0x8b,0x89,0x84,0x02,0,0,0x56,0x57},b[]={0x8b,0x81,0xa8,0x05,0,0,0xc3};unsigned char r[8]{};return mem::Copy(r,engine::Va(0x825af0),sizeof(a))&&!memcmp(r,a,sizeof(a))&&mem::Copy(r,engine::Va(0x164e920),sizeof(b))&&!memcmp(r,b,sizeof(b));}();
    if(!verified)return 0.f;
    auto mesh=mem::ReadOr<uint32_t>(pawn+0x284);if(!engine::IsLive(mesh)||!engine::IsA(mesh,"SkeletalMeshComponent"))return 0.f;
    auto anim=mem::ReadOr<uint32_t>(mesh+0x5a8);if(!engine::IsLive(anim)||!engine::IsA(anim,"AnimInstance"))return 0.f;
    auto wanted=mem::ReadOr<uint32_t>(montage+0x1c),actual=mem::ReadOr<uint32_t>(anim+0x20);
    if(!engine::IsLive(wanted)||!engine::IsA(wanted,"Skeleton")||wanted!=actual)return 0.f;
    auto duration=reinterpret_cast<float(__thiscall*)(uintptr_t,uintptr_t,float,uint32_t,uint32_t)>(engine::Va(0x825af0))(pawn,montage,1.f,0,0);
    return std::isfinite(duration)&&duration>0.f?duration:0.f;
}
}
