#pragma once
#include "engine.h"
#include "memory.h"
namespace reflected {
struct BoolField {
    int offset=-1; uint8_t mask=0, value=0;
    explicit operator bool() const { return offset>=0 && mask && value; }
};
// OT6.5 UBoolProperty constructor at D9B020: FieldSize/ByteOffset/ByteMask/FieldMask at 50..53.
inline BoolField Boolean(uintptr_t owner,const char* name,int limit) {
    auto p=engine::FindPropertyOn(owner,name);
    if(!engine::IsA(p,"BoolProperty")) return {};
    int off=mem::ReadOr<int32_t>(p+0x3c,-1), size=mem::ReadOr<int32_t>(p+0x24);
    auto bytes=mem::ReadOr<uint8_t>(p+0x50), byte=mem::ReadOr<uint8_t>(p+0x51);
    auto value=mem::ReadOr<uint8_t>(p+0x52), mask=mem::ReadOr<uint8_t>(p+0x53);
    if(off<0 || size<=0 || bytes==0 || byte>=size || off>=limit || byte>=limit-off || !value || !mask || (value&mask)!=value) return {};
    return {off+byte,mask,value};
}
inline bool Get(BoolField f,uintptr_t base) {return f && base && (mem::ReadOr<uint8_t>(base+f.offset)&f.mask)!=0;}
inline bool Set(BoolField f,uintptr_t base,bool value) {
    if(!f || !base || !mem::Readable(base+f.offset,1)) return false;
    auto& byte=engine::At<uint8_t>(base,f.offset); byte=static_cast<uint8_t>((byte&~f.mask)|(value?f.value:0));return true;
}
}
