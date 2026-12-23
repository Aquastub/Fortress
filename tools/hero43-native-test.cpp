#include "hero_variants.h"
#include "hero43_raw_policy.h"
#include <cassert>
#include <set>
#include <string>
#include <iostream>
int main(){
    std::set<std::string> ids;std::set<std::wstring> bodies,heads,raw,accessories,swatches;size_t active=0,base=0;
    for(const auto& v:otvariants::Catalog){
        assert(ids.insert(v.id).second);assert(otvariants::Find(v.id)==&v);if(!v.recruitable)continue;++active;
        if(v.rawMesh){
            assert(v.rawFallback&&!v.accessory);auto anchor=otvariants::Find(v.rawFallback);
            assert(anchor&&anchor->recruitable&&!anchor->rawMesh&&!anchor->accessory);
            assert(v.gender==anchor->gender&&std::string(v.hero)==anchor->hero);
            assert(std::wstring(v.body)==anchor->body&&std::wstring(v.head)==anchor->head);
            assert(raw.insert(v.rawMesh).second);continue;
        }
        bodies.insert(v.body);heads.insert(v.head);
        if(v.accessory){assert(v.accessorySlot>=2&&v.accessorySlot<=7);if(v.accessorySlot<=5)accessories.insert(v.accessory);else swatches.insert(v.accessory);}else ++base;
    }
    assert(active==2991&&base==87&&bodies.size()==24&&heads.size()==20&&raw.size()==8&&accessories.size()==112&&swatches.size()==12);
    assert(otvariants::BaseCatalog().size()==96);
    for(auto v:otvariants::BaseCatalog())assert(!v->rawMesh);
    ot43::BoneMap master,old;for(uint32_t i=1;i<=30;++i)master[{i,0}]={i-1,0};
    for(uint32_t i=1;i<=25;++i)old[{i,0}]={i-1,0};
    assert(ot43::Compatible(old,master,true,true));assert(ot43::Compatible(old,master,false,true));
    assert(ot43::Compatible(old,master,true,false));assert(!ot43::Compatible(old,master,false,false));
    auto bad=old;bad[{99,0}]={25,0};assert(!ot43::Compatible(bad,master,true,true));
    bad=old;bad[{20,0}]={18,0};assert(!ot43::Compatible(bad,master,false,true));
    bad=old;bad[{1,0}]={25,0};assert(!ot43::ValidBoneMap(bad,true));
    bad=old;bad.erase({10,0});assert(!ot43::ValidBoneMap(bad,true));
    bad=old;bad[{2,0}]={0,0};assert(!ot43::ValidBoneMap(bad,true));
    assert(ot43::SlotMatches(true,100,100));assert(!ot43::SlotMatches(false,100,100));
    assert(ot43::SlotMatches(false,100,0));assert(!ot43::SlotMatches(true,100,0));
    assert(ot43::SlotMatches(true,0,0));assert(!ot43::SlotMatches(true,101,100));
    std::cout<<active<<" active candidates, "<<raw.size()<<" raw candidates, original authored catalog and bone/slot guards PASS\n";
}
