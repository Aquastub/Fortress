#pragma once
#include <cstdint>
namespace ot27 {
// In 6.5 the body declares a single gender/body shape. Head/optional parts may
// permit a bitmask. An empty mask does not establish a compatible visible part.
inline bool Permits(uint8_t mask,uint8_t value){return value&&((mask&value)==value);}
inline bool ValidShape(uint8_t shape){return shape==1||shape==2||shape==4;}
// A head authored for another outfit is never a generic interchangeable head.
inline bool OutfitCompatible(bool headNamed,bool sameOutfit,bool requireAuthored){return sameOutfit||(!headNamed&&!requireAuthored);}
// All mesh components that follow a master pose must share its rig. An authored
// independent head is allowed only with an exact matching outfit association.
inline bool RigCompatible(uintptr_t master,uintptr_t body,uintptr_t head,
                          bool separateHead,bool headSlaved,bool sameOutfit,
                          uintptr_t classAnimationRig,bool requiresClassAnimation){
    if(!master||!body||body!=master)return false;
    if(requiresClassAnimation&&(!classAnimationRig||classAnimationRig!=master))return false;
    if(classAnimationRig&&classAnimationRig!=master)return false;
    if(!separateHead)return true;
    return head&&(head==master||(!headSlaved&&sameOutfit));
}
// A declared master list is stronger evidence than sharing a Skeleton object.
// A generic head must not override an explicit different master or outfit.
inline bool MasterCompatible(bool declared,bool matching,bool authored,bool strict){
    if(declared&&!matching)return false;
    return !strict||authored||matching;
}
inline bool RenderMismatch(uintptr_t wanted,uintptr_t actual,bool registered){
    return wanted?(!registered||wanted!=actual):(registered&&actual!=0);
}
}
