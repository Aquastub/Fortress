#include "../src/gameserver/update56_policy.h"
#include <cassert>
#include <limits>
#include <iostream>
int main(){
    using namespace ot56;
    assert(SameZone(1,2,3,1,2,3));
    assert(!SameZone(1,2,3,4,2,3));
    assert(!SameZone(1,2,3,1,4,3));
    assert(!SameZone(1,2,3,1,2,4));
    assert(!SameZone(0,0,0,0,0,0));
    assert(CanQueue(true,true,false,true,false,true,1));
    assert(!CanQueue(false,true,false,true,false,true,1));
    assert(!CanQueue(true,false,false,true,false,true,1));
    assert(!CanQueue(true,true,true,true,false,true,1));
    assert(!CanQueue(true,true,false,false,false,true,1));
    assert(!CanQueue(true,true,false,true,true,true,1));
    assert(!CanQueue(true,true,false,true,false,false,1));
    assert(!CanQueue(true,true,false,true,false,true,2));
    assert(!CanQueue(true,true,false,true,false,true,4));
    assert(VoidThreshold(-8192)==-5000);
    assert(VoidThreshold(-1000)==-872);
    assert(VoidThreshold(0)==-5000);
    assert(VoidThreshold(std::numeric_limits<float>::quiet_NaN())==-5000);
    assert(Below(-900,VoidThreshold(-1000)));
    assert(!Below(-800,VoidThreshold(-1000)));
    assert(!Below(std::numeric_limits<float>::quiet_NaN(),-5000));
    assert(MayAcknowledge(true,true,true));
    assert(!MayAcknowledge(false,true,true));
    assert(!MayAcknowledge(true,false,true));
    assert(!MayAcknowledge(true,true,false));
    std::cout << "25 native policy checks passed\n";
}
