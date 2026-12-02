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
 // 15 -> 120 FPS: eight equally spaced outputs per source interval.
 constexpr uint64_t slow=8*r;
 assert(virtual_blur::frameGenOutputStep(slow,8,r)==r);
 assert(virtual_blur::frameGenOutputStep(66666667,8,r)==r);
 assert(virtual_blur::frameGenOutputStep(slow,4,r)==2*r);
 assert(virtual_blur::frameGenOutputStep(100000000,2,0)==50000000);
 assert(virtual_blur::frameGenOutputStep(r,8,r)==r);
 assert(virtual_blur::frameGenDirectOutputSlots>=10);
 FrameGenerationTiming x8(r);x8.beginPair(slow);
 assert(x8.outputCount(8)==8);
 auto p8=x8.planInterpolation(now,8);
 assert(p8.count==8 && p8.step==r);
 x8.submitted(p8.first+7*r);
 auto n8=x8.planInterpolation(now+slow,8);
 assert(n8.first==p8.first+8*r);
 // Five acquired spare images at 15 FPS must use exact sixths, not
 // rounded sixteenths. Verify every possible cached phase is unique.
 bool used[virtual_blur::frameGenPhaseCacheSize]{};
 for(unsigned count=1;count<=15;++count){
     for(unsigned i=1;i<=count;++i){
         auto index=virtual_blur::frameGenPhaseIndex(i,count);
         assert(index<virtual_blur::frameGenPhaseCacheSize && !used[index]);
         used[index]=true;
         assert(std::abs(virtual_blur::frameGenPhase(i,count)-double(i)/(count+1))<1e-7);
     }
 }
 for(bool v:used)assert(v);
 // 5 FPS x16 on a 120 Hz display: preserve the target timeline but bound
 // render-thread waiting to one third of the source interval.
 constexpr uint64_t sparse=200000000, start=1000000000;
 uint64_t prior=start;
 for(unsigned i=0;i<16;++i){
     const auto deadline=start+2*r+virtual_blur::frameGenOutputStep(sparse,16,r)*i;
     const auto wait=virtual_blur::frameGenBoundedPresentTime(deadline,r,start,sparse);
     assert(wait>=prior && wait<=start+sparse/3 && wait<=deadline);
     prior=wait;
 }
 assert(prior==start+sparse/3);
 assert(virtual_blur::frameGenBoundedPresentTime(start+2*r,r,start,sparse)==start);
 assert(virtual_blur::frameGenBoundedPresentTime(start+100*r,r,start,500000000)==start+80000000);
 assert(virtual_blur::frameGenBoundedPresentTime(start+100*r,0,start,sparse)==start);
 FrameGenerationTiming unknown(0);unknown.beginPair(source);
 assert(unknown.planInterpolation(now,2).step>0);
}
