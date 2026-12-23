#include "hero_variants.h"
#include <cassert>
#include <set>
#include <string>
#include <iostream>
int main(){std::set<std::string> ids;std::set<std::wstring> bodies,heads,accessories,swatches;size_t active=0,base=0;
 for(const auto& v:otvariants::Catalog){assert(ids.insert(v.id).second);assert(otvariants::Find(v.id)==&v);if(!v.recruitable||v.rawMesh)continue;active++;bodies.insert(v.body);heads.insert(v.head);if(v.accessory){assert(v.accessorySlot>=2&&v.accessorySlot<=7);if(v.accessorySlot<=5)accessories.insert(v.accessory);else swatches.insert(v.accessory);}else base++;}
 assert(active==2983&&base==87&&bodies.size()==24&&heads.size()==20&&accessories.size()==112&&swatches.size()==12);
 assert(otvariants::BaseCatalog().size()==96);
 std::cout<<active<<" active native candidates; "<<base<<" base pairs; "<<accessories.size()<<" distinct accessories; "<<swatches.size()<<" hair/skin swatches\n";
}
