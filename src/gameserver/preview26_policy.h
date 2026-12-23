#pragma once
#include <array>
#include <cstdint>
namespace ot26 {
using RenderStamp=std::array<uintptr_t,35>;
inline bool NeedsRebuild(bool valid,const RenderStamp& previous,const RenderStamp& current){return !valid||previous!=current;}
enum class IdleResult { Played, Retry, Rejected };
// One native idle restore per actual mesh rebuild. A missing animation instance
// may become ready asynchronously; retry briefly, but never loop indefinitely.
struct IdleRetry {
    int remaining=0;
    uint64_t next=0;
    void Schedule(uint64_t now){remaining=3;next=now;}
    void Cancel(){remaining=0;next=0;}
    bool Pending()const{return remaining>0;}
    bool Due(uint64_t now)const{return Pending()&&now>=next;}
    void Finish(uint64_t now,IdleResult result){
        if(!Pending())return;
        if(result!=IdleResult::Retry){Cancel();return;}
        --remaining;next=now+250;
    }
};
}
