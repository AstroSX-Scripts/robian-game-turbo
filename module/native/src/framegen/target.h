#pragma once
#include <cstdint>

namespace rtx::fg {
struct State;
enum class TargetPhase { Measure, Reached, Trial, Active, Cooldown };
struct Target {
    TargetPhase phase = TargetPhase::Measure;
    uint64_t since = 0, last = 0, nativeStart = 0, generatedStart = 0, accountedGenerated = 0;
    uint64_t activeSince = 0;
    uint64_t warmupUntil = 0;
    double baseline = 0, credit = 0;
    double candidateNative = 0, rejectedBaseline = 0, rejectedNative = 0;
    double budgetScale = 1;
    uint32_t requested = 0;
    unsigned deficitWindows = 0;
    bool earlyChecked = false;
    bool missingLogged = false, rejectionLogged = false;
};
bool chooseTargetGeneration(State &state, uint64_t now, uint64_t sourceInterval);
uint32_t generatedFrameBudget(const State &state);
void targetResourcesPrepared(State &state, uint64_t now);
}
