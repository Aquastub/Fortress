#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
namespace ot43 {
using BoneName = std::array<uint32_t,2>;
using BoneMap = std::map<BoneName,BoneName>;
inline bool ValidBoneMap(const BoneMap& bones, bool parents) {
    if(bones.size()<20||bones.size()>512)return false;
    std::size_t roots=0;
    for(const auto& bone:bones){
        if(!bone.first[0])return false;
        if(!parents)continue;
        if(!bone.second[0]){++roots;continue;}
        if(bone.first==bone.second||!bones.count(bone.second))return false;
        // Bounded walk catches cycles and malformed parent chains.
        auto p=bone.second;std::size_t steps=0;
        while(p[0]){auto it=bones.find(p);if(it==bones.end()||++steps>bones.size())return false;p=it->second;}
    }
    return !parents||roots==1;
}
// A different Skeleton asset can only use the existing gameplay master pose
// when every raw reference bone is represented with the same parent hierarchy.
// A shared Skeleton alone is not proof of complete coverage either.
inline bool Compatible(const BoneMap& raw,const BoneMap& master,bool sameRig,bool parents){
    if(!parents&&!sameRig)return false;
    if(!ValidBoneMap(raw,parents)||!ValidBoneMap(master,parents))return false;
    for(const auto& bone:raw){auto m=master.find(bone.first);if(m==master.end()||(parents&&m->second!=bone.second))return false;}
    return true;
}
inline bool SlotMatches(bool registered,uintptr_t actual,uintptr_t wanted){
    return wanted?(registered&&actual==wanted):(!registered||!actual);
}
}
