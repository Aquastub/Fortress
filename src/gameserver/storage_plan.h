#pragma once
#include <cstdint>
namespace storageplan {
inline int Fill(int existing,int limit,int requested) {
    if(existing<=0||limit<=existing||requested<=0)return 0;
    int room=limit-existing;return room<requested?room:requested;
}
inline bool Balanced(int64_t p,int64_t v,int64_t np,int64_t nv,int count,bool deposit) {
    return count>0 && np==p+(deposit?-count:count) && nv==v+(deposit?count:-count) && np>=0 && nv>=0;
}
}
