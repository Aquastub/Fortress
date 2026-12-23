#pragma once
#include <cstdint>
namespace ot47 {
// Coalesce rapid native outfit/selection changes before modifying a preview.
// A generation change invalidates every in-progress rendering operation.
class PreviewEpoch {
    uint64_t generation_=0, ready_=0;
    unsigned nativeDepth_=0;
public:
    static constexpr uint64_t SettleMs=500;
    void Changed(uint64_t now){++generation_;ready_=now+SettleMs;}
    uint64_t Value()const{return generation_;}
    void BeginNative(uint64_t now){++nativeDepth_;Changed(now);}
    void EndNative(uint64_t now){if(nativeDepth_)--nativeDepth_;Changed(now);}
    bool Ready(uint64_t now)const{return nativeDepth_==0&&now>=ready_;}
};
}
