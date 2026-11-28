#include "MotionBlur.h"
#include "FrameGenerationShaders.h"
#include "shaders.h"
#include "../Utils/VirtualScreen.h"
#include <GLES3/gl3.h>
#include <jni.h>
#include <android/log.h>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <time.h>

namespace virtual_blur {
namespace {
std::atomic<bool> active{false};
std::atomic<unsigned> generation{0};
std::mutex configMutex;
Settings config;
uint64_t nowNs() { timespec t{}; clock_gettime(CLOCK_MONOTONIC,&t); return uint64_t(t.tv_sec)*1000000000+t.tv_nsec; }
// State ownership and unclipped passes follow skia-motion-blur's gl_state.c.
constexpr GLenum flags[] = {GL_BLEND,GL_SCISSOR_TEST,GL_DEPTH_TEST,GL_STENCIL_TEST,GL_CULL_FACE,
    GL_DITHER,GL_RASTERIZER_DISCARD,GL_SAMPLE_COVERAGE,GL_SAMPLE_ALPHA_TO_COVERAGE};
struct Saved {
    GLint draw,read,viewport[4],program,vao,activeTexture,unpack;
    GLint textures[5],samplers[5]; GLboolean mask[4],bits[9];
    Saved() {
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&draw); glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&read);
        glGetIntegerv(GL_VIEWPORT,viewport); glGetIntegerv(GL_CURRENT_PROGRAM,&program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao); glGetIntegerv(GL_ACTIVE_TEXTURE,&activeTexture);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&unpack); glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);
        glGetBooleanv(GL_COLOR_WRITEMASK,mask);
        for(int i=0;i<9;++i) { bits[i]=glIsEnabled(flags[i]); glDisable(flags[i]); }
        for(int i=0;i<5;++i) {
            glActiveTexture(GL_TEXTURE0+i); glGetIntegerv(GL_TEXTURE_BINDING_2D,&textures[i]);
            glGetIntegerv(GL_SAMPLER_BINDING,&samplers[i]); glBindSampler(i,0);
        }
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    }
    ~Saved() {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,draw); glBindFramebuffer(GL_READ_FRAMEBUFFER,read);
        glViewport(viewport[0],viewport[1],viewport[2],viewport[3]); glUseProgram(program); glBindVertexArray(vao);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER,unpack); glColorMask(mask[0],mask[1],mask[2],mask[3]);
        for(int i=0;i<9;++i) { if(bits[i])glEnable(flags[i]);else glDisable(flags[i]); }
        for(int i=0;i<5;++i) { glActiveTexture(GL_TEXTURE0+i); glBindTexture(GL_TEXTURE_2D,textures[i]); glBindSampler(i,samplers[i]); }
        glActiveTexture(activeTexture);
    }
};
struct State {
    EGLContext context; int width,height,historyWidth,historyHeight;
    Settings options;
    GLuint frames[2]{},raw=0,flow=0,guide=0,fbo=0,vao=0,programs[3]{};
    unsigned write=0,version=0; uint64_t last=0; bool history=false,failed=false,announced=false;
    State(EGLContext c,int w,int h,Settings settings):context(c),width(w),height(h),
        historyWidth((w+settings.scale-1)/settings.scale),historyHeight((h+settings.scale-1)/settings.scale),options(settings){}
    void release() {
        glDeleteTextures(2,frames); glDeleteTextures(1,&flow); glDeleteTextures(1,&guide);
        glDeleteTextures(1,&raw);
        glDeleteFramebuffers(1,&fbo); glDeleteVertexArrays(1,&vao);
        for(auto p:programs)if(p)glDeleteProgram(p);
    }
};
using Key=std::pair<EGLContext,EGLSurface>;
std::mutex registry;
std::map<Key,std::unique_ptr<State>> states;
std::multimap<EGLContext,std::unique_ptr<State>> retired;
GLuint shader(GLenum kind,const char* source) {
    GLuint s=glCreateShader(kind); glShaderSource(s,1,&source,nullptr); glCompileShader(s);
    GLint okay=0; glGetShaderiv(s,GL_COMPILE_STATUS,&okay);
    if(!okay) { char error[512]{};glGetShaderInfoLog(s,sizeof(error),nullptr,error);
        __android_log_print(ANDROID_LOG_WARN,"VirtualMotionBlur","Shader: %s",error); glDeleteShader(s);return 0; }
    return s;
}
GLuint program(const char* fragment) {
    const char* vertex="#version 300 es\nprecision highp float;out vec2 uv;void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);uv=p;gl_Position=vec4(p*2.0-1.0,0,1);}";
    GLuint v=shader(GL_VERTEX_SHADER,vertex),f=shader(GL_FRAGMENT_SHADER,fragment);
    if(!v||!f) { if(v)glDeleteShader(v);if(f)glDeleteShader(f);return 0; }
    GLuint p=glCreateProgram();glAttachShader(p,v);glAttachShader(p,f);glLinkProgram(p);glDeleteShader(v);glDeleteShader(f);
    GLint okay=0;glGetProgramiv(p,GL_LINK_STATUS,&okay);
    if(!okay) { glDeleteProgram(p);return 0; }
    glUseProgram(p);
    const char* names[]={"previousFrame","currentFrame","flowFrame","guideFrame","currentHistoryFrame"};
    for(int i=0;i<5;++i)glUniform1i(glGetUniformLocation(p,names[i]),i);
    return p;
}
bool target(State& s,GLuint texture) {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,s.fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,texture,0);
    return glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
}
bool texture(State& s,GLuint& out,int w,int h) {
    glGenTextures(1,&out);glBindTexture(GL_TEXTURE_2D,out);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    return target(s,out);
}
bool initialize(State& s) {
    uint64_t pixels=uint64_t(s.historyWidth)*s.historyHeight;
    uint64_t memory=pixels*8+uint64_t((s.historyWidth+15)/16)*((s.historyHeight+15)/16)*4+4;
    if(s.options.scale>1)memory+=uint64_t(s.width)*s.height*4;
    if(memory>uint64_t(s.options.memoryMb)*1024*1024)return false;
    glActiveTexture(GL_TEXTURE0);glGenFramebuffers(1,&s.fbo);glGenVertexArrays(1,&s.vao);
    if(!texture(s,s.frames[0],s.historyWidth,s.historyHeight)||!texture(s,s.frames[1],s.historyWidth,s.historyHeight)||
       !texture(s,s.flow,(s.historyWidth+15)/16,(s.historyHeight+15)/16)||!texture(s,s.guide,1,1)||
       (s.options.scale>1&&!texture(s,s.raw,s.width,s.height)))return false;
    const char* sources[]={guideFragment,motionFragment,resolveFragment};
    for(int i=0;i<3;++i) { s.programs[i]=program(sources[i]);if(!s.programs[i])return false; }
    return true;
}
void use(State& s,int stage,int w,int h,float strength) {
    GLuint p=s.programs[stage];glUseProgram(p);glViewport(0,0,w,h);
    glUniform2f(glGetUniformLocation(p,"mbExtent"),stage==2?s.width:s.historyWidth,stage==2?s.height:s.historyHeight);
    glUniform2f(glGetUniformLocation(p,"mbFlowScale"),float(s.width)/s.historyWidth,float(s.height)/s.historyHeight);
    glUniform1f(glGetUniformLocation(p,"mbDebug"),s.options.debug?1.f:0.f);
    glUniform1f(glGetUniformLocation(p,"mbStrength"),strength);glDrawArrays(GL_TRIANGLES,0,3);
}
}
Settings settings(){std::lock_guard<std::mutex> lock(configMutex);return config;}
bool enabled(){return active.load()&&settings().strength>0;}
unsigned configGeneration(){return generation.load();}
void configure(bool value){active=value;++generation;}
void configureSettings(const Settings& value){{std::lock_guard<std::mutex> lock(configMutex);config=value;}++generation;}
void drawGles(EGLDisplay display,EGLSurface surface) {
    if(!enabled())return;
    EGLContext context=eglGetCurrentContext();EGLint major=0,w=0,h=0;
    if(context==EGL_NO_CONTEXT||!eglQueryContext(display,context,EGL_CONTEXT_CLIENT_VERSION,&major)||major<3)return;
    if(!eglQuerySurface(display,surface,EGL_WIDTH,&w)||!eglQuerySurface(display,surface,EGL_HEIGHT,&h)||w<=0||h<=0||uint64_t(w)*h>8388608)return;
    GLint query=0;glGetQueryiv(GL_ANY_SAMPLES_PASSED,GL_CURRENT_QUERY,&query);if(query)return;
    glGetQueryiv(GL_ANY_SAMPLES_PASSED_CONSERVATIVE,GL_CURRENT_QUERY,&query);if(query)return;
    GLboolean feedback=GL_FALSE;glGetBooleanv(GL_TRANSFORM_FEEDBACK_ACTIVE,&feedback);if(feedback)return;
    std::lock_guard<std::mutex> lock(registry);
    auto pending=retired.equal_range(context);for(auto it=pending.first;it!=pending.second;++it)it->second->release();retired.erase(pending.first,pending.second);
    Saved saved;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    GLint bits=0;glGetIntegerv(GL_RED_BITS,&bits);if(bits>8)return;
    auto options=settings();
    auto& pointer=states[{context,surface}];
    if(pointer&&(pointer->width!=w||pointer->height!=h||pointer->options.scale!=options.scale||pointer->options.memoryMb!=options.memoryMb)){pointer->release();pointer.reset();}
    if(!pointer){pointer=std::make_unique<State>(context,w,h,options);pointer->failed=!initialize(*pointer);}
    State& s=*pointer;if(s.failed)return;
    s.options=options;
    uint64_t now=nowNs(),delta=now-s.last;
    bool valid=s.history&&s.version==generation.load()&&delta>0&&delta<=uint64_t(options.timeoutMs)*1000000;
    s.last=now;s.version=generation.load();
    glBindFramebuffer(GL_READ_FRAMEBUFFER,0);GLint readBuffer=0;glGetIntegerv(GL_READ_BUFFER,&readBuffer);glReadBuffer(GL_BACK);
    if(s.raw){if(!target(s,s.raw)){s.failed=true;glReadBuffer(readBuffer);return;}
        glBlitFramebuffer(0,0,w,h,0,0,w,h,GL_COLOR_BUFFER_BIT,GL_NEAREST);}
    if(!target(s,s.frames[s.write])){s.failed=true;glReadBuffer(readBuffer);return;}
    // Retain the raw image; a processed output never becomes the next history frame.
    glBlitFramebuffer(0,0,w,h,0,0,s.historyWidth,s.historyHeight,GL_COLOR_BUFFER_BIT,s.raw?GL_LINEAR:GL_NEAREST);glReadBuffer(readBuffer);
    if(valid){
        GLuint textures[]={s.frames[1-s.write],s.frames[s.write],s.flow,s.guide,s.frames[s.write]};
        for(int i=0;i<5;++i){glActiveTexture(GL_TEXTURE0+i);glBindTexture(GL_TEXTURE_2D,textures[i]);}
        glBindVertexArray(s.vao);
        float strength=options.strength*std::clamp(options.exposureMs*1000000.f/float(delta),0.1f,2.f);
        if(!target(s,s.guide)){s.failed=true;return;}use(s,0,1,1,strength);
        if(!target(s,s.flow)){s.failed=true;return;}use(s,1,(s.historyWidth+15)/16,(s.historyHeight+15)/16,strength);
        if(s.raw){glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,s.raw);}
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);use(s,2,w,h,strength);
        if(!s.announced&&options.log){s.announced=true;__android_log_print(ANDROID_LOG_INFO,"VirtualMotionBlur","OpenGL active %dx%d strength=%.2f exposure=%.2f history=%dx%d",w,h,options.strength,options.exposureMs,s.historyWidth,s.historyHeight);}
    }
    s.write=1-s.write;s.history=true;
}
namespace {
std::atomic<int> frameGenLevel{0};
std::atomic<bool> frameGenBlending{true};
std::atomic<unsigned> frameGenGeneration{0};
struct FrameGenState {
    EGLContext context; int width,height,flowWidth,flowHeight; GLuint frames[2]{},flow[2]{},programs[3]{},vao=0,fbo=0;
    unsigned write=0,version=0; uint64_t last=0; bool history=false,failed=false,announced=false,flowReady=false;
    FrameGenState(EGLContext c,int w,int h):context(c),width(w),height(h),flowWidth((w+7)/8),flowHeight((h+7)/8){}
    void release(){glDeleteTextures(2,frames);glDeleteTextures(2,flow);for(auto p:programs)if(p)glDeleteProgram(p);if(vao)glDeleteVertexArrays(1,&vao);if(fbo)glDeleteFramebuffers(1,&fbo);}
};
std::map<Key,std::unique_ptr<FrameGenState>> frameGenStates;
std::multimap<EGLContext,std::unique_ptr<FrameGenState>> retiredFrameGen;
bool allocateFrameGenTexture(GLuint name,int w,int h){
    glBindTexture(GL_TEXTURE_2D,name);glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    return glGetError()==GL_NO_ERROR;
}
bool initializeFrameGen(FrameGenState& s){
    constexpr const char* fragment="#version 300 es\nprecision highp float;uniform sampler2D previousFrame,currentFrame;uniform float fgMix;in vec2 uv;out vec4 color;void main(){color=mix(texture(previousFrame,uv),texture(currentFrame,uv),fgMix);}";
    const char* sources[]={fragment,frameGenMotionFragment,frameGenResolveFragment};
    for(int i=0;i<3;++i){s.programs[i]=program(sources[i]);if(!s.programs[i])return false;}
    glUseProgram(s.programs[2]);
    glUniform1i(glGetUniformLocation(s.programs[2],"forwardFlow"),2);
    glUniform1i(glGetUniformLocation(s.programs[2],"backwardFlow"),3);
    glGenVertexArrays(1,&s.vao);glGenFramebuffers(1,&s.fbo);glGenTextures(2,s.frames);glGenTextures(2,s.flow);
    for(auto frame:s.frames)if(!allocateFrameGenTexture(frame,s.width,s.height))return false;
    for(auto image:s.flow)if(!allocateFrameGenTexture(image,s.flowWidth,s.flowHeight))return false;
    return true;
}
void drawFrameGen(FrameGenState& s,float phase,bool blending){
    glBindVertexArray(s.vao);
    glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,s.frames[1-s.write]);glBindSampler(0,0);
    glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,s.frames[s.write]);glBindSampler(1,0);
    if(!blending&&!s.flowReady){
        glUseProgram(s.programs[1]);glUniform2f(glGetUniformLocation(s.programs[1],"fgExtent"),s.width,s.height);
        glViewport(0,0,s.flowWidth,s.flowHeight);
        for(int i=0;i<2;++i){
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER,s.fbo);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.flow[i],0);
            glUniform1i(glGetUniformLocation(s.programs[1],"fgReverse"),i);
            glDrawArrays(GL_TRIANGLES,0,3);
        }
        s.flowReady=true;
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);glViewport(0,0,s.width,s.height);
    if(blending){
        glUseProgram(s.programs[0]);glUniform1f(glGetUniformLocation(s.programs[0],"fgMix"),phase);
    }else{
        glUseProgram(s.programs[2]);glUniform2f(glGetUniformLocation(s.programs[2],"fgExtent"),s.width,s.height);
        glActiveTexture(GL_TEXTURE2);glBindTexture(GL_TEXTURE_2D,s.flow[0]);glBindSampler(2,0);
        glActiveTexture(GL_TEXTURE3);glBindTexture(GL_TEXTURE_2D,s.flow[1]);glBindSampler(3,0);
        glUniform1f(glGetUniformLocation(s.programs[2],"fgPhase"),phase);
    }
    glDrawArrays(GL_TRIANGLES,0,3);
}
}
void configureFrameGen(int multiplier,bool blending){
    int level=multiplier==16?16:multiplier==8?8:multiplier==4?4:multiplier==2?2:0;
    bool oldBlending=frameGenBlending.exchange(blending);
    int oldLevel=frameGenLevel.exchange(level);
    if(oldBlending!=blending||oldLevel!=level)++frameGenGeneration;
}
bool frameGenEnabled(){return frameGenLevel.load()>1;}
int frameGenMultiplier(){return frameGenLevel.load();}
bool prepareFrameGenGles(EGLDisplay display,EGLSurface surface){
    if(!frameGenEnabled())return false;
    EGLContext context=eglGetCurrentContext();EGLint major=0,w=0,h=0;
    if(context==EGL_NO_CONTEXT||!eglQueryContext(display,context,EGL_CONTEXT_CLIENT_VERSION,&major)||major<3)return false;
    if(!eglQuerySurface(display,surface,EGL_WIDTH,&w)||!eglQuerySurface(display,surface,EGL_HEIGHT,&h)||w<=0||h<=0||uint64_t(w)*h>4194304)return false;
    GLint query=0;glGetQueryiv(GL_ANY_SAMPLES_PASSED,GL_CURRENT_QUERY,&query);if(query)return false;
    GLboolean feedback=GL_FALSE;glGetBooleanv(GL_TRANSFORM_FEEDBACK_ACTIVE,&feedback);if(feedback)return false;
    std::lock_guard<std::mutex> lock(registry);
    auto pending=retiredFrameGen.equal_range(context);
    for(auto it=pending.first;it!=pending.second;++it)it->second->release();
    retiredFrameGen.erase(pending.first,pending.second);
    Saved saved;
    auto& state=frameGenStates[{context,surface}];
    if(state&&(state->width!=w||state->height!=h)){state->release();state.reset();}
    if(!state){state=std::make_unique<FrameGenState>(context,w,h);state->failed=!initializeFrameGen(*state);}
    auto& s=*state;if(s.failed)return false;
    const uint64_t now=nowNs();
    unsigned version=frameGenGeneration.load();
    if(s.version!=version||(s.last&&now-s.last>500000000ull)){s.history=false;s.announced=false;}
    s.version=version;s.last=now;
    GLint readBuffer=0;glGetIntegerv(GL_READ_BUFFER,&readBuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER,0);glReadBuffer(GL_BACK);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,s.fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.frames[s.write],0);
    if(glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE){s.failed=true;glBindFramebuffer(GL_READ_FRAMEBUFFER,saved.read);glReadBuffer(readBuffer);return false;}
    glBlitFramebuffer(0,0,w,h,0,0,w,h,GL_COLOR_BUFFER_BIT,GL_NEAREST);
    if(glGetError()!=GL_NO_ERROR){s.failed=true;glBindFramebuffer(GL_READ_FRAMEBUFFER,saved.read);glReadBuffer(readBuffer);return false;}
    glBindFramebuffer(GL_READ_FRAMEBUFFER,saved.read);glReadBuffer(readBuffer);
    if(!s.history){s.history=true;s.write=1-s.write;return false;}
    s.flowReady=false;
    const bool blending=frameGenBlending.load();
    drawFrameGen(s,1.f/float(frameGenMultiplier()),blending);
    if(!s.announced){s.announced=true;__android_log_print(ANDROID_LOG_INFO,"VirtualFrameGen","OpenGL x%d %s active %dx%d",frameGenMultiplier(),blending?"frame blending":"motion interpolation",w,h);}
    return true;
}
void drawFrameGenGles(EGLSurface surface,float phase){
    std::lock_guard<std::mutex> lock(registry);
    auto found=frameGenStates.find({eglGetCurrentContext(),surface});if(found==frameGenStates.end()||found->second->failed)return;
    Saved saved;drawFrameGen(*found->second,phase,frameGenBlending.load());
}
void finishFrameGenGles(EGLDisplay display,EGLSurface surface){
    std::lock_guard<std::mutex> lock(registry);
    auto found=frameGenStates.find({eglGetCurrentContext(),surface});if(found==frameGenStates.end()||found->second->failed)return;
    Saved saved;drawFrameGen(*found->second,1.f,true);found->second->write=1-found->second->write;
}
void releaseSurface(EGLDisplay,EGLSurface surface){
    std::lock_guard<std::mutex> lock(registry);
    for(auto it=frameGenStates.begin();it!=frameGenStates.end();)if(it->first.second==surface){
        if(it->first.first==eglGetCurrentContext())it->second->release();
        else retiredFrameGen.emplace(it->first.first,std::move(it->second));
        it=frameGenStates.erase(it);
    }else ++it;
    for(auto it=states.begin();it!=states.end();){
        if(it->first.second!=surface){++it;continue;}
        if(it->first.first==eglGetCurrentContext())it->second->release();
        else retired.emplace(it->first.first,std::move(it->second));
        it=states.erase(it);
    }
}
void releaseContext(EGLContext context){
    std::lock_guard<std::mutex> lock(registry);
    for(auto it=frameGenStates.begin();it!=frameGenStates.end();)if(it->first.first==context){if(eglGetCurrentContext()==context)it->second->release();it=frameGenStates.erase(it);}else ++it;
    auto pendingFrameGen=retiredFrameGen.equal_range(context);for(auto it=pendingFrameGen.first;it!=pendingFrameGen.second;++it)if(eglGetCurrentContext()==context)it->second->release();retiredFrameGen.erase(pendingFrameGen.first,pendingFrameGen.second);
    for(auto it=states.begin();it!=states.end();)if(it->first.first==context){if(eglGetCurrentContext()==context)it->second->release();it=states.erase(it);}else ++it;
    auto pending=retired.equal_range(context);for(auto it=pending.first;it!=pending.second;++it)if(eglGetCurrentContext()==context)it->second->release();retired.erase(pending.first,pending.second);
}
}
extern "C" JNIEXPORT void JNICALL Java_top_niunaijun_blackbox_core_NativeCore_setVirtualMotionBlur(JNIEnv*,jclass,jboolean value){
    virtual_blur::configure(value);
    if(value){installVirtualPresentationHooks();virtual_blur::installVulkan();}
}
extern "C" JNIEXPORT void JNICALL Java_top_niunaijun_blackbox_core_NativeCore_setVirtualMotionBlurSettings(JNIEnv*,jclass,jfloat strength,jfloat exposure,jint scale,jint timeout,jint memory,jboolean debug,jboolean log){
    virtual_blur::Settings options;
    options.strength=std::isfinite(strength)?std::clamp(strength,0.f,8.f):4.f;
    options.exposureMs=std::isfinite(exposure)?std::clamp(exposure,1.f,50.f):16.667f;
    options.scale=std::clamp(int(scale),1,4);options.timeoutMs=std::clamp(int(timeout),16,250);options.memoryMb=std::clamp(int(memory),8,128);
    options.debug=debug;options.log=log;
    virtual_blur::configureSettings(options);
}
