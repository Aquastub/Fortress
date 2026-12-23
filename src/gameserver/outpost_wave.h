#pragma once
#include <cstdint>

// Mission_OutpostSetup reuses its defense and breather objectives for the
// first amplifier's two waves. Keep this policy separate from UObject access.
namespace outpost_wave {
enum class Kind { Other, Defense, Breather };
struct Cycle {
    uintptr_t defense=0, breather=0;
    bool firstWon=false, defenseReopened=false, breatherReopened=false, secondBreatherWon=false;

    void Reset() { *this=Cycle{}; }
    void Started(uintptr_t objective, Kind kind) {
        if(kind==Kind::Defense && !defense && !firstWon) defense=objective;
    }
    void Succeeded(uintptr_t objective, Kind kind) {
        if(!defense) return;
        if(firstWon) {
            if(kind==Kind::Breather && objective==breather && breatherReopened) secondBreatherWon=true;
            return;
        }
        if(kind==Kind::Breather && !breather) breather=objective;
        if(kind==Kind::Defense && objective==defense) firstWon=true;
    }
    bool CanReopen(uintptr_t objective, Kind kind) const {
        if(!firstWon || !objective) return false;
        if(kind==Kind::Defense) return objective==defense && !defenseReopened;
        if(kind==Kind::Breather) return objective==breather && !breatherReopened;
        return false;
    }
    bool Reopen(uintptr_t objective, Kind kind) {
        if(!CanReopen(objective,kind)) return false;
        if(kind==Kind::Defense) defenseReopened=true;
        else breatherReopened=true;
        return true;
    }
    bool AttackCore() const { return defenseReopened && secondBreatherWon; }
    uintptr_t Goal(uintptr_t amplifier, uintptr_t core) const {
        // Never change the installed/defended shield tracked for quest credit.
        return AttackCore() ? core : amplifier;
    }
};
}
