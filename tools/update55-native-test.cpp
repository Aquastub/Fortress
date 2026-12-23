#include "../src/gameserver/void55_policy.h"
#include <cassert>
#include <limits>
#include <iostream>
int main(){
 using ot55::CanVoidDeath;using ot55::BelowWorld;
 assert(BelowWorld(-5001));assert(!BelowWorld(-5000));assert(!BelowWorld(-4999));assert(!BelowWorld(std::numeric_limits<float>::quiet_NaN()));assert(!BelowWorld(-std::numeric_limits<float>::infinity()));
 assert(CanVoidDeath(true,true,false,true,false,true,true,1));
 assert(!CanVoidDeath(false,true,false,true,false,true,true,1));
 assert(!CanVoidDeath(true,false,false,true,false,true,true,1));
 assert(!CanVoidDeath(true,true,true,true,false,true,true,1));
 assert(!CanVoidDeath(true,true,false,false,false,true,true,1));
 assert(!CanVoidDeath(true,true,false,true,true,true,true,1));
 assert(!CanVoidDeath(true,true,false,true,false,false,true,1));
 assert(!CanVoidDeath(true,true,false,true,false,true,false,1));
 assert(!CanVoidDeath(true,true,false,true,false,true,true,2));
 assert(!CanVoidDeath(true,true,false,true,false,true,true,4));
 std::cout<<"15 void threshold and eligibility checks passed\n";
}
