#include "../src/gameserver/hero49_policy.h"
#include "../src/gameserver/hero_variants.h"
#include <cassert>
#include <iostream>
int main(){
 for(int i=-1000;i<=1000;++i){const int n=ot49::AvailableSlots(i);assert(n>=1&&n<=8);if(i>=1&&i<=8)assert(n==i);}
 assert(ot49::AvailableSlots(INT32_MIN)==1&&ot49::AvailableSlots(INT32_MAX)==8);
 assert(!ot49::Allowed(L"MPR_M_Med_Soldier_Naked",L"M_M_Head_01"));
 assert(ot49::Allowed(L"M_M_Body_01",L"M_M_Head_01"));
 assert(ot49::Allowed(L"F_S_PartyGown",L"F_S_Head11"));
 assert(!ot49::Allowed(L"MPR_SK_L_MALE_Base",L"M_L_Head_01"));
 assert(ot49::Allowed(L"F_SML_Outlander",L"F_S_Head11"));
 assert(ot49::Allowed(L"F_SML_Outlander",L"F_S_Outlander_02_Head_01"));
 assert(!ot49::Allowed(L"MPR_M_Med_Soldier_Skinned",L"M_M_Head_01",L"Minigun"));
 assert(ot49::StandardSoldier(L"/Game/Path.M_Med_Soldier_01",false));
 assert(!ot49::StandardSoldier(L"M_Med_Soldier_01",true));
 for(const auto& v:otvariants::Catalog)if(v.recruitable&&ot49::Allowed(v.body,v.head,v.accessory?v.accessory:L"",v.rawMesh?v.rawMesh:L""))std::cout<<v.id<<'\n';
}
