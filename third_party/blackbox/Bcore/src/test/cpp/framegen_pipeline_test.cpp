#include "../../main/cpp/MotionBlur/FrameGenerationTiming.h"
#include <cassert>
using namespace virtual_blur;
int main(){
    static_assert(frameGenDirectCaptureSlots==8);
    static_assert(frameGenDirectOutputSlots==24);
    constexpr uint64_t r=11111111,phase=1234567,source=33333333;
    FrameGenerationTiming t(8333333);t.updateDisplay(r,phase);t.beginPair(source);
    // 30 native FPS x2 on 90 Hz needs 60 outputs, not a 45 FPS rounded step.
    uint64_t first=0,last=0;unsigned outputs=0;
    for(unsigned pair=0;pair<300;++pair){
        const uint64_t capture=1000000000+pair*source;
        const auto plan=t.planPlayback(capture,capture,2);
        for(unsigned i=0;i<2;++i){
            const auto at=t.phaseDeadline(plan,i);
            assert((at-phase)%r==0);
            assert(!last||at>last);
            if(!first)first=at;
            last=at;++outputs;t.submitted(at);
        }
    }
    const double fps=(outputs-1)*1e9/(last-first);
    assert(fps>59.8&&fps<60.2);
    // Fractional 5 FPS x16 phases must spread across the full 200 ms interval.
    FrameGenerationTiming slow(8333333);slow.beginPair(200000000);
    auto p=slow.planPlayback(1000000000,1000000000,16);
    auto a=slow.phaseDeadline(p,0),b=slow.phaseDeadline(p,15);
    assert(b-a>=180000000&&b-a<=200000000);
    for(unsigned i=1;i<16;++i)assert(slow.phaseDeadline(p,i)>slow.phaseDeadline(p,i-1));
    // Fast adaptation to a loaded GPU, slow recovery to avoid delay oscillation.
    const auto base=t.playbackDelay();t.observePipeline(80000000,true);
    assert(t.playbackDelay()>base+60000000);
    const auto loaded=t.playbackDelay();t.observePipeline(10000000,false);
    assert(t.playbackDelay()<loaded&&loaded-t.playbackDelay()<r);
    t.updateDisplay(16666667,7000000);auto changed=t.planPlayback(last+source,last+source,2);
    assert((t.phaseDeadline(changed,0)-7000000)%16666667==0);
    // Reanchoring discards retired presentation deadlines, preserving the
    // measured GPU budget and source history used for subsequent playback.
    const auto delay=t.playbackDelay();t.submitted(last+5000000000ULL);t.resetPresentation();
    auto reset=t.planPlayback(last+source,last+source,2);
    assert(t.playbackDelay()==delay&&reset.first<last+1000000000ULL);
    // A missed capture must not compress 66 ms of camera motion into a
    // smoothed 37 ms interval. Keep phases on the actual observed span.
    FrameGenerationTiming skipped(8333333);skipped.beginPair(33333333);skipped.beginPair(66666666);
    assert(skipped.outputCount(8)==8);
    auto gap=skipped.planPlayback(1000000000,1000000000,8);
    assert(gap.step>=8333333&&gap.step<=8333334);
    // GPU work may be queued without completion. Never let it block native visibility.
    FrameGenPresentState f;f.now=1000000000;f.deadline=f.now-2*r;f.refresh=r;
    assert(frameGenPresentationDecision(f).action==FrameGenPresentAction::RevealNative);
    f.visible=false;f.resumeFloor=100;f.logical=90;f.gpuReady=true;
    assert(frameGenPresentationDecision(f).action==FrameGenPresentAction::Retire);
    f.synthetic=false;f.logical=110;
    auto resume=frameGenPresentationDecision(f);
    assert(resume.action==FrameGenPresentAction::Wait&&resume.retimed);
    // Once retimed, poll toward that fixed deadline rather than chasing vsync forever.
    f.deadline=resume.deadline;f.now=resume.deadline-r/2;
    assert(frameGenPresentationDecision(f).action==FrameGenPresentAction::Publish);
    f.current=false;assert(frameGenPresentationDecision(f).action==FrameGenPresentAction::Retire);
    f.current=true;f.expired=true;assert(frameGenPresentationDecision(f).action==FrameGenPresentAction::Retire);
    assert(frameGenLayerStale(2000000000,1800000000,source,r));
    assert(!frameGenLayerStale(2000000000,1990000000,source,r));
    // A logical native endpoint is not publishable while its GPU fence is pending.
    f.expired=false;f.visible=true;f.gpuReady=false;f.deadline=f.now+r;f.lateReported=false;
    assert(frameGenPresentationDecision(f).action==FrameGenPresentAction::Wait);
}
