#pragma once
#include "FrameGenerationTiming.h"
namespace virtual_blur {
inline bool frameGenCanAdmit(uint64_t deadline,uint64_t now,uint64_t logical,uint64_t cursor){
    return deadline>now&&logical>cursor;
}
// Bound unfinished synthetic GPU work independently of compositor-owned
// buffers. Two normal x4 pairs (six phases) can overlap; a slow x16 source
// can still enqueue its complete fifteen-phase pair.
inline unsigned frameGenSyntheticFlightLimit(int multiplier){
    return unsigned(std::clamp(2*(std::clamp(multiplier,2,16)-1),6,15));
}
inline bool frameGenCanSubmitSynthetic(unsigned unfinished,int multiplier){
    return unfinished<frameGenSyntheticFlightLimit(multiplier);
}
// Native reservation is a TOTAL ownership target, not an additional
// number of empty slots. Count already-owned native buffers toward it.
// Keep two free slots for future native work and release jitter. Native
// endpoints themselves may consume reserved slots, including the last one.
inline bool frameGenCanAcquireOutput(unsigned free,unsigned nativeBusy,unsigned nativeTarget,bool synthetic){
    if(!synthetic)return free!=0;
    const unsigned deficit=nativeTarget>nativeBusy?nativeTarget-nativeBusy:0;
    return free>std::max(2u,deficit);
}
template<class Queue,class Drop>
void frameGenAdmitCapture(Queue& queue,size_t index,Drop drop){
    while(queue.size()>=frameGenPendingCaptures){const auto old=queue.front();queue.pop_front();drop(old);}
    queue.push_back(index);
}

// Physical slots and source-media time are distinct. Missing a GPU fence skips
// an output opportunity; it never moves the media clock or resets its cursor.
class FrameGenerationPresenter {
public:
    uint64_t slot(uint64_t now,uint64_t refresh,uint64_t phase){
        const auto lead=std::max<uint64_t>(2000000,refresh*3/4);
        const bool changed=period_&&((refresh>period_?refresh-period_:period_-refresh)>period_/100);
        if(!next_||changed||now>next_+refresh){
            next_=frameGenAlignDisplay(now+lead,refresh,phase);
            if(next_<=lastSlot_)next_=frameGenAlignDisplay(lastSlot_+refresh/2,refresh,phase);
        }
        period_=refresh;return next_;
    }
    bool due(uint64_t now)const{return now+std::max<uint64_t>(2000000,period_*3/4)>=next_;}
    uint64_t target(uint64_t delay)const{return next_>delay?next_-delay:0;}
    uint64_t cursor()const{return cursor_;}
    bool publish(uint64_t logical){
        if(logical<=cursor_||next_<=lastSlot_)return false;
        cursor_=logical;lastSlot_=next_;return true;
    }
    void finish(uint64_t phase){next_=frameGenAlignDisplay(next_+period_/2,period_,phase);}
private:
    uint64_t next_=0,lastSlot_=0,cursor_=0,period_=0;
};
}
