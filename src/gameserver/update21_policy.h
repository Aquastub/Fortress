#pragma once
#include <cstdint>
namespace ot21 {
inline bool RestoreHarvest(bool found,bool removedStillExists,bool slotOccupied,bool forced){return found&&!removedStillExists&&(forced||!slotOccupied);}
inline bool AlarmPursues(bool alarm,bool playing,float distance,float limit){return alarm&&(playing||distance<limit);}
inline bool RetryAlarm(bool alarm,bool goal,int retries,uint64_t now,uint64_t next,float distance){return alarm&&goal&&retries<2&&now>=next&&distance>450.0f;}
inline bool PendingWorld(uintptr_t origin,uintptr_t current){return !origin||origin==current;}
inline uint64_t DeathResultsAt(uint64_t now,uint64_t deathAt,uint64_t delay){const auto earliest=deathAt+delay;return earliest>now+1000?earliest:now+1000;}
}
