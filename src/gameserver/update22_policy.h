#pragma once
#include <cstdint>
#include <cmath>
#include <string>
namespace ot22 {
struct DeathGate {
    uintptr_t world=0,state=0,controller=0,pawn=0;
    int32_t index=-1,name=0,number=0;
    bool armed=false;
    bool Matches(uintptr_t w,uintptr_t s,uintptr_t c,uintptr_t p,int32_t i,int32_t n,int32_t num) const {
        return armed&&w==world&&s==state&&c==controller&&p==pawn&&i==index&&n==name&&num==number;
    }
    void Observe(uintptr_t w,uintptr_t s,uintptr_t c,uintptr_t p,int32_t i,int32_t n,int32_t num,bool ready,float hp,float maxhp){
        if(!ready||!w||!s||!c||!p||i<0)return;
        if(std::isfinite(hp)&&std::isfinite(maxhp)&&hp>0&&maxhp>0){world=w;state=s;controller=c;pawn=p;index=i;name=n;number=num;armed=true;}
    }
};
inline bool Dead(float hp,float maxhp){return std::isfinite(hp)&&std::isfinite(maxhp)&&maxhp>0&&hp<=0;}
inline bool DeathDelayElapsed(uint64_t now,uint64_t deathAt){return deathAt&&now>=deathAt&&now-deathAt>=3000;}
inline bool MarkInRange(float distance,bool night){return std::isfinite(distance)&&distance>=0&&distance<=(night?4000.0f:2500.0f);}
// Canonicalize UUIDs, never confuse a non-UUID name or prefix with a profile item.
inline std::string HeroKey(const std::string& raw){std::string key;for(unsigned char c:raw){if(c=='-'||c=='{'||c=='}')continue;if(c>='A'&&c<='F')c=static_cast<unsigned char>(c+32);if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return raw;key+=static_cast<char>(c);}return key.size()==32?key:raw;}
}
