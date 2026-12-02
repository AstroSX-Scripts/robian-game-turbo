#include "../../main/cpp/MotionBlur/FrameGenerationScheduler.h"
#include <cassert>
#include <deque>
#include <vector>
#include <algorithm>
using namespace virtual_blur;
struct Output {FrameGenReadyFrame frame;uint64_t readyAt;};
// Fake hardware completion times; production clock/selection/admission are used.
void continuous(unsigned multiplier,bool stalls,uint64_t refresh){
    constexpr uint64_t source=33333333,start=1000000000;
    FrameGenerationTiming timing(refresh);timing.beginPair(source,source);
    assert(timing.playbackDelay()==160000000);
    FrameGenerationPresenter presenter;
    std::vector<Output> pending;unsigned captured=0,published=0,natives=0;
    uint64_t first=0,last=0,lastNative=0,maxGap=0;size_t maxPending=0;
    const unsigned count=unsigned(timing.outputCount(int(multiplier)));
    for(uint64_t now=start;now<start+120*source+timing.playbackDelay()+2*refresh;now+=500000){
        while(captured<120&&now>=start+captured*source){
            auto at=start+captured*source;
            pending.push_back({{at,false,true,true},at+1000000});
            if(captured){
                for(unsigned phase=1;phase<count;++phase){
                    auto logical=at-source+source*phase/count;
                    // Some old synthetic fences finish far after newer native
                    // frames. This must neither block the queue nor reset time.
                    auto gpu=at+(stalls&&captured%7==0?240000000:8000000);
                    pending.push_back({{logical,false,true,false},gpu});
                }
            }
            ++captured;
        }
        presenter.slot(now,refresh,0);
        if(!presenter.due(now))continue;
        std::vector<FrameGenReadyFrame> frames;
        for(auto& f:pending){f.frame.ready=now>=f.readyAt;frames.push_back(f.frame);}
        int best=frameGenSelectReady(frames.data(),frames.size(),presenter.cursor(),presenter.target(timing.playbackDelay()));
        if(best>=0){
            auto f=frames[size_t(best)];
            assert(presenter.publish(f.logical));assert(f.logical>last);
            if(last)maxGap=std::max(maxGap,f.logical-last);
            if(!first)first=f.logical;last=f.logical;++published;
            if(f.native){assert(f.logical>lastNative);lastNative=f.logical;++natives;}
            pending.erase(std::remove_if(pending.begin(),pending.end(),[&](const auto& x){return x.frame.logical<=presenter.cursor();}),pending.end());
        }
        maxPending=std::max(maxPending,pending.size());
        presenter.finish(0);
    }
    assert(natives>=118); // native baseline is never stuck behind an old fence
    assert(maxGap<=source+2);assert(maxPending<frameGenDirectOutputSlots);
    const double fps=(published-1)*1e9/(last-first);
    if(!stalls){const double expected=std::min(30.0*multiplier,1e9/refresh);assert(fps>expected*0.98&&fps<expected*1.02);}
    else assert(fps>=29.9);
    assert(timing.playbackDelay()==160000000);
}
int main(){
    static_assert(frameGenDirectCaptureSlots==8&&frameGenDirectOutputSlots==24);
    continuous(2,false,8333333);continuous(4,false,8333333);
    continuous(2,false,11111111);continuous(4,false,11111111);
    continuous(4,true,8333333);continuous(2,true,8333333);
    // Arbitrary worker backlog cannot change a frame's original deadline.
    FrameGenerationTiming t(8333333);t.beginPair(33333333,33333333);
    auto onTime=t.planPlayback(1000000000,1000000000,4);
    auto late=t.planPlayback(1000000000,9000000000,4);
    assert(onTime.first==late.first&&t.playbackDelay()==160000000);
    for(unsigned i=1;i<16;++i){t.beginPair(200000000,33333333);assert(t.playbackDelay()==160000000);}
    t.resetPresentation();assert(t.playbackDelay()==160000000);
    FrameGenerationTiming slow(8333333);slow.beginPair(200000000,200000000);
    assert(slow.playbackDelay()>=200000000&&slow.playbackDelay()<=320000000);
    auto p=slow.planPlayback(1000000000,1000000000,16);
    for(unsigned i=1;i<16;++i)assert(slow.phaseDeadline(p,i)>slow.phaseDeadline(p,i-1));
    // An explicit source-cadence change may select a new bounded profile;
    // a lone slow frame or a larger worker capture gap cannot do so.
    FrameGenerationTiming change(8333333);change.beginPair(33333333,33333333);
    change.beginPair(200000000,200000000);assert(change.playbackDelay()==160000000);
    change.beginPair(33333333,33333333);assert(change.playbackDelay()==160000000);
    for(unsigned i=0;i<3;++i)change.beginPair(200000000,200000000);
    assert(change.playbackDelay()==slow.playbackDelay());
    // Saturation discards only still-queued history, never an in-flight reader.
    std::deque<size_t> queue;std::vector<size_t> dropped;
    frameGenAdmitCapture(queue,0,[&](size_t x){dropped.push_back(x);});queue.pop_front(); // reader owns 0
    for(size_t i=1;i<1000;++i){frameGenAdmitCapture(queue,i,[&](size_t x){dropped.push_back(x);});assert(queue.size()<=frameGenPendingCaptures);}
    assert(queue.size()==frameGenPendingCaptures&&queue.front()==996&&queue.back()==999);
    // Capture admission can feed overlapping source pairs to the ordered GL
    // stream; it must not wait for a whole prior synthesis batch fence.
    assert(frameGenPendingCaptures==4&&frameGenRenderLeadNs==0);
    assert(frameGenNativeReserve(160000000,33333333,8333333)==6);
    // At 30 -> 120 with 160 ms latency, five native endpoints already
    // occupy the ring. The old free>6 rule rejected the last phase.
    assert(frameGenCanAcquireOutput(6,5,6,true));
    assert(frameGenCanAcquireOutput(3,5,6,true));
    assert(!frameGenCanAcquireOutput(2,5,6,true));
    // If no native endpoints are outstanding, preserve their whole reserve.
    assert(!frameGenCanAcquireOutput(6,0,6,true));
    assert(frameGenCanAcquireOutput(7,0,6,true));
    // Native work must actually be able to use the reserved slots.
    assert(frameGenCanAcquireOutput(1,5,6,false));
    assert(!frameGenCanAcquireOutput(0,5,6,false));
    // Fast source / large reserve: account for existing native ownership.
    assert(frameGenCanAcquireOutput(4,17,20,true));
    assert(!frameGenCanAcquireOutput(3,17,20,true));
    // Limit unfinished synthetic work, not completed frames held by the compositor.
    assert(frameGenSyntheticFlightLimit(2)==6);
    assert(frameGenSyntheticFlightLimit(4)==6);
    assert(frameGenSyntheticFlightLimit(8)==14);
    assert(frameGenSyntheticFlightLimit(16)==15);
    assert(frameGenCanSubmitSynthetic(5,4));
    assert(!frameGenCanSubmitSynthetic(6,4));
    assert(frameGenCanSubmitSynthetic(14,16));
    assert(!frameGenCanSubmitSynthetic(15,16));
    assert(frameGenCanAdmit(1160000000,1000000000,1050000000,1000000000));
    assert(!frameGenCanAdmit(1000000000,1000000000,1050000000,1000000000));
    assert(!frameGenCanAdmit(1160000000,1000000000,1000000000,1000000000));
    assert(std::find(dropped.begin(),dropped.end(),0)==dropped.end());
    // Explicit head-of-line and native/estimated tie cases.
    FrameGenReadyFrame f[]={{100,false,true,false},{110,true,true,false},{110,true,true,true},{120,true,true,false}};
    assert(frameGenSelectReady(f,4,90,110)==2);
    assert(frameGenSelectReady(f,4,110,120)==3);
    assert(frameGenSelectReady(f,4,120,130)==-1);
    // Physical cadence may change, but source time never rolls back.
    FrameGenerationPresenter clock;
    auto a=clock.slot(1000000000,8333333,0);assert(clock.publish(900000000));clock.finish(0);
    auto b=clock.slot(a+100000000,16666667,3000000);assert(b>a);assert(!clock.publish(800000000));
}
