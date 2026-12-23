#include "../src/gameserver/population41_policy.h"
#include "../src/gameserver/ambient_policy.h"
#include "../src/gameserver/night_policy.h"
#include "../src/gameserver/alarm_horde.h"
#include "../src/gameserver/polish40_policy.h"
#include <cassert>
#include <iostream>
int main(){
 int tests=0;
 #define CHECK(expr) do { assert(expr); ++tests; } while(0)
 CHECK(otambient::Target(0)==0);
 CHECK(otambient::Target(1)==32);
 CHECK(otnight::Target(1,true)==48);
 CHECK(otnight::Target(4,false)==47);
 CHECK(otnight::Target(4,true)==63);
 CHECK(otnight::Target(100,true)==63);
 CHECK(otnight::Target(-1,true)==0);
 CHECK(ot41::WorldCap(false)==72);
 CHECK(ot41::WorldCap(true)==96);
 CHECK(ot41::SpawnCap(false,true)==56);
 CHECK(ot41::SpawnCap(true,true)==80);
 CHECK(ot41::Available(32,0,false,true)==24);
 CHECK(ot41::Available(48,0,true,true)==32);
 CHECK(!ot41::CanSpawn(56,0,false,true));
 CHECK(ot41::CanSpawn(56,0,false,false));
 CHECK(!ot41::CanSpawn(72,0,false,false));
 CHECK(!ot41::CanSpawn(96,0,true,false));
 CHECK(!ot41::CanSpawn(55,1,false,true));
 CHECK(!ot41::CanSpawn(90,0,false,true)); // dawn: existing actors not deleted, no replacement
 CHECK(ot41::CanSpawn(55,0,false,true));
 CHECK(othorde::MaxAlive==24&&othorde::GroupSize==6);
 CHECK(othorde::ReinforceMs==1000);
 CHECK(ot40::SpawnIntervalMs==200&&ot40::GoalWork==8);
 CHECK(ot40::SmasherRespawnMs==90000&&ot40::TakerRespawnMs==45000);
 CHECK(ot40::AmbientRespawnMs==12000&&ot40::HordeRespawnMs==3000);
 ot40::ReplacementSlots slots;slots.Removed(ot40::Pool::Ambient,1000);
 CHECK(slots.Cooling(ot40::Pool::Ambient,12999)==1);
 CHECK(slots.Cooling(ot40::Pool::Ambient,13000)==0);
 ot41::ReturnGate gate;
 CHECK(!gate.Observe(1000,false,true));
 CHECK(!gate.Observe(2000,true,true));
 CHECK(!gate.Observe(4499,true,true));
 CHECK(gate.Observe(4500,true,true));
 gate.Reset();CHECK(!gate.Observe(1000,true,false));
 CHECK(!gate.Observe(5999,true,false));CHECK(gate.Observe(6000,true,false));
 gate.Reset();CHECK(!gate.Observe(1000,true,true));
 CHECK(!gate.Observe(3000,false,true));CHECK(!gate.Observe(3500,true,true));
 CHECK(!gate.Observe(5999,true,true));CHECK(gate.Observe(6000,true,true));
 std::cout<<"PASS "<<tests<<" population, cooldown, and loading-gate checks\n";
}
