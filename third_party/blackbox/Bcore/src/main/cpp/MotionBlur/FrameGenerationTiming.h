#pragma once

#include <cstdint>
#include <algorithm>
#include <cmath>

namespace virtual_blur {

inline unsigned frameGenSpareImages(float displayHz, double sourceHz, int multiplier) {
    const double slots = std::clamp(displayHz / (sourceHz > 0 ? sourceHz : 30.0), 1.0, 16.0);
    const int displayFrames = int(std::lround(slots));
    return std::clamp(std::max(displayFrames, multiplier) - 1, 3, 15);
}

// Use the entire source interval; never compress a slow pair into 50 ms.
inline uint64_t frameGenOutputStep(uint64_t sourcePeriod, unsigned outputCount, uint64_t displayPeriod) {
    const uint64_t step = sourcePeriod / std::max(1u, outputCount);
    return std::max<uint64_t>(1, std::max(step, displayPeriod));
}

// Limit timestamped FIFO queue lead without sleeping through a full source
// interval on the game's render thread. A separate presenter is required
// to remove this bound and avoid coupling source cadence to output pacing.
inline uint64_t frameGenBoundedPresentTime(uint64_t deadline, uint64_t refresh,
                                           uint64_t batchStart, uint64_t sourcePeriod) {
    if (!refresh || !sourcePeriod) return batchStart;
    const uint64_t lead=3*refresh;
    const uint64_t budget=std::min<uint64_t>(sourcePeriod/3,80000000ULL);
    const uint64_t earliest=deadline>lead?deadline-lead:0;
    return std::clamp(earliest,batchStart,batchStart+budget);
}

// A complete batch plus the previously displayed image and release-fence slack.
inline constexpr unsigned frameGenDirectOutputSlots = 24;

inline constexpr unsigned frameGenDirectCaptureSlots = 8;
inline uint64_t frameGenAlignDisplay(uint64_t time,uint64_t period,uint64_t phase){
    if(!period)return time;
    // The reference may be a future preferred frame timeline.
    const uint64_t origin=phase%period;
    if(time<=origin)return origin;
    return origin+((time-origin+period-1)/period)*period;
}
inline bool frameGenLayerStale(uint64_t now,uint64_t published,uint64_t sourcePeriod,uint64_t refresh){
    return published&&now>published+std::max(refresh+refresh/8,sourcePeriod+refresh/4);
}

enum class FrameGenPresentAction { Wait, Retire, RevealNative, Publish };
struct FrameGenPresentState {
    uint64_t now=0,deadline=0,lastDeadline=0,refresh=0,phase=0,logical=0,resumeFloor=0;
    bool current=true,expired=false,visible=true,synthetic=true,gpuReady=false,lateReported=false;
};
struct FrameGenPresentDecision {FrameGenPresentAction action;uint64_t deadline;bool retimed=false;};
inline FrameGenPresentDecision frameGenPresentationDecision(const FrameGenPresentState& f){
    using Action=FrameGenPresentAction;
    if(!f.current||f.expired||(!f.visible&&(f.synthetic||f.logical<f.resumeFloor)))return {Action::Retire,f.deadline};
    if(!f.gpuReady){
        if(f.now>f.deadline+f.refresh&&!f.lateReported)return {Action::RevealNative,f.deadline};
        return {Action::Wait,f.deadline};
    }
    const auto lead=std::max<uint64_t>(2000000,f.refresh*3/4);
    uint64_t deadline=std::max(f.deadline,f.lastDeadline+f.refresh);
    if(deadline<=f.now)deadline=std::max(deadline,frameGenAlignDisplay(f.now+lead,f.refresh,f.phase));
    return {deadline>f.now+lead?Action::Wait:Action::Publish,deadline,deadline!=f.deadline};
}

// A batch with N extra images uses the exact fractions i/(N+1).
// Cache each pair (N,i) independently; partial WSI acquisition must not
// quantize movement to a different temporal grid.
inline constexpr unsigned frameGenPhaseCacheSize = 120;
inline constexpr unsigned frameGenPhaseIndex(unsigned ordinal, unsigned count) {
    return count * (count - 1) / 2 + ordinal - 1;
}
inline constexpr float frameGenPhase(unsigned ordinal, unsigned count) {
    return float(ordinal) / float(count + 1);
}

class FrameGenerationTiming {
public:
    explicit FrameGenerationTiming(uint64_t displayPeriodNs) : displayPeriodNs_(displayPeriodNs) {}

    void beginPair(uint64_t sourceIntervalNs) {
        pairIntervalNs_=sourceIntervalNs;
        sourcePeriodNs_ = sourcePeriodNs_
            ? (7 * sourcePeriodNs_ + sourceIntervalNs) / 8
            : sourceIntervalNs;
    }

    void updateDisplay(uint64_t period,uint64_t phase){
        if(period>=4000000&&period<=100000000)displayPeriodNs_=period;
        displayPhaseNs_=phase;
    }
    void observePipeline(uint64_t completionAge,bool missed){
        const uint64_t sample=std::clamp<uint64_t>(completionAge,displayPeriodNs_,250000000);
        if(sample>gpuBudgetNs_)gpuBudgetNs_=sample;
        else if(!missed)gpuBudgetNs_-=std::min(gpuBudgetNs_-sample,std::max<uint64_t>(1,(gpuBudgetNs_-sample)/16));
        if(missed)gpuBudgetNs_=std::min<uint64_t>(250000000,gpuBudgetNs_+displayPeriodNs_);
    }
    uint64_t playbackDelay()const{return std::max(sourcePeriodNs_,pairIntervalNs_)+std::max(gpuBudgetNs_,displayPeriodNs_)+2*displayPeriodNs_;}
    uint64_t align(uint64_t time)const{return frameGenAlignDisplay(time,displayPeriodNs_,displayPhaseNs_);}
    // Keep a consistent playback delay across jittery source intervals. Round to
    // display slots so a 30 FPS source at x2 keeps its 16.7 ms output spacing.
    uint64_t deadline(uint64_t sourceTimeNs) const {
        const uint64_t time = sourceTimeNs + sourcePeriodNs_ + displayPeriodNs_;
        if (!displayPeriodNs_) return time;
        return ((time + displayPeriodNs_ / 2) / displayPeriodNs_) * displayPeriodNs_;
    }

    uint64_t predictionDeadlineAt(uint64_t base,uint64_t offset) const {
        const uint64_t time=base+offset;
        return align(time);
    }
    uint64_t predictionDeadline(uint64_t capture,uint64_t now) const {
        const uint64_t time=std::max(capture,now)+std::max<uint64_t>(displayPeriodNs_,1000000);
        return predictionDeadlineAt(time,0);
    }
    int outputCount(int multiplier) const {
        if(!displayPeriodNs_||!pairIntervalNs_)return std::max(1,multiplier);
        return std::clamp(int(std::lround(double(pairIntervalNs_)/displayPeriodNs_)),1,std::max(1,multiplier));
    }
    struct PairPlan { uint64_t first=0, step=0; int count=1; };
    // Use a fixed estimated display-slot spacing, not the instantaneous capture
    // jitter. Re-anchor a late pair rather than trying to submit a catch-up burst.
    PairPlan planInterpolation(uint64_t now, int count) {
        count=std::clamp(count,1,16);
        const uint64_t refresh=displayPeriodNs_?displayPeriodNs_:8333333;
        const uint64_t raw=sourcePeriodNs_?sourcePeriodNs_/uint64_t(count):refresh;
        const uint64_t step=std::max(refresh,((raw+refresh/2)/refresh)*refresh);
        const uint64_t earliest=now+2*refresh;
        uint64_t first=plannedEndpoint_?plannedEndpoint_+step:0;
        if(first<now+refresh || first>earliest+2*step)
            first=((earliest+refresh-1)/refresh)*refresh;
        first=std::max(first,lastSubmittedNs_+step);
        plannedEndpoint_=first+step*uint64_t(count-1);
        return {first,step,count};
    }
    // Use source-relative timestamps and a measured GPU budget. Quantize each
    // phase independently: 60 FPS on a 90 Hz panel needs alternating slots.
    PairPlan planPlayback(uint64_t capture,uint64_t now,int count){
        count=std::clamp(count,1,16);
        const uint64_t r=displayPeriodNs_?displayPeriodNs_:16666667;
        const uint64_t span=pairIntervalNs_?pairIntervalNs_:sourcePeriodNs_;
        const uint64_t step=std::max<uint64_t>(r,span/uint64_t(count));
        const uint64_t desired=capture+playbackDelay()-(span?span:step)+step;
        const uint64_t earliest=now+std::max(gpuBudgetNs_,r)+2*r;
        uint64_t first=std::max(desired,earliest);
        // Never replay or compress a backlog into a burst. Preserve fractional
        // slot spacing across pairs, and reanchor when the pipeline gets late.
        if(playbackEndpoint_){
            const auto next=playbackEndpoint_+step;
            if(next>=first-r && next<=first+r)first=next;
        }
        first=std::max(first,lastSubmittedNs_+r);
        playbackEndpoint_=first+step*uint64_t(count-1);
        return {first,step,count};
    }
    uint64_t phaseDeadline(const PairPlan& plan,unsigned index)const{return align(plan.first+plan.step*index);}
    bool canSubmit(uint64_t deadlineNs, uint64_t nowNs) const {
        return deadlineNs > nowNs && deadlineNs > lastSubmittedNs_;
    }

    void submitted(uint64_t deadlineNs) { lastSubmittedNs_ = deadlineNs; }
    void resetPresentation(){lastSubmittedNs_=0;plannedEndpoint_=0;playbackEndpoint_=0;}
    void resetCadence() { sourcePeriodNs_ = 0; pairIntervalNs_=0; resetPresentation(); }

private:
    uint64_t displayPeriodNs_;
    uint64_t sourcePeriodNs_ = 0, pairIntervalNs_=0, displayPhaseNs_=0, gpuBudgetNs_=0, playbackEndpoint_=0;
    uint64_t lastSubmittedNs_ = 0, plannedEndpoint_=0;
};

}
