#include "../src/gameserver/update57_policy.h"
#include <cassert>
#include <iostream>
int main(){using namespace ot57;
    assert(SamePawnIdentity(1,2,3,4,1,2,3,4));
    assert(SamePawnIdentity(1,0,3,4,1,2,3,4));
    assert(!SamePawnIdentity(1,2,3,4,1,9,3,4));
    assert(!SamePawnIdentity(1,2,3,4,2,2,3,4));
    assert(!SamePawnIdentity(1,2,3,4,1,2,5,4));
    assert(!SamePawnIdentity(1,2,3,4,1,2,3,5));
    assert(!SamePawnIdentity(-1,0,3,4,-1,0,3,4));
    assert(!SamePawnIdentity(1,-1,3,4,1,-1,3,4));
    assert(CanAnimateOriginal(1,1));
    assert(CanAnimateOriginal(0,1));
    assert(!CanAnimateOriginal(2,1));
    assert(!CanAnimateOriginal(0,0));
    assert(DialogReportedVisible(1,1,1));
    assert(DialogReportedVisible(-1,1,1));
    assert(!DialogReportedVisible(0,1,1));
    assert(!DialogReportedVisible(1,0,1));
    assert(!DialogReportedVisible(1,1,0));
    assert(!DialogReportedVisible(1,1,-1));
    assert(!DialogDismissed(false,true,1,1,true));
    assert(!DialogDismissed(false,false,0,0,false));
    assert(!DialogDismissed(true,false,1,1,true));
    assert(!DialogDismissed(true,false,-1,-1,true));
    assert(DialogDismissed(true,true,1,1,true));
    assert(DialogDismissed(true,false,0,1,true));
    assert(DialogDismissed(true,false,1,0,true));
    assert(DialogDismissed(true,false,-1,-1,false));
    assert(!ScreenAcknowledged(false,true,1500,1000));
    assert(!ScreenAcknowledged(true,false,1500,1000));
    assert(!ScreenAcknowledged(true,true,999,1000));
    assert(!ScreenAcknowledged(true,true,1399,1000));
    assert(ScreenAcknowledged(true,true,1400,1000));
    assert(ScreenAcknowledged(true,true,20999,1000));
    assert(!ScreenAcknowledged(true,true,21000,1000));
    std::cout<<"33 portable checks passed\n";
}
