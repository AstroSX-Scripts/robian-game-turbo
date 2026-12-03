#pragma once
#include <cstdint>
#include <deque>
namespace rtx::fg { struct State; }
namespace rtx::display {
enum class Kind : unsigned { Native, Generated };
enum class Outcome { Presented, NotDisplayed, Latched, NotLatched, Unknown };
struct Frame {
    uint64_t serial = 0, id = 0, submitted = 0, duration = 0;
    Kind kind = Kind::Native;
    bool feedback = false;
};
struct Tracker {
    const char *api = "unknown";
    uint64_t surface = 0, nextSerial = 1, nextId = 1, refresh = 0;
    uint64_t lastOutputCapSubmit = 0;
    uint64_t lastSubmit = 0, lastActual = 0, lastPoll = 0, reportTime = 0;
    uint64_t submitted[2]{}, confirmed[2]{}, notDisplayed[2]{}, unknown[2]{}, failed[2]{};
    uint64_t latched[2]{}, notLatched[2]{};
    uint64_t previousConfirmed[2]{}, previousSubmitted[2]{}, sameTime = 0;
    std::deque<Frame> pending;
    std::deque<uint64_t> actualTimes;
    bool initialized = false, supported = false, generatedLast = false, generationRejected = false;
    bool feedbackIsLatch = false;
};
const char *kindName(Kind kind);
void identify(Tracker &tracker, const char *api, uint64_t surface);
void traceSpacing(Tracker &tracker, Kind kind);
void paceOutputCeiling(Tracker &tracker);
Frame begin(Tracker &tracker, Kind kind, uint64_t id, bool feedback);
void decision(fg::State &state, const char *api, uint64_t sourceInterval, bool selected);
void submitted(Tracker &tracker, Frame frame, bool success, int result);
void resolved(Tracker &tracker, const Frame &frame, Outcome outcome, uint64_t actual, const char *reason);
void expire(Tracker &tracker, bool retiring = false);
void report(Tracker &tracker, bool force = false);
}
