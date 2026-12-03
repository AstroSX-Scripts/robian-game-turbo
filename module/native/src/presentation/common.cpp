#include "common.h"
#include "../settings.h"
#include "../fps_limiter.h"
#include "../framegen/state.h"
#include "../log.h"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <time.h>

namespace rtx::display {
const char *kindName(Kind kind) { return kind == Kind::Native ? "native" : "generated"; }
void identify(Tracker &t, const char *api, uint64_t surface) { t.api = api; t.surface = surface; }
void paceOutputCeiling(Tracker &t) {
    const auto &screenConfig = settings().screen;
    if (!(screenConfig.fields & screen::Fps) || !std::isfinite(screenConfig.fps) || screenConfig.fps < 1.f ||
        (!settings().nullFg && framegenEngine() != lsfg::Lossless) || framegenMultiplier() < 2) return;
    const auto period = uint64_t(std::ceil(1000000000.0 / screenConfig.fps));
    const auto deadline = t.lastOutputCapSubmit + period;
    if (t.lastOutputCapSubmit && deadline > fg::nowNs()) {
        const timespec at{time_t(deadline / 1000000000ULL), long(deadline % 1000000000ULL)};
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &at, nullptr) == EINTR) {}
    }
    t.lastOutputCapSubmit = fg::nowNs();
}
void traceSpacing(Tracker &t, Kind kind) {
    if (!settings().nullFgPresentLog || !t.lastSubmit || (kind == Kind::Native && !t.generatedLast)) return;
    uint64_t gap = std::max(frameIntervalNs(), t.refresh);
    RTX_INFO("[NullFG.Pacing] api=%s surface=0x%llx kind=%s referenceGapMs=%.3f waitedMs=0 submitGapMs=%.3f legacyPacingRequested=%u; blocking output spacing removed, native render thread is not delayed; separate scanouts unverified",
        t.api, static_cast<unsigned long long>(t.surface), kindName(kind), double(gap)/1e6,
        double(fg::nowNs()-t.lastSubmit)/1e6, settings().nullFgPresentPacing);
}
Frame begin(Tracker &t, Kind kind, uint64_t id, bool feedback) {
    Frame f{t.nextSerial++, id, fg::nowNs(), 0, kind, feedback};
    return f;
}
void decision(fg::State &s, const char *api, uint64_t interval, bool selected) {
    if (!settings().nullFg || !settings().nullFgPresentLog) return;
    const char *phase="unknown";
    switch (s.target.phase) {
        case fg::TargetPhase::Measure: phase="measure"; break;
        case fg::TargetPhase::Reached: phase="reached"; break;
        case fg::TargetPhase::Trial: phase="trial"; break;
        case fg::TargetPhase::Active: phase="active"; break;
        case fg::TargetPhase::Cooldown: phase="cooldown"; break;
    }
    uint64_t now=fg::nowNs();
    RTX_INFO("[NullFG.Decision] api=%s surface=0x%llx phase=%s sourceIntervalMs=%.3f target=%.2f baseline=%.2f credit=%.3f requested=%u history=%d selectedCapture=%d warmupRemainingMs=%.1f displayRejected=%d method=%s budgetScale=%.4f; selectedCapture with requested=0 primes the adjacent pair",
        api,static_cast<unsigned long long>(s.display.surface),phase,double(interval)/1e6,frameLimitHz(),s.target.baseline,s.target.credit,s.target.requested,int(s.history),int(selected),
        s.target.warmupUntil>now ? double(s.target.warmupUntil-now)/1e6 : 0,int(s.display.generationRejected),nullFgFrameBlending() ? "blend" : "motion",s.target.budgetScale);
}
void submitted(Tracker &t, Frame f, bool success, int result) {
    uint64_t end = fg::nowNs(); f.duration = end - f.submitted;
    unsigned k = unsigned(f.kind);
    if (!t.reportTime) t.reportTime = end;
    if (settings().nullFgPresentLog) RTX_INFO("[NullFG.Submit] api=%s surface=0x%llx serial=%llu id=%llu kind=%s result=%d accepted=%d submitNs=%llu callMs=%.3f gapMs=%.3f feedback=%s method=%s contentUnique=unverified",
        t.api, static_cast<unsigned long long>(t.surface), static_cast<unsigned long long>(f.serial), static_cast<unsigned long long>(f.id), kindName(f.kind), result, int(success),
        static_cast<unsigned long long>(f.submitted), double(f.duration)/1e6, t.lastSubmit ? double(f.submitted-t.lastSubmit)/1e6 : 0.0, t.supported && f.feedback ? "pending" : "unavailable",nullFgFrameBlending() ? "blend" : "motion");
    if (success) {
        ++t.submitted[k]; t.lastSubmit = f.submitted; t.generatedLast = f.kind == Kind::Generated;
        if (t.supported && f.feedback) {
            if (t.pending.size() >= 256) { resolved(t, t.pending.front(), Outcome::Unknown, 0, "pending_capacity"); t.pending.pop_front(); }
            t.pending.push_back(f);
        } else resolved(t, f, Outcome::Unknown, 0, "feedback_unavailable");
    } else ++t.failed[k];
}
void resolved(Tracker &t, const Frame &f, Outcome outcome, uint64_t actual, const char *reason) {
    uint64_t now=fg::nowNs();
    if ((outcome==Outcome::Presented || outcome==Outcome::Latched) && (actual>now+1000000ull || actual+1000000ull<f.submitted)) {
        outcome=Outcome::Unknown; actual=0; reason="timestamp_outside_submission_clock_window";
    }
    unsigned k = unsigned(f.kind); const char *name = "unknown";
    double gap = 0;
    if (outcome == Outcome::Presented && actual) {
        name = "presented"; ++t.confirmed[k];
        auto found=std::lower_bound(t.actualTimes.begin(),t.actualTimes.end(),actual);
        if (found!=t.actualTimes.end() && *found==actual) ++t.sameTime;
        else t.actualTimes.insert(found,actual);
        if (actual > t.lastActual) { gap = t.lastActual ? double(actual-t.lastActual)/1e6 : 0; t.lastActual = actual; }
        while (t.actualTimes.size()>256 || (!t.actualTimes.empty() && t.lastActual-t.actualTimes.front()>2000000000ull)) t.actualTimes.pop_front();
    } else if (outcome == Outcome::NotDisplayed) { name = "not_displayed"; ++t.notDisplayed[k]; }
    else if (outcome == Outcome::Latched) { name = "composition_latched"; ++t.latched[k]; }
    else if (outcome == Outcome::NotLatched) { name = "not_latched"; ++t.notLatched[k]; }
    else ++t.unknown[k];
    if (settings().nullFgPresentLog || outcome == Outcome::NotDisplayed) RTX_INFO("[NullFG.Feedback] api=%s surface=0x%llx serial=%llu id=%llu kind=%s outcome=%s reason=%s actualNs=%llu actualGapMs=%.3f feedbackAgeMs=%.3f contentUnique=unverified",
        t.api, static_cast<unsigned long long>(t.surface), static_cast<unsigned long long>(f.serial), static_cast<unsigned long long>(f.id), kindName(f.kind), name, reason,
        static_cast<unsigned long long>(actual), gap, double(fg::nowNs()-f.submitted)/1e6);
    if (!t.generationRejected && t.notDisplayed[1] >= 8 && !t.confirmed[1] && t.confirmed[0] >= 4) {
        t.generationRejected = true;
        RTX_WARN("[NullFG.Display] api=%s surface=0x%llx generation suspended: generated_not_displayed confirmedGenerated=0 notDisplayedGenerated=%llu; native output retained until surface restart", t.api, static_cast<unsigned long long>(t.surface), static_cast<unsigned long long>(t.notDisplayed[1]));
    }
}
void expire(Tracker &t, bool retiring) {
    uint64_t now = fg::nowNs();
    for (auto it=t.pending.begin(); it!=t.pending.end();) {
        if (retiring || now-it->submitted > 2000000000ull) {
            resolved(t, *it, Outcome::Unknown, 0, retiring ? "surface_retired" : "feedback_timeout"); it=t.pending.erase(it);
        } else ++it;
    }
}
void report(Tracker &t, bool force) {
    uint64_t now = fg::nowNs();
    if (!t.reportTime) { t.reportTime=now; return; }
    if (!force && now-t.reportTime < 2000000000ull) return;
    double seconds = double(now-t.reportTime)/1e9;
    RTX_INFO("[NullFG.Display] api=%s surface=0x%llx feedbackSupported=%d submittedNative=%llu submittedGenerated=%llu confirmedNative=%llu confirmedGenerated=%llu notDisplayedNative=%llu notDisplayedGenerated=%llu unknownNative=%llu unknownGenerated=%llu failedNative=%llu failedGenerated=%llu pending=%zu submitNative/s=%.1f submitGenerated/s=%.1f confirmedFeedbackNative/s=%.1f confirmedFeedbackGenerated/s=%.1f; confirmed buffers are not proof of unique motion images",
        t.api, static_cast<unsigned long long>(t.surface), int(t.supported),
        static_cast<unsigned long long>(t.submitted[0]), static_cast<unsigned long long>(t.submitted[1]),
        static_cast<unsigned long long>(t.confirmed[0]), static_cast<unsigned long long>(t.confirmed[1]),
        static_cast<unsigned long long>(t.notDisplayed[0]), static_cast<unsigned long long>(t.notDisplayed[1]),
        static_cast<unsigned long long>(t.unknown[0]), static_cast<unsigned long long>(t.unknown[1]),
        static_cast<unsigned long long>(t.failed[0]), static_cast<unsigned long long>(t.failed[1]), t.pending.size(),
        seconds>0 ? double(t.submitted[0]-t.previousSubmitted[0])/seconds : 0, seconds>0 ? double(t.submitted[1]-t.previousSubmitted[1])/seconds : 0,
        seconds>0 ? double(t.confirmed[0]-t.previousConfirmed[0])/seconds : 0, seconds>0 ? double(t.confirmed[1]-t.previousConfirmed[1])/seconds : 0);
    double span=t.actualTimes.size()>1 ? double(t.actualTimes.back()-t.actualTimes.front()) : 0;
    double age=t.lastActual && now>=t.lastActual ? double(now-t.lastActual)/1e6 : -1;
    double minimum=-1,maximum=-1;
    for (size_t i=1;i<t.actualTimes.size();++i) {
        double gap=double(t.actualTimes[i]-t.actualTimes[i-1])/1e6;
        minimum=minimum<0 ? gap : std::min(minimum,gap); maximum=std::max(maximum,gap);
    }
    RTX_INFO("[NullFG.DisplayCadence] api=%s surface=0x%llx recentDisplayUpdateHz=%.2f displayGapAvgMs=%.3f minMs=%.3f maxMs=%.3f recentDistinctTimes=%zu duplicateTimestampFeedback=%llu actualAgeMs=%.3f refreshMs=%.3f; -1 means insufficient or stale feedback, not app-rendered FPS",
        t.api,static_cast<unsigned long long>(t.surface),span>0 && age>=0 && age<2000 ? double(t.actualTimes.size()-1)*1e9/span : -1,
        span>0 ? span/double(t.actualTimes.size()-1)/1e6 : -1,minimum,maximum,t.actualTimes.size(),static_cast<unsigned long long>(t.sameTime),age,double(t.refresh)/1e6);
    for (unsigned i=0;i<2;++i) { t.previousSubmitted[i]=t.submitted[i]; t.previousConfirmed[i]=t.confirmed[i]; }
    if (t.feedbackIsLatch) RTX_INFO("[NullFG.Composition] api=%s surface=0x%llx latchedNative=%llu latchedGenerated=%llu notLatchedNative=%llu notLatchedGenerated=%llu; compositor selection is not physical display confirmation, displayed FPS remains unknown",
        t.api,static_cast<unsigned long long>(t.surface),static_cast<unsigned long long>(t.latched[0]),static_cast<unsigned long long>(t.latched[1]),
        static_cast<unsigned long long>(t.notLatched[0]),static_cast<unsigned long long>(t.notLatched[1]));
    t.reportTime=now;
}
}
