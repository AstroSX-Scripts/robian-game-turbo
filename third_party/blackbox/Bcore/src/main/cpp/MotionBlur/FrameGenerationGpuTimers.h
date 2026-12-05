#pragma once
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <android/log.h>
#include <array>
#include <algorithm>
#include <cstring>
#include <time.h>
#include <sys/system_properties.h>

namespace virtual_blur {
// Context-local bounded queries. Never retrieve a result until AVAILABLE;
// disjoint samples are discarded. Missing extensions and saturation skip probes.
class FrameGenerationGpuTimers {
public:
    enum Stage { HistoryCopy, Flow, Isolated, Recovery, Resolve, OutputCopy, NativeCopy, Coarse, Fine, Propagate, GlobalMotion, Count };
    explicit FrameGenerationGpuTimers(bool force=false):force_(force){}
    void begin(Stage stage){
        if(!enabled())return;init();poll();if(!supported_||active_>=0)return;
        for(size_t i=0;i<queries_.size();++i){auto& q=queries_[i];if(q.pending)continue;
            if(!q.id)gen_(1,&q.id);
            if(!q.id)return;
            q.stage=stage;active_=int(i);begin_(GL_TIME_ELAPSED_EXT,q.id);return;
        }
        ++skipped_;
    }
    void end(){if(active_<0)return;end_(GL_TIME_ELAPSED_EXT);queries_[size_t(active_)].pending=true;active_=-1;}
    void poll(){
        if(!supported_||active_>=0)return;
        GLint disjoint=0;glGetIntegerv(GL_GPU_DISJOINT_EXT,&disjoint);
        if(disjoint)for(auto& q:queries_)if(q.pending)q.invalid=true;
        for(auto& q:queries_)if(q.pending){
            GLuint available=0;get_(q.id,GL_QUERY_RESULT_AVAILABLE_EXT,&available);if(!available)continue;
            if(!q.invalid){GLuint64 time=0;get64_(q.id,GL_QUERY_RESULT_EXT,&time);sum_[q.stage]+=time;max_[q.stage]=std::max(max_[q.stage],time);++count_[q.stage];}
            q.pending=q.invalid=false;
        }
        timespec now{};clock_gettime(CLOCK_MONOTONIC,&now);
        if(now.tv_sec==reported_)return;reported_=now.tv_sec;
        const char* names[]={"historyCopy","flow","isolated","recovery","resolve","outputCopy","nativeCopy","coarse","fine","propagate","globalMotion"};
        for(unsigned i=0;i<Count;++i)if(count_[i]){
            __android_log_print(ANDROID_LOG_INFO,"VirtualFrameGenGpu","context=%p stage=%s samples=%u avgMs=%.3f maxMs=%.3f probeSkipped=%u",eglGetCurrentContext(),names[i],count_[i],sum_[i]/(1e6*count_[i]),max_[i]/1e6,skipped_);
            sum_[i]=max_[i]=0;count_[i]=0;
        }
    }
    void release(){if(active_>=0)end();if(supported_)for(auto& q:queries_)if(q.id)del_(1,&q.id);queries_={};}
private:
    struct Query{GLuint id=0;Stage stage=Flow;bool pending=false,invalid=false;};
    std::array<Query,64> queries_{};std::array<GLuint64,Count> sum_{},max_{};std::array<unsigned,Count> count_{};
    bool force_=false,enabled_=false;long checked_=-1;
    bool enabled(){
        if(force_)return true;timespec now{};clock_gettime(CLOCK_MONOTONIC,&now);
        if(now.tv_sec!=checked_){checked_=now.tv_sec;char value[PROP_VALUE_MAX]{};__system_property_get("debug.rgt.fg.gpu_timing",value);enabled_=value[0]=='1';}
        return enabled_;
    }
    int active_=-1;bool initialized_=false,supported_=false;long reported_=0;unsigned skipped_=0;
    PFNGLGENQUERIESEXTPROC gen_=nullptr;PFNGLDELETEQUERIESEXTPROC del_=nullptr;
    PFNGLBEGINQUERYEXTPROC begin_=nullptr;PFNGLENDQUERYEXTPROC end_=nullptr;
    PFNGLGETQUERYOBJECTUIVEXTPROC get_=nullptr;PFNGLGETQUERYOBJECTUI64VEXTPROC get64_=nullptr;
    void init(){
        if(initialized_)return;initialized_=true;
        auto ext=reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
        if(!ext||!strstr(ext,"GL_EXT_disjoint_timer_query"))return;
        gen_=reinterpret_cast<decltype(gen_)>(eglGetProcAddress("glGenQueriesEXT"));
        del_=reinterpret_cast<decltype(del_)>(eglGetProcAddress("glDeleteQueriesEXT"));
        begin_=reinterpret_cast<decltype(begin_)>(eglGetProcAddress("glBeginQueryEXT"));
        end_=reinterpret_cast<decltype(end_)>(eglGetProcAddress("glEndQueryEXT"));
        get_=reinterpret_cast<decltype(get_)>(eglGetProcAddress("glGetQueryObjectuivEXT"));
        get64_=reinterpret_cast<decltype(get64_)>(eglGetProcAddress("glGetQueryObjectui64vEXT"));
        supported_=gen_&&del_&&begin_&&end_&&get_&&get64_;
    }
};
}
