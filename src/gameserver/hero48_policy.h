#pragma once
#include <cstdint>
namespace ot48 {
// The native widget creates one row per empty slot. Keep recruitment available
// without creating hundreds of empty widgets. This does not cap the roster.
constexpr int32_t AvailableSlots(int32_t nativeCount){return nativeCount<1?1:nativeCount>8?8:nativeCount;}
}
