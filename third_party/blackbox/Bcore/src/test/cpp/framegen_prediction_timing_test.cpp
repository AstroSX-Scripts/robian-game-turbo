#include "../../main/cpp/MotionBlur/FrameGenerationTiming.h"
#include <cassert>
int main(){
    using virtual_blur::FrameGenerationTiming;
    constexpr uint64_t refresh=8333333, delta=4*refresh, now=120*refresh;
    FrameGenerationTiming timing(refresh);
    timing.beginPair(delta);
    const auto real=timing.predictionDeadline(now,now);
    assert(real>now && real<=now+2*refresh);
    assert(timing.canSubmit(real,now));
    timing.submitted(real);
    for(unsigned phase=1;phase<4;++phase){
        const auto next=timing.predictionDeadlineAt(real,delta*phase/4);
        assert(next==real+phase*refresh);
        assert(timing.canSubmit(next,now));
        timing.submitted(next);
        assert(!timing.canSubmit(next,now));
    }
    assert(timing.predictionDeadlineAt(real,delta)>real+3*refresh);
    assert(!timing.canSubmit(real,now));
    FrameGenerationTiming unknown(0);
    assert(unknown.predictionDeadline(10,20)==1000020);
    assert(unknown.predictionDeadlineAt(100,33)==133);
}
