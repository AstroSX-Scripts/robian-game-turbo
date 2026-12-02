#pragma once
#include <android/choreographer.h>
#include <android/looper.h>
#include <atomic>
#include <dlfcn.h>
#include <thread>
#include <cstdint>
#include <algorithm>

namespace virtual_blur {
// Own the looper and every callback on one thread. No callbacks outlive join().
// Newer APIs are optional dlsym lookups so API 29 driver fallbacks still work.
class FrameGenerationDisplayClock {
public:
    explicit FrameGenerationDisplayClock(uint64_t initial):period_(initial?initial:16666667){}
    ~FrameGenerationDisplayClock(){stop();}
    void start(){thread_=std::thread([this]{run();});}
    void stop(){stopping_=true;if(thread_.joinable())thread_.join();}
    uint64_t period()const{return period_.load();}
    uint64_t phase()const{return phase_.load();}
    int source()const{return source_.load();} // 0 fallback, 1 vsync, 2 frame timeline
private:
    std::atomic<bool> stopping_{false};
    std::atomic<uint64_t> period_,phase_{0};
    std::atomic<int> source_{0};
    std::thread thread_;AChoreographer* choreographer_=nullptr;
    using PostFrame=void(*)(AChoreographer*,void(*)(int64_t,void*),void*);
    PostFrame postFrame_=nullptr;
    using PostVsync=void(*)(AChoreographer*,void(*)(const AChoreographerFrameCallbackData*,void*),void*);
    PostVsync postVsync_=nullptr;
    int64_t(*frameTime_)(const AChoreographerFrameCallbackData*)=nullptr;
    size_t(*preferred_)(const AChoreographerFrameCallbackData*)=nullptr;
    int64_t(*expected_)(const AChoreographerFrameCallbackData*,size_t)=nullptr;
    uint64_t lastTick_=0,candidateDelta_=0;unsigned candidateCount_=0;bool hasRefreshCallback_=false;
    void tick(uint64_t time,uint64_t phase,int source){
        if(!hasRefreshCallback_&&lastTick_&&time>lastTick_){
            const auto delta=time-lastTick_;
            // Do not mistake a missed callback for a slower panel.
            if(delta>=4000000&&delta<=100000000){
                const uint64_t tolerance=std::max<uint64_t>(100000,delta/20);
                const uint64_t difference=delta>candidateDelta_?delta-candidateDelta_:candidateDelta_-delta;
                if(difference<tolerance)++candidateCount_;
                else{candidateDelta_=delta;candidateCount_=1;}
                // Eight consecutive intervals distinguish a rate change from
                // an isolated missed callback on pre-refresh-callback devices.
                if(candidateCount_>=8)period_=delta;
            }
        }
        lastTick_=time;phase_=phase;source_=source;
    }
    static void refresh(int64_t period,void* data){
        if(period>=4000000&&period<=100000000)static_cast<FrameGenerationDisplayClock*>(data)->period_=uint64_t(period);
    }
    static void frame(int64_t time,void* data){
        auto& self=*static_cast<FrameGenerationDisplayClock*>(data);
        self.tick(uint64_t(time),uint64_t(time),1);
        if(!self.stopping_)self.postFrame_(self.choreographer_,frame,data);
    }
    static void vsync(const AChoreographerFrameCallbackData* frame,void* data){
        auto& self=*static_cast<FrameGenerationDisplayClock*>(data);
        self.tick(uint64_t(self.frameTime_(frame)),uint64_t(self.expected_(frame,self.preferred_(frame))),2);
        if(!self.stopping_)self.postVsync_(self.choreographer_,vsync,data);
    }
    void run(){
        auto* lib=dlopen("libandroid.so",RTLD_NOW|RTLD_LOCAL);if(!lib)return;
        auto get=reinterpret_cast<decltype(&AChoreographer_getInstance)>(dlsym(lib,"AChoreographer_getInstance"));
        postFrame_=reinterpret_cast<decltype(postFrame_)>(dlsym(lib,"AChoreographer_postFrameCallback64"));
        postVsync_=reinterpret_cast<decltype(postVsync_)>(dlsym(lib,"AChoreographer_postVsyncCallback"));
        frameTime_=reinterpret_cast<decltype(frameTime_)>(dlsym(lib,"AChoreographerFrameCallbackData_getFrameTimeNanos"));
        preferred_=reinterpret_cast<decltype(preferred_)>(dlsym(lib,"AChoreographerFrameCallbackData_getPreferredFrameTimelineIndex"));
        expected_=reinterpret_cast<decltype(expected_)>(dlsym(lib,"AChoreographerFrameCallbackData_getFrameTimelineExpectedPresentationTimeNanos"));
        using Refresh=void(*)(AChoreographer*,void(*)(int64_t,void*),void*);
        auto reg=reinterpret_cast<Refresh>(dlsym(lib,"AChoreographer_registerRefreshRateCallback"));
        auto unreg=reinterpret_cast<Refresh>(dlsym(lib,"AChoreographer_unregisterRefreshRateCallback"));
        if(!get||(!postFrame_&&!(postVsync_&&frameTime_&&preferred_&&expected_))){dlclose(lib);return;}
        ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);choreographer_=get();
        if(!choreographer_){dlclose(lib);return;}
        hasRefreshCallback_=reg&&unreg;
        if(hasRefreshCallback_)reg(choreographer_,refresh,this);
        if(postVsync_&&frameTime_&&preferred_&&expected_)postVsync_(choreographer_,vsync,this);
        else postFrame_(choreographer_,frame,this);
        while(!stopping_)ALooper_pollOnce(20,nullptr,nullptr,nullptr);
        if(hasRefreshCallback_)unreg(choreographer_,refresh,this);
        // Choreographer belongs to this exiting looper; queued callbacks cannot
        // execute after the thread exits. libandroid also has the normal app link.
        dlclose(lib);
    }
};
}
