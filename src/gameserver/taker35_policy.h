#pragma once
#include <cstdint>
#include <cmath>
#include <string_view>
namespace ot35 {
struct Identity {std::uintptr_t object=0;std::int32_t index=-1,serial=0,name=0,number=0;
 bool operator==(const Identity& b)const{return object&&object==b.object&&index==b.index&&serial==b.serial&&name==b.name&&number==b.number;}};
inline bool Hit(float hp,float shield,float hpAfter,float shieldAfter){return std::isfinite(hp)&&std::isfinite(shield)&&std::isfinite(hpAfter)&&std::isfinite(shieldAfter)&&hp>0.f&&hpAfter>0.f&&(hpAfter<hp-0.01f||shieldAfter<shield-0.01f);}
inline bool Pursues(bool horde,bool marked,bool alarm,bool nearby){return horde&&(marked||alarm||nearby);}
inline constexpr wchar_t MarkNotice[]=L"You've been marked by a Taker! The horde is coming. Take it out!";
enum class Element:unsigned {Normal,Fire,Ice,Lightning};
inline const char* Name(Element e){return e==Element::Fire?"fire":e==Element::Ice?"ice":e==Element::Lightning?"lightning":"normal";}
inline const char* Kind(std::string_view k,Element e,bool custom=true){
 const char* const regular[]={"husk","fire","ice","lightning"};const char* const husky[]={"husky","husky_fire","husky_ice","husky_lightning"};const char* const dwarf[]={"dwarf","dwarf_fire","dwarf_ice","dwarf_lightning"};const char* const smasher[]={"smasher","smasher_fire","smasher_ice","smasher_lightning"};
 unsigned i=static_cast<unsigned>(e);if(i>3)i=0;
 for(unsigned j=0;j<4;++j){if(k==regular[j])return regular[i];if(k==husky[j])return husky[i];if(k==dwarf[j])return dwarf[i];if(k==smasher[j])return smasher[i];}
 if(custom&&!i&&k=="poison")return "bombshell";
 if(custom&&i&&(k=="pitcher"||k=="beehive"||k=="bombshell"||k=="poison"||k=="sploder"||k=="trashman"))return regular[i];
 return nullptr;
}
}
