#pragma once
#include <cstdint>
#include <cmath>
#include <algorithm>
#include <array>
#include <deque>
#include "population41_policy.h"

namespace ot40 {
// Restoration tuning, not values recovered from the original executable.
constexpr std::uint64_t SmasherRespawnMs = 90000;
constexpr std::uint64_t TakerRespawnMs = 45000;
constexpr std::uint64_t AmbientRespawnMs = 12000;
constexpr std::uint64_t HordeRespawnMs = 3000;
constexpr std::uint64_t FrontendSettleMs = 5000;
constexpr float TakerSpeedScale = 1.5f;
constexpr float NightDamageScale = 1.15f;
constexpr int SpawnIntervalMs = ot41::SpawnMs;
constexpr int GoalWork = 8;
constexpr double GoalBudgetMs = 1.0;
inline float FasterTaker(float speed) {
    return std::isfinite(speed) && speed > 0.f && speed < 1200.f ? (std::min)(speed*TakerSpeedScale, 1200.f) : speed;
}
struct Cooldown {
    std::uint64_t until = 0;
    void Removed(std::uint64_t now, std::uint64_t delay) { until = now + delay; }
    bool Ready(std::uint64_t now) const { return now >= until; }
};
enum class Pool : unsigned { Ambient, Alarm, Mark };
inline Pool PopulationPool(bool alarm, int group) { return !alarm ? Pool::Ambient : group < 0 ? Pool::Mark : Pool::Alarm; }
// Each missing pawn reserves precisely one replacement slot until its delay expires.
class ReplacementSlots {
    std::array<std::deque<std::uint64_t>,3> ready_{};
public:
    void Removed(Pool pool, std::uint64_t now) {
        ready_[static_cast<unsigned>(pool)].push_back(now + (pool == Pool::Ambient ? AmbientRespawnMs : HordeRespawnMs));
    }
    int Cooling(Pool pool, std::uint64_t now) {
        auto& queue = ready_[static_cast<unsigned>(pool)];
        while (!queue.empty() && queue.front() <= now) queue.pop_front();
        return static_cast<int>(queue.size());
    }
};
inline bool IsBaseDiscount(float value) { return std::isfinite(value) && std::abs(value - .9f) < .001f; }
}
