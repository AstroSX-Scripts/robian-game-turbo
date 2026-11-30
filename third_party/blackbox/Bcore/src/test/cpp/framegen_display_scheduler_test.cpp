#include "../../main/cpp/MotionBlur/FrameGenerationTiming.h"
#include <cassert>
int main(){
 using virtual_blur::FrameGenerationTiming;
 constexpr uint64_t r=8333333, source=4*r, now=120*r;
 FrameGenerationTiming t(r);t.beginPair(source);
 auto p=t.planInterpolation(now,2);
 assert(p.step==2*r && p.count==2 && p.first>=now+2*r);
 t.submitted(p.first+p.step);
 auto next=t.planInterpolation(now+source+1000000,2);
 assert(next.first==p.first+2*p.step);
 t.submitted(next.first+next.step);
 auto late=t.planInterpolation(now+20*source,2);
 assert(late.first>=now+20*source+2*r);
 assert(late.first>next.first+next.step);
 FrameGenerationTiming x4(r);x4.beginPair(source);
 auto p4=x4.planInterpolation(now,4);
 assert(p4.count==4 && p4.step==r);
 FrameGenerationTiming unknown(0);unknown.beginPair(source);
 assert(unknown.planInterpolation(now,2).step>0);
}
