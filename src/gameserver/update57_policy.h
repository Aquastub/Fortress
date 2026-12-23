#pragma once
#include <cstdint>
namespace ot57 {
// Serial numbers may be allocated lazily on the original UObject. Once a positive
// serial has been observed, never accept a recycled object with another serial.
inline constexpr bool SamePawnIdentity(int32_t armedIndex,int32_t armedSerial,int32_t armedName,int32_t armedNumber,int32_t index,int32_t serial,int32_t name,int32_t number){
    return armedIndex>=0&&armedSerial>=0&&index==armedIndex&&serial>=0&&(!armedSerial||serial==armedSerial)&&name==armedName&&number==armedNumber;
}
inline constexpr bool CanAnimateOriginal(uintptr_t possessed,uintptr_t original){return original&&(!possessed||possessed==original);}
// -1 is unavailable, not proof of hidden. A known false viewport state rejects a modal.
inline constexpr bool DialogReportedVisible(int mounted,int visible,int label){return mounted!=0&&visible==1&&label==1;}
inline constexpr bool DialogDismissed(bool wasVisible,bool explicitKey,int mounted,int visible,bool live){return wasVisible&&(explicitKey||mounted==0||visible==0||!live);}
inline constexpr bool ScreenAcknowledged(bool submitted,bool explicitKey,uint64_t now,uint64_t submittedAt){return submitted&&explicitKey&&now>=submittedAt&&now-submittedAt>=400&&now-submittedAt<20000;}
}
