#include "../src/gameserver/update58_policy.h"
#include "../src/gameserver/update57_policy.h"
#include <cassert>
#include <iostream>
int main(){using namespace ot58;
    assert(std::wstring(Heading())==L"A Hero Has Fallen");
    assert(DeathMessage(L"Lawerence \"Fish\" Flores")==L"Lawerence \"Fish\" Flores has fallen and is permanently lost.\nTheir sacrifice will not be forgotten.");
    assert(HeadingRank("textblock_0",L"Uh oh. There was a problem.")==3);
    assert(HeadingRank("error_message",L"Uh oh. There was a problem.")==3);
    assert(HeadingRank("textblock_0",L"UH OH! There was a problem.")==3);
    assert(HeadingRank("title_text",L"")==2);
    assert(HeadingRank("header",L"Problem")==2);
    assert(HeadingRank("heading",L"")==2);
    assert(HeadingRank("close_button",L"Uh oh. There was a problem.")==0);
    assert(HeadingRank("message_title",L"Other")==0);
    assert(HeadingRank("body",L"Fallen hero")==0);
    assert(HeadingRank("textblock_1",L"Close")==0);
    assert(ExactDeathBody("hero-1:4162","hero-1"));
    assert(!ExactDeathBody("hero-12:4162","hero-1"));
    assert(!ExactDeathBody("hero-1:","hero-1"));
    assert(!ExactDeathBody("hero-1:416","hero-1"));
    assert(!ExactDeathBody("hero-1:zz","hero-1"));
    assert(!ExactDeathBody("hero-1:4162",""));
    assert(!ExactDeathBody("hero 1:4162","hero 1"));
    assert(!ExactDeathBody("hero-1:"+std::string(1026,'a'),"hero-1"));
    assert(!ot57::DialogDismissed(false,true,1,1,true));
    assert(!ot57::DialogDismissed(true,false,1,1,true));
    assert(ot57::DialogDismissed(true,true,1,1,true));
    std::cout<<"23 portable checks passed\n";
}
