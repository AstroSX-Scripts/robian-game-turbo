#include "gles.h"
#include "../lsfg/gles/state.h"
#include "../settings.h"
#include "../hooks.h"
#include "../log.h"
#include <algorithm>
#include <mutex>

namespace rtx::display {
namespace {
PFNEGLGETNEXTFRAMEIDANDROIDPROC nextId = nullptr;
PFNEGLGETFRAMETIMESTAMPSANDROIDPROC timestamps = nullptr;
PFNEGLGETFRAMETIMESTAMPSUPPORTEDANDROIDPROC supported = nullptr;
PFNEGLGETCOMPOSITORTIMINGANDROIDPROC compositor = nullptr;
PFNEGLGETCOMPOSITORTIMINGSUPPORTEDANDROIDPROC compositorSupported = nullptr;
decltype(&eglSurfaceAttrib) attribute = nullptr;
void initializeTracker(lsfg::gles::State &s) {
    auto &t=s.gpu.frame.display; if (t.initialized) return;
    t.initialized=true; identify(t,"EGL",uint64_t(uintptr_t(s.surface)));
    static std::once_flag once;
    std::call_once(once, [] {
        auto proc=reinterpret_cast<decltype(&eglGetProcAddress)>(findOriginalSymbol("libEGL.so","eglGetProcAddress"));
        auto resolve=[&](const char *name) { void *value=findOriginalSymbol("libEGL.so",name); return value || !proc ? value : reinterpret_cast<void *>(proc(name)); };
        nextId=reinterpret_cast<decltype(nextId)>(resolve("eglGetNextFrameIdANDROID"));
        timestamps=reinterpret_cast<decltype(timestamps)>(resolve("eglGetFrameTimestampsANDROID"));
        supported=reinterpret_cast<decltype(supported)>(resolve("eglGetFrameTimestampSupportedANDROID"));
        compositor=reinterpret_cast<decltype(compositor)>(resolve("eglGetCompositorTimingANDROID"));
        compositorSupported=reinterpret_cast<decltype(compositorSupported)>(resolve("eglGetCompositorTimingSupportedANDROID"));
        attribute=reinterpret_cast<decltype(attribute)>(resolve("eglSurfaceAttrib"));
    });
    auto &a=lsfg::gles::api();
    const char *extensions=a.EglQueryString(s.display,EGL_EXTENSIONS);
    bool advertised=lsfg::gles::extension(extensions,"EGL_ANDROID_get_frame_timestamps");
    bool physical=false, latch=false;
    if (advertised && nextId && timestamps && supported && attribute) {
        physical=supported(s.display,s.surface,EGL_DISPLAY_PRESENT_TIME_ANDROID)==EGL_TRUE;
        a.EglGetError();
        if (!physical) {
            latch=supported(s.display,s.surface,EGL_COMPOSITION_LATCH_TIME_ANDROID)==EGL_TRUE;
            a.EglGetError();
        }
        if (physical || latch) t.supported=attribute(s.display,s.surface,EGL_TIMESTAMPS_ANDROID,EGL_TRUE)==EGL_TRUE;
        t.feedbackIsLatch=t.supported && !physical;
    }
    EGLint error=a.EglGetError();
    if (advertised && compositor && compositorSupported && compositorSupported(s.display,s.surface,EGL_COMPOSITE_INTERVAL_ANDROID)==EGL_TRUE) {
        EGLint name=EGL_COMPOSITE_INTERVAL_ANDROID; EGLnsecsANDROID value=0;
        if (compositor(s.display,s.surface,1,&name,&value)==EGL_TRUE && value>0 && value<=250000000) t.refresh=uint64_t(value);
        a.EglGetError();
    }
    RTX_INFO("[NullFG.Display] api=EGL surface=0x%llx extension=%d functions=%d displayPresentSupported=%d compositionLatchSupported=%d collectionEnabled=%d refreshMs=%.3f setupError=0x%x; composition latch does not confirm physical display",
        static_cast<unsigned long long>(t.surface),int(advertised),int(nextId && timestamps && supported && attribute),int(physical),int(latch),int(t.supported),double(t.refresh)/1e6,error);
}
}
void pollGles(lsfg::gles::State &s) {
    auto &t=s.gpu.frame.display; uint64_t now=fg::nowNs();
    if (now-t.lastPoll<2000000ull) return;
    t.lastPoll=now;
    if (t.supported) {
        size_t count=std::min(t.pending.size(),size_t(16));
        for (size_t i=0;i<count;++i) {
            Frame frame=t.pending.front(); t.pending.pop_front();
            EGLint name=t.feedbackIsLatch ? EGL_COMPOSITION_LATCH_TIME_ANDROID : EGL_DISPLAY_PRESENT_TIME_ANDROID;
            EGLnsecsANDROID value=EGL_TIMESTAMP_PENDING_ANDROID;
            if (timestamps(s.display,s.surface,frame.id,1,&name,&value)!=EGL_TRUE) {
                EGLint error=lsfg::gles::api().EglGetError();
                RTX_WARN("[NullFG.Feedback] api=EGL surface=0x%llx id=%llu queryError=0x%x; outcome unknown",static_cast<unsigned long long>(t.surface),static_cast<unsigned long long>(frame.id),error);
                resolved(t,frame,Outcome::Unknown,0,"timestamp_query_failed");
            } else if (value>0) resolved(t,frame,t.feedbackIsLatch ? Outcome::Latched : Outcome::Presented,uint64_t(value),t.feedbackIsLatch ? "composition_latch_timestamp" : "display_present_timestamp");
            else if (value==EGL_TIMESTAMP_INVALID_ANDROID) resolved(t,frame,t.feedbackIsLatch ? Outcome::NotLatched : Outcome::NotDisplayed,0,t.feedbackIsLatch ? "composition_latch_did_not_occur" : "display_event_did_not_occur");
            else t.pending.push_back(frame);
        }
    }
    expire(t); report(t);
}
EGLBoolean swapGles(lsfg::gles::State &s, decltype(&eglSwapBuffers) original, Kind kind) {
    paceOutputCeiling(s.gpu.frame.display);
    if (!settings().nullFg) return original(s.display,s.surface);
    initializeTracker(s); pollGles(s);
    auto &t=s.gpu.frame.display;
    traceSpacing(t,kind);
    EGLuint64KHR id=0;
    bool identified=t.supported;
    if (identified && nextId(s.display,s.surface,&id)!=EGL_TRUE) {
        RTX_WARN("[NullFG.Feedback] api=EGL surface=0x%llx nextFrameId failed error=0x%x",static_cast<unsigned long long>(t.surface),lsfg::gles::api().EglGetError()); id=0;
        identified=false;
    }
    Frame f=begin(t,kind,id,identified);
    EGLBoolean result=original(s.display,s.surface);
    submitted(t,f,result==EGL_TRUE,int(result));
    if (result==EGL_TRUE) pollGles(s);
    return result;
}
}
