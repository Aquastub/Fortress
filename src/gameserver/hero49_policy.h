#pragma once
#include <string_view>
#include <cstdint>
namespace ot49 {
inline constexpr std::wstring_view Leaf(std::wstring_view s){const auto p=s.rfind(L'.');return p==s.npos?s:s.substr(p+1);}
inline constexpr bool Allowed(std::wstring_view body,std::wstring_view head,std::wstring_view accessory={},std::wstring_view raw={}){
    body=Leaf(body);head=Leaf(head);accessory=Leaf(accessory);raw=Leaf(raw);
    if(body==L"MPR_SK_L_MALE_Base"||body==L"MPR_SK_L_MALE_Base_Modified"||body==L"M_L_Body_01"||body==L"MPR_M_Med_Soldier_Naked"||body==L"MPR_SK_S_MALE_Base")return false;
    if(raw==L"Player_Large_Apose"||raw==L"Player_Small_Apose")return false;
    if((accessory.find(L"Holster")!=accessory.npos||accessory.find(L"Minigun")!=accessory.npos||accessory.find(L"Gatling")!=accessory.npos)&&body!=L"M_Med_Soldier_01")return false;
    return true;
}
inline constexpr bool StandardSoldier(std::wstring_view body,bool raw){return !raw&&Leaf(body)==L"M_Med_Soldier_01";}
// Show one bounded recruitment row per class even when the real roster exceeds five.
inline constexpr int32_t AvailableSlots(int32_t nativeCount){return nativeCount<1?1:nativeCount>8?8:nativeCount;}
}
