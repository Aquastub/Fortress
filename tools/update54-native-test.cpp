#include "../src/gameserver/gadget54_policy.h"
#include <cassert>
#include <string_view>
#include <iostream>
int main(){using namespace ot54;
 assert(std::string_view(AmmoFor("GA_Commando_FragGrenade_C"))=="AmmoDataFragGrenades");
 assert(std::string_view(AmmoFor("GA_Ninja_ThrowingStars_C"))=="AmmoDataThrowingStar");
 assert(std::string_view(AmmoFor("GA_M80_C"))=="AmmoDataM80");
 assert(std::string_view(AmmoFor("GA_Weapon_M80_C"))=="AmmoDataM80");
 assert(std::string_view(AmmoFor("GA_BottleRocket_C"))=="AmmoDataBottleRockets");
 assert(std::string_view(AmmoFor("GA_Weapon_BottleRocket_C"))=="AmmoDataBottleRockets");
 assert(std::string_view(AmmoFor("GA_Generic_BotTurret_C"))=="AmmoDataBotTurret");
 assert(!AmmoFor("GA_Commando_Shockwave_C"));
 assert(Charge(1,5,5)==1); assert(Charge(1,5,4)==0);
 assert(Charge(2,5,4)==1); assert(Charge(2,5,3)==0);
 assert(Charge(5,5,0)==0); assert(Charge(10,5,2)==2);
 assert(Outstanding(1,1,1)==1);assert(Outstanding(1,1,0)==0);
 std::cout<<"16 stock policy assertions passed\n";
}
