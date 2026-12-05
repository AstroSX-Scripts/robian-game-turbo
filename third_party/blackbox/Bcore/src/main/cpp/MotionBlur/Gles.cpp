#include "MotionBlur.h"
#include "FrameGenerationShaders.h"
#include "FrameGenerationTiming.h"
#include "FrameRateLimits.h"
#include "FrameGenerationScheduler.h"
#include "FrameGenerationDisplayClock.h"
#include "FrameGenerationReadback.h"
#include "FrameGenerationDiagnostics.h"
#include "FrameGenerationGpuTimers.h"
#include "shaders.h"
#include "UpscaleShaders.h"
#include "../Utils/VirtualScreen.h"
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <EGL/eglext.h>
#include <jni.h>
#include <android/log.h>
#include <android/hardware_buffer.h>
#include <android/native_window.h>
#include <android/surface_control.h>
#include <atomic>
#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <dlfcn.h>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <poll.h>
#include <set>
#include <string>
#include <vector>
#include <sys/ioctl.h>
#include <sys/resource.h>
#if __has_include(<linux/sync_file.h>)
#include <linux/sync_file.h>
#endif
#include <thread>
#include <time.h>
#include <unistd.h>

namespace virtual_blur {
namespace {
std::atomic<bool> active{false};
std::atomic<bool> unsupportedColorContextLogged{false};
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
struct ColorState {
    int width=0,height=0;
    GLuint source=0,vao=0,program=0;
    bool failed=false;
    bool announced=false;
    void release(){
        if(source)glDeleteTextures(1,&source);
        if(vao)glDeleteVertexArrays(1,&vao);
        if(program)glDeleteProgram(program);
    }
};
struct UpscaleState {
    int inputWidth=0,inputHeight=0,mode=UpscaleOff;
    GLuint source=0,vao=0,program=0;
    GLint viewport=-1;
    bool failed=false;
    bool announced=false;
    void release(){
        if(source)glDeleteTextures(1,&source);
        if(vao)glDeleteVertexArrays(1,&vao);
        if(program)glDeleteProgram(program);
        source=vao=program=0;
    }
};
using Key=std::pair<EGLContext,EGLSurface>;
std::mutex registry;
GLenum copyFrameGenBackBuffer(GLuint target,int width,int height,bool gles3);
// Producer GL names belong to the game's context, never to the isolated
// worker. Drain retired imports only with that producer context current.
struct CaptureImports {std::mutex mutex;bool live=true;std::vector<GLuint> retired;};
std::map<EGLContext,std::shared_ptr<CaptureImports>> captureImports;
std::atomic<unsigned> pendingCaptureImports{0};
std::shared_ptr<CaptureImports> captureOwner(EGLContext context){
    std::lock_guard<std::mutex> lock(registry);
    auto& owner=captureImports[context];if(!owner)owner=std::make_shared<CaptureImports>();return owner;
}
void drainCaptureImports(const std::shared_ptr<CaptureImports>& owner){
    std::unique_lock<std::mutex> lock(owner->mutex,std::try_to_lock);
    if(lock.owns_lock()&&!owner->retired.empty()){
        auto& names=owner->retired;glDeleteTextures(GLsizei(names.size()),names.data());
        pendingCaptureImports.fetch_sub(unsigned(names.size()));names.clear();
    }
}
std::map<Key,std::unique_ptr<State>> states;
std::multimap<EGLContext,std::unique_ptr<State>> retired;
std::map<Key,std::unique_ptr<ColorState>> colorStates;
std::multimap<EGLContext,std::unique_ptr<ColorState>> retiredColorStates;
std::map<Key,std::unique_ptr<UpscaleState>> upscaleStates;
std::multimap<EGLContext,std::unique_ptr<UpscaleState>> retiredUpscaleStates;
GLuint shader(GLenum kind,const char* source) {
    GLuint s=glCreateShader(kind); glShaderSource(s,1,&source,nullptr); glCompileShader(s);
    GLint okay=0; glGetShaderiv(s,GL_COMPILE_STATUS,&okay);
    if(!okay) { char error[512]{};glGetShaderInfoLog(s,sizeof(error),nullptr,error);
        __android_log_print(ANDROID_LOG_WARN,"VirtualMotionBlur","Shader: %s",error); glDeleteShader(s);return 0; }
    return s;
}
GLuint program(const char* fragment) {
    const char* vertex="#version 300 es\nprecision highp float;out vec2 uv;uniform bool fgFlipOutput;void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);uv=fgFlipOutput?vec2(p.x,1.0-p.y):p;gl_Position=vec4(p*2.0-1.0,0,1);}";
    GLuint v=shader(GL_VERTEX_SHADER,vertex),f=shader(GL_FRAGMENT_SHADER,fragment);
    if(!v||!f) { if(v)glDeleteShader(v);if(f)glDeleteShader(f);return 0; }
    GLuint p=glCreateProgram();glAttachShader(p,v);glAttachShader(p,f);glLinkProgram(p);glDeleteShader(v);glDeleteShader(f);
    GLint okay=0;glGetProgramiv(p,GL_LINK_STATUS,&okay);
    if(!okay) {
        char error[2048]{};glGetProgramInfoLog(p,sizeof(error),nullptr,error);
        __android_log_print(ANDROID_LOG_ERROR,"VirtualMotionBlur","Program link: %s",error);
        glDeleteProgram(p);return 0;
    }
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
bool initializeColorState(ColorState& s,int width,int height) {
    constexpr const char* fragment="#version 300 es\nprecision highp float;uniform sampler2D currentFrame;uniform vec3 colorGain;uniform float colorSaturation;in vec2 uv;out vec4 color;void main(){vec4 source=texture(currentFrame,uv);float luma=dot(source.rgb,vec3(0.2126,0.7152,0.0722));vec3 rgb=mix(vec3(luma),source.rgb,colorSaturation)*colorGain;color=vec4(rgb,source.a);}";
    s.width=width;s.height=height;
    glGenTextures(1,&s.source);
    glBindTexture(GL_TEXTURE_2D,s.source);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,width,height,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glGenVertexArrays(1,&s.vao);
    s.program=program(fragment);
    if(!s.source||!s.vao||!s.program||glGetError()!=GL_NO_ERROR)return false;
    return true;
}
bool initializeUpscaleState(UpscaleState& s,int inputWidth,int inputHeight,int mode) {
    s.inputWidth=inputWidth;s.inputHeight=inputHeight;s.mode=mode;
    glGenTextures(1,&s.source);
    glBindTexture(GL_TEXTURE_2D,s.source);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,inputWidth,inputHeight,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glGenVertexArrays(1,&s.vao);
    const char* variant=mode==UpscaleNearest?"#define UPSCALE_NEAREST\n":
        mode==UpscaleSgsrQuality?"#define UPSCALE_SGSR\n#define SGSR_EDGE_DIRECTION\n":"#define UPSCALE_SGSR\n";
    const std::string fragment=std::string(upscaleFragmentHeader)+variant+upscaleFragmentBody;
    s.program=program(fragment.c_str());
    if(s.program)s.viewport=glGetUniformLocation(s.program,"upscaleViewport");
    return s.source&&s.vao&&s.program&&s.viewport>=0&&glGetError()==GL_NO_ERROR;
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
bool colorCorrectionEnabled(){const auto options=settings();return options.colorRed!=1.f||options.colorGreen!=1.f||options.colorBlue!=1.f||options.colorSaturation!=1.f;}
unsigned configGeneration(){return generation.load();}
void configure(bool value){active=value;++generation;}
void configureSettings(const Settings& value){{std::lock_guard<std::mutex> lock(configMutex);config=value;}++generation;}
void drawColorCorrectionGles(EGLDisplay display,EGLSurface surface) {
    const Settings options=settings();
    if(options.colorRed==1.f&&options.colorGreen==1.f&&options.colorBlue==1.f&&options.colorSaturation==1.f)return;
    EGLContext context=eglGetCurrentContext();EGLint major=0,width=0,height=0;
    if(context==EGL_NO_CONTEXT||eglGetCurrentSurface(EGL_DRAW)!=surface||
       !eglQueryContext(display,context,EGL_CONTEXT_CLIENT_VERSION,&major)||
       !eglQuerySurface(display,surface,EGL_WIDTH,&width)||!eglQuerySurface(display,surface,EGL_HEIGHT,&height)||
       width<=0||height<=0||uint64_t(width)*height>8388608)return;
    if(major<3){
        if(!unsupportedColorContextLogged.exchange(true))
            __android_log_print(ANDROID_LOG_WARN,"VirtualColor","GLES color correction requires GLES 3; current version=%s",reinterpret_cast<const char*>(glGetString(GL_VERSION)));
        return;
    }
    GLint query=0;glGetQueryiv(GL_ANY_SAMPLES_PASSED,GL_CURRENT_QUERY,&query);if(query)return;
    glGetQueryiv(GL_ANY_SAMPLES_PASSED_CONSERVATIVE,GL_CURRENT_QUERY,&query);if(query)return;
    GLboolean feedback=GL_FALSE;glGetBooleanv(GL_TRANSFORM_FEEDBACK_ACTIVE,&feedback);if(feedback)return;
    std::lock_guard<std::mutex> lock(registry);
    auto pending=retiredColorStates.equal_range(context);
    for(auto it=pending.first;it!=pending.second;++it)it->second->release();
    retiredColorStates.erase(pending.first,pending.second);
    Saved saved;
    auto& pointer=colorStates[{context,surface}];
    if(pointer&&(pointer->width!=width||pointer->height!=height)){pointer->release();pointer.reset();}
    if(!pointer){pointer=std::make_unique<ColorState>();pointer->failed=!initializeColorState(*pointer,width,height);}
    ColorState& state=*pointer;
    if(state.failed)return;

    // Copying the back buffer resolves window MSAA as well as preserving the
    // game's untouched image while the full-screen correction is drawn.
    if(copyFrameGenBackBuffer(state.source,width,height,true)!=GL_NO_ERROR)return;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    GLint defaultDrawBuffer=GL_BACK;
    glGetIntegerv(GL_DRAW_BUFFER0,&defaultDrawBuffer);
    const GLenum back=GL_BACK;
    glDrawBuffers(1,&back);
    glViewport(0,0,width,height);
    glBindVertexArray(state.vao);
    glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,state.source);glBindSampler(1,0);
    glUseProgram(state.program);
    glUniform3f(glGetUniformLocation(state.program,"colorGain"),options.colorRed,options.colorGreen,options.colorBlue);
    glUniform1f(glGetUniformLocation(state.program,"colorSaturation"),options.colorSaturation);
    glDrawArrays(GL_TRIANGLES,0,3);
    const GLenum restore=GLenum(defaultDrawBuffer);
    glDrawBuffers(1,&restore);
    if(glGetError()!=GL_NO_ERROR&&!state.failed){
        state.failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualColor","GLES color correction failed; disabling for this surface");
    }
    if(!state.failed&&!state.announced){
        state.announced=true;
        __android_log_print(ANDROID_LOG_INFO,"VirtualColor","GLES color correction active %dx%d",width,height);
    }
}
bool currentContextSupportsGles3(EGLDisplay display) {
    EGLContext context=eglGetCurrentContext();EGLint major=0;
    if(context==EGL_NO_CONTEXT||!eglQueryContext(display,context,EGL_CONTEXT_CLIENT_VERSION,&major))return false;
    if(major>=3)return true;
    if(major!=2)return false;
    // Android drivers commonly return an ES 3.x context for an ES 2 request.
    const char* version=reinterpret_cast<const char*>(glGetString(GL_VERSION));
    int reported=0;
    return version&&std::sscanf(version,"OpenGL ES %d",&reported)==1&&reported>=3;
}
bool drawUpscaleGles(EGLDisplay display,EGLSurface surface,int inputWidth,int inputHeight,int mode) {
    if(mode<=UpscaleOff||mode>UpscaleNearest||inputWidth<=0||inputHeight<=0)return false;
    EGLContext context=eglGetCurrentContext();EGLint width=0,height=0;
    if(context==EGL_NO_CONTEXT||eglGetCurrentSurface(EGL_DRAW)!=surface||!currentContextSupportsGles3(display))return false;
    if(!eglQuerySurface(display,surface,EGL_WIDTH,&width)||!eglQuerySurface(display,surface,EGL_HEIGHT,&height)||
       width<=0||height<=0||uint64_t(width)*height>16777216)return false;
    // The window still has the reduced size (for example before the full-size
    // geometry reached the queue): the image already fills it.
    if(width<=inputWidth&&height<=inputHeight)return true;
    inputWidth=std::min(inputWidth,int(width));inputHeight=std::min(inputHeight,int(height));
    // A query or transform feedback still active at swap is game state that a
    // draw would corrupt. Skip this frame rather than give up on the surface.
    GLint query=0;glGetQueryiv(GL_ANY_SAMPLES_PASSED,GL_CURRENT_QUERY,&query);if(query)return true;
    glGetQueryiv(GL_ANY_SAMPLES_PASSED_CONSERVATIVE,GL_CURRENT_QUERY,&query);if(query)return true;
    GLboolean feedback=GL_FALSE;glGetBooleanv(GL_TRANSFORM_FEEDBACK_ACTIVE,&feedback);if(feedback)return true;
    // Errors the game left behind must not count as a failure of this pass.
    for(int i=0;i<8&&glGetError()!=GL_NO_ERROR;++i){}
    std::lock_guard<std::mutex> lock(registry);
    auto pending=retiredUpscaleStates.equal_range(context);
    for(auto it=pending.first;it!=pending.second;++it)it->second->release();
    retiredUpscaleStates.erase(pending.first,pending.second);
    Saved saved;
    auto& pointer=upscaleStates[{context,surface}];
    if(pointer&&(pointer->inputWidth!=inputWidth||pointer->inputHeight!=inputHeight||pointer->mode!=mode)){pointer->release();pointer.reset();}
    if(!pointer){
        pointer=std::make_unique<UpscaleState>();
        pointer->failed=!initializeUpscaleState(*pointer,inputWidth,inputHeight,mode);
        if(pointer->failed)__android_log_print(ANDROID_LOG_WARN,"VirtualUpscale","GLES upscaler setup failed mode=%d input=%dx%d",mode,inputWidth,inputHeight);
    }
    UpscaleState& state=*pointer;
    if(state.failed)return false;

    // The game rasterized into the bottom-left inputWidth x inputHeight region
    // of the full-size back buffer. Copy it out (resolving window MSAA), then
    // cover the whole buffer with the upscaled image.
    if(copyFrameGenBackBuffer(state.source,inputWidth,inputHeight,true)!=GL_NO_ERROR){
        state.failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualUpscale","GLES back buffer copy failed %dx%d",inputWidth,inputHeight);
        return false;
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    GLint defaultDrawBuffer=GL_BACK;
    glGetIntegerv(GL_DRAW_BUFFER0,&defaultDrawBuffer);
    const GLenum back=GL_BACK;
    glDrawBuffers(1,&back);
    glViewport(0,0,width,height);
    glBindVertexArray(state.vao);
    glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,state.source);glBindSampler(1,0);
    glUseProgram(state.program);
    glUniform4f(state.viewport,1.f/float(inputWidth),1.f/float(inputHeight),float(inputWidth),float(inputHeight));
    glDrawArrays(GL_TRIANGLES,0,3);
    const GLenum restore=GLenum(defaultDrawBuffer);
    glDrawBuffers(1,&restore);
    if(glGetError()!=GL_NO_ERROR){
        state.failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualUpscale","GLES upscale pass failed; using system scaling for this surface");
        return false;
    }
    if(!state.announced){
        state.announced=true;
        __android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","GLES upscaler active mode=%d %dx%d -> %dx%d",mode,inputWidth,inputHeight,width,height);
    }
    return true;
}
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
std::atomic<unsigned> frameGenGeneration{0};
// Odd, so the last propagation pass writes the published flow textures.
constexpr int frameGenPropagationPasses=3;
struct FrameGenState {
    EGLContext context; int width,height,flowWidth,flowHeight; GLuint frames[2]{},flow[2]{},flowRaw[2]{},coarse[2]{},global[2]{},programs[4]{},vao=0,fbo=0;
    GLuint offscreen=0,diagnosticTexture=0,recoveryTexture=0;
    bool compatibilityResolve=false;
    unsigned write=0,version=0; uint64_t last=0; bool history=false,failed=false,announced=false,flowReady=false;
    GLenum renderError=GL_NO_ERROR;
    bool temporalValid=false;
    std::array<MotionReadback,3> diagnostics{};uint64_t lastDiagnosticNs=0;

    // Motion is estimated on a coarse grid; resolved frames retain full surface resolution.
    FrameGenState(EGLContext c,int w,int h):context(c),width(w),height(h),flowWidth((w+7)/8),flowHeight((h+7)/8){}
    void release(){for(auto& d:diagnostics)d.release();glDeleteTextures(2,frames);glDeleteTextures(2,flow);glDeleteTextures(2,flowRaw);glDeleteTextures(2,coarse);glDeleteTextures(2,global);if(recoveryTexture)glDeleteTextures(1,&recoveryTexture);if(diagnosticTexture)glDeleteTextures(1,&diagnosticTexture);if(offscreen)glDeleteTextures(1,&offscreen);for(auto p:programs)if(p)glDeleteProgram(p);if(vao)glDeleteVertexArrays(1,&vao);if(fbo)glDeleteFramebuffers(1,&fbo);}
};
std::map<Key,std::unique_ptr<FrameGenState>> frameGenStates;
std::multimap<EGLContext,std::unique_ptr<FrameGenState>> retiredFrameGen;
bool allocateFrameGenTexture(GLuint name,int w,int h,GLenum format=GL_RGBA8){
    glBindTexture(GL_TEXTURE_2D,name);glTexImage2D(GL_TEXTURE_2D,0,format,w,h,0,GL_RGBA,
        format==GL_RGBA16F?GL_HALF_FLOAT:GL_UNSIGNED_BYTE,nullptr);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    return glGetError()==GL_NO_ERROR;
}
GLenum copyFrameGenBackBuffer(GLuint target, int width, int height, bool gles3) {
    const GLenum framebufferTarget = gles3 ? GL_READ_FRAMEBUFFER : GL_FRAMEBUFFER;
    GLint previousFramebuffer = 0, previousTexture = 0, previousUnit = 0;
    glGetIntegerv(gles3 ? GL_READ_FRAMEBUFFER_BINDING : GL_FRAMEBUFFER_BINDING, &previousFramebuffer);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousUnit);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
    glBindFramebuffer(framebufferTarget, 0);
    GLint readBuffer = GL_BACK;
    if (gles3) {
        glGetIntegerv(GL_READ_BUFFER, &readBuffer);
        if (readBuffer != GL_BACK) glReadBuffer(GL_BACK);
    }
    glBindTexture(GL_TEXTURE_2D, target);
    // Reading the window framebuffer this way also handles its implicit MSAA
    // resolve, without requiring the window's color format to match RGBA8.
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, width, height);
    if (gles3 && readBuffer != GL_BACK) glReadBuffer(GLenum(readBuffer));
    glBindFramebuffer(framebufferTarget, GLuint(previousFramebuffer));
    glBindTexture(GL_TEXTURE_2D, GLuint(previousTexture));
    glActiveTexture(GLenum(previousUnit));
    return glGetError();
}
// ES1 has no core FBO API. If the game uses OES FBOs, select the
// default framebuffer only for the capture and restore the original binding.
bool hasGlExtension(const char* list, const char* name) {
    if (!list) return false;
    const size_t length = strlen(name);
    for (const char* p = list; (p = strstr(p, name)); p += length) {
        if ((p == list || p[-1] == ' ') && (p[length] == '\0' || p[length] == ' ')) return true;
    }
    return false;
}
using LegacyBindFramebuffer = void (GL_APIENTRYP)(GLenum, GLuint);
GLenum copyLegacyBackBuffer(GLuint texture, int width, int height, LegacyBindFramebuffer bindFramebuffer) {
    GLint oldFramebuffer = 0, oldTexture = 0;
    if (bindFramebuffer) {
        // The OES framebuffer binding and target use the same tokens as ES2.
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &oldFramebuffer);
        if (oldFramebuffer) bindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &oldTexture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, width, height);
    glBindTexture(GL_TEXTURE_2D, GLuint(oldTexture));
    if (bindFramebuffer && oldFramebuffer) bindFramebuffer(GL_FRAMEBUFFER, GLuint(oldFramebuffer));
    // No glActiveTexture call: the game's active unit never changes.
    return glGetError();
}
GLenum readLegacyBackBuffer(void* pixels, int width, int height, LegacyBindFramebuffer bindFramebuffer) {
    GLint oldFramebuffer = 0, oldAlignment = 4;
    if (bindFramebuffer) {
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &oldFramebuffer);
        if (oldFramebuffer) bindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    glGetIntegerv(GL_PACK_ALIGNMENT, &oldAlignment);
    if (oldAlignment != 1) glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    if (oldAlignment != 1) glPixelStorei(GL_PACK_ALIGNMENT, oldAlignment);
    if (bindFramebuffer && oldFramebuffer) bindFramebuffer(GL_FRAMEBUFFER, GLuint(oldFramebuffer));
    return glGetError();
}
bool initializeFrameGen(FrameGenState& s){
    const char* names[]={"flow","resolve","isolated-optional"};
    const char* sources[]={frameGenMotionFragment,frameGenResolveFragment,frameGenIsolatedFragment};
    for(int i=0;i<2;++i){
        s.programs[i]=program(sources[i]);
        if(!s.programs[i]){
            __android_log_print(ANDROID_LOG_WARN,"VirtualFrameGen","GLES program %s failed",names[i]);
            if(i==1){
                s.programs[i]=program(frameGenCompatResolveFragment);s.compatibilityResolve=true;
                if(s.programs[i])__android_log_print(ANDROID_LOG_WARN,"VirtualFrameGen","GLES using compatibility resolve");
            }
            if(!s.programs[i])return false;
        }
        __android_log_print(ANDROID_LOG_INFO,"VirtualFrameGen","GLES program %s ready",names[i]);
    }
    // Keep the second scan out of the measurement program: Adreno 750
    // silently fails to link the combined shader, even though it compiles.
    std::string measureSource=sources[2],recoverSource=sources[2];
    measureSource.insert(measureSource.find('\n')+1,"#define FG_MEASURE_PASS\n");
    recoverSource.insert(recoverSource.find('\n')+1,"#define FG_RECOVERY_PASS\n");
    s.programs[2]=program(measureSource.c_str());
    s.programs[3]=program(recoverSource.c_str());
    if(s.programs[3]){
        glGenTextures(1,&s.recoveryTexture);
        if(!allocateFrameGenTexture(s.recoveryTexture,4,1)){glDeleteTextures(1,&s.recoveryTexture);s.recoveryTexture=0;glDeleteProgram(s.programs[3]);s.programs[3]=0;}
    }
    __android_log_print(s.programs[2]?ANDROID_LOG_INFO:ANDROID_LOG_WARN,"VirtualFrameGen",
        "GLES program %s %s",names[2],s.programs[2]?"ready":"failed; local flow remains available");
    glUseProgram(s.programs[0]);
    glUniform1i(glGetUniformLocation(s.programs[0],"coarseSeed"),2);
    glUseProgram(s.programs[1]);
    glUniform1i(glGetUniformLocation(s.programs[1],"forwardFlow"),2);
    glUniform1i(glGetUniformLocation(s.programs[1],"backwardFlow"),3);
    glUniform1i(glGetUniformLocation(s.programs[1],"globalFlow"),4);
    glGenVertexArrays(1,&s.vao);glGenFramebuffers(1,&s.fbo);glGenTextures(2,s.frames);glGenTextures(2,s.flow);glGenTextures(2,s.flowRaw);glGenTextures(2,s.coarse);glGenTextures(2,s.global);
    for(auto frame:s.frames)if(!allocateFrameGenTexture(frame,s.width,s.height))return false;
    for(auto image:s.flow)if(!allocateFrameGenTexture(image,s.flowWidth,s.flowHeight,GL_RGBA16F))return false;
    for(auto image:s.flowRaw)if(!allocateFrameGenTexture(image,s.flowWidth,s.flowHeight,GL_RGBA16F))return false;
    for(auto image:s.coarse)if(!allocateFrameGenTexture(image,(s.width+63)/64,(s.height+63)/64,GL_RGBA16F))return false;
    for(auto image:s.global)if(!allocateFrameGenTexture(image,4,1))return false;
    return true;
}
void discardDiagnosticErrors(){for(int i=0;i<8;++i)if(glGetError()==GL_NO_ERROR)break;}
void enqueueMotionReadback(FrameGenState& s){
    if(!detailedMotionDiagnostics()||nowNs()-s.lastDiagnosticNs<1000000000ULL)return;
    MotionReadback* readback=nullptr;
    for(auto& d:s.diagnostics)if(d.available()){readback=&d;break;}
    if(!readback)return; // Saturation skips diagnostics, never frame generation.
    const GLenum priorError=glGetError();
    if(priorError!=GL_NO_ERROR){s.renderError=priorError;return;}
    s.lastDiagnosticNs=nowNs();
    GLint previousPack=0;glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&previousPack);
    if(!readback->pbo){
        glGenBuffers(1,&readback->pbo);glBindBuffer(GL_PIXEL_PACK_BUFFER,readback->pbo);
        glBufferData(GL_PIXEL_PACK_BUFFER,16+32*18*4,nullptr,GL_STREAM_READ);
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER,GLuint(previousPack));
    if(!readback->pbo||glGetError()!=GL_NO_ERROR){readback->broken=true;discardDiagnosticErrors();return;}

        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,s.fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.global[s.write],0);
        GLint readFbo=0,packBuffer=0,packState[4]{};
        const GLenum packKeys[]={GL_PACK_ALIGNMENT,GL_PACK_ROW_LENGTH,GL_PACK_SKIP_ROWS,GL_PACK_SKIP_PIXELS};
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&readFbo);
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&packBuffer);glBindBuffer(GL_PIXEL_PACK_BUFFER,readback->pbo);
        for(int i=0;i<4;++i){glGetIntegerv(packKeys[i],&packState[i]);glPixelStorei(packKeys[i],i==0?1:0);}
        glBindFramebuffer(GL_READ_FRAMEBUFFER,s.fbo);
        glReadPixels(0,0,4,1,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
        if(!s.compatibilityResolve){
            if(!s.diagnosticTexture){
                glGenTextures(1,&s.diagnosticTexture);
                if(!allocateFrameGenTexture(s.diagnosticTexture,32,18)){glDeleteTextures(1,&s.diagnosticTexture);s.diagnosticTexture=0;}
            }
            if(s.diagnosticTexture){
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.diagnosticTexture,0);
            glActiveTexture(GL_TEXTURE2);glBindTexture(GL_TEXTURE_2D,s.flow[0]);
            glActiveTexture(GL_TEXTURE3);glBindTexture(GL_TEXTURE_2D,s.flow[1]);
            glActiveTexture(GL_TEXTURE4);glBindTexture(GL_TEXTURE_2D,s.global[s.write]);
            glUseProgram(s.programs[1]);
            glUniform2f(glGetUniformLocation(s.programs[1],"fgExtent"),(s.width+1)/2,(s.height+1)/2);
            glUniform1f(glGetUniformLocation(s.programs[1],"fgPhase"),-0.5f);
            glViewport(0,0,32,18);glDrawArrays(GL_TRIANGLES,0,3);
            glReadPixels(0,0,32,18,GL_RGBA,GL_UNSIGNED_BYTE,reinterpret_cast<void*>(uintptr_t(16)));
            }
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER,GLuint(readFbo));
        glBindBuffer(GL_PIXEL_PACK_BUFFER,GLuint(packBuffer));
        for(int i=0;i<4;++i)glPixelStorei(packKeys[i],packState[i]);
        readback->samples=s.compatibilityResolve||!s.diagnosticTexture?0:32*18;
        readback->arm();
        if(glGetError()!=GL_NO_ERROR){readback->broken=true;discardDiagnosticErrors();}
}
void pollMotionReadbacks(FrameGenState& s){
    GLint previous=0;glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&previous);
    for(auto& d:s.diagnostics){
        if(!d.ready())continue;
        if(!detailedMotionDiagnostics())continue;
        glBindBuffer(GL_PIXEL_PACK_BUFFER,d.pbo);
        auto* data=static_cast<const uint8_t*>(glMapBufferRange(GL_PIXEL_PACK_BUFFER,0,16+32*18*4,GL_MAP_READ_BIT));
        if(data){reportMotion("GLES",data,data+16,d.samples);glUnmapBuffer(GL_PIXEL_PACK_BUFFER);}
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER,GLuint(previous));
}
void drawFrameGen(FrameGenState& s,float phase,GLuint target=0,bool flipOutput=false,FrameGenerationGpuTimers* timers=nullptr){
    if(std::any_of(s.diagnostics.begin(),s.diagnostics.end(),[](const auto& d){return d.fence!=nullptr;})){
        const GLenum priorError=glGetError();if(priorError!=GL_NO_ERROR)s.renderError=priorError;
        pollMotionReadbacks(s);discardDiagnosticErrors();
    }
    glBindVertexArray(s.vao);
    glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,s.frames[1-s.write]);glBindSampler(0,0);
    glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,s.frames[s.write]);glBindSampler(1,0);
    if(!s.flowReady){
        if(timers)timers->begin(FrameGenerationGpuTimers::Flow);
        glUseProgram(s.programs[0]);
        glUniform1i(glGetUniformLocation(s.programs[0],"fgTemporalValid"),s.temporalValid?1:0);
        glUniform2f(glGetUniformLocation(s.programs[0],"fgExtent"),(s.width+1)/2,(s.height+1)/2);
        for(int stage=0;stage<3;++stage){
            glUniform1i(glGetUniformLocation(s.programs[0],"fgFine"),stage);
            glViewport(0,0,stage==2?4:(stage?s.flowWidth:(s.width+63)/64),stage==2?1:(stage?s.flowHeight:(s.height+63)/64));
            for(int i=0;i<(stage==2?1:2);++i){
                glActiveTexture(GL_TEXTURE2);glBindTexture(GL_TEXTURE_2D,stage?s.coarse[i]:s.flow[i]);glBindSampler(2,0);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER,s.fbo);
                glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,stage==2?s.global[s.write]:(stage?s.flowRaw[i]:s.coarse[i]),0);
                glUniform1i(glGetUniformLocation(s.programs[0],"fgReverse"),i);
                glDrawArrays(GL_TRIANGLES,0,3);
            }
            if(stage==1){
                // Spatial propagation: independent block matches cannot
                // resolve textureless or edge-aligned blocks, nor represent
                // rotation/scale. Three ping-pong passes end in s.flow.
                glUniform1i(glGetUniformLocation(s.programs[0],"fgFine"),3);
                for(int pass=0;pass<frameGenPropagationPasses;++pass){
                    for(int i=0;i<2;++i){
                        glActiveTexture(GL_TEXTURE2);glBindTexture(GL_TEXTURE_2D,pass%2?s.flow[i]:s.flowRaw[i]);glBindSampler(2,0);
                        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,pass%2?s.flowRaw[i]:s.flow[i],0);
                        glUniform1i(glGetUniformLocation(s.programs[0],"fgReverse"),i);
                        glDrawArrays(GL_TRIANGLES,0,3);
                    }
                }
            }
        }
        if(timers)timers->end();
        // Optional foreground analysis is separate from the mandatory local
        // flow program. The global pass cleared its metadata first.
        if(s.programs[2]){
            if(timers)timers->begin(FrameGenerationGpuTimers::Isolated);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER,s.fbo);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.global[s.write],0);
            glUseProgram(s.programs[2]);
            glActiveTexture(GL_TEXTURE4);glBindTexture(GL_TEXTURE_2D,s.global[1-s.write]);glBindSampler(4,0);
            glUniform1i(glGetUniformLocation(s.programs[2],"previousIsolated"),4);
            glUniform1i(glGetUniformLocation(s.programs[2],"fgTemporalValid"),s.temporalValid?1:0);
            glUniform2f(glGetUniformLocation(s.programs[2],"fgExtent"),(s.width+1)/2,(s.height+1)/2);
            glViewport(1,0,3,1);
            glDrawArrays(GL_TRIANGLES,0,3);
        }
        if(timers)timers->end();
        if(s.programs[2]&&s.programs[3]){
            if(timers)timers->begin(FrameGenerationGpuTimers::Recovery);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.recoveryTexture,0);
            glUseProgram(s.programs[3]);
            glActiveTexture(GL_TEXTURE3);glBindTexture(GL_TEXTURE_2D,s.global[s.write]);
            glUniform1i(glGetUniformLocation(s.programs[3],"currentIsolated"),3);
            glUniform1i(glGetUniformLocation(s.programs[3],"previousIsolated"),4);
            glUniform1i(glGetUniformLocation(s.programs[3],"fgTemporalValid"),s.temporalValid?1:0);
            glUniform2f(glGetUniformLocation(s.programs[3],"fgExtent"),(s.width+1)/2,(s.height+1)/2);
            glViewport(0,0,4,1);glDrawArrays(GL_TRIANGLES,0,3);
            // Recovery writes a complete four-texel metadata image. Publish
            // that image by exchanging handles instead of a framebuffer read
            // back into a texture just sampled by this pass (a tile flush).
            std::swap(s.global[s.write],s.recoveryTexture);
        }
        if(timers)timers->end();
        enqueueMotionReadback(s);
        s.flowReady=true;
        s.temporalValid=true;
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,target?s.fbo:0);
    if(target)glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,target,0);
    GLint previousDrawBuffer = GL_BACK;
    if (!target) {
        glGetIntegerv(GL_DRAW_BUFFER0, &previousDrawBuffer);
        const GLenum back = GL_BACK;
        if (previousDrawBuffer != GL_BACK) glDrawBuffers(1, &back);
    }
    if(timers)timers->begin(FrameGenerationGpuTimers::Resolve);
    glViewport(0,0,s.width,s.height);
    glUseProgram(s.programs[1]);glUniform2f(glGetUniformLocation(s.programs[1],"fgExtent"),(s.width+1)/2,(s.height+1)/2);
    glActiveTexture(GL_TEXTURE2);glBindTexture(GL_TEXTURE_2D,s.flow[0]);glBindSampler(2,0);
    glActiveTexture(GL_TEXTURE3);glBindTexture(GL_TEXTURE_2D,s.flow[1]);glBindSampler(3,0);
    glActiveTexture(GL_TEXTURE4);glBindTexture(GL_TEXTURE_2D,s.global[s.write]);glBindSampler(4,0);
    glUniform1f(glGetUniformLocation(s.programs[1],"fgPhase"),phase);
    if(detailedMotionDiagnostics())__android_log_print(ANDROID_LOG_DEBUG,"VirtualFrameGenPhase","api=GLES phase=%.6f temporalValid=%d",phase,s.temporalValid);
    // Flip texture coordinates only in the final resolve, never in the flow,
    // history or metadata passes. Equivalent to the former flipped blit.
    const GLint flip=glGetUniformLocation(s.programs[1],"fgFlipOutput");
    if(flipOutput)glUniform1i(flip,1);
    glDrawArrays(GL_TRIANGLES,0,3);
    if(flipOutput)glUniform1i(flip,0);
    if(timers)timers->end();
    if (!target && previousDrawBuffer != GL_BACK) {
        const GLenum buffer = GLenum(previousDrawBuffer);
        glDrawBuffers(1, &buffer);
    }
}
}
namespace {
struct SurfaceControlApi {
    void* library=nullptr;
    ASurfaceControl* (*createFromWindow)(ANativeWindow*,const char*)=nullptr;
    void (*releaseControl)(ASurfaceControl*)=nullptr;
    ASurfaceTransaction* (*transactionCreate)()=nullptr;
    void (*transactionDelete)(ASurfaceTransaction*)=nullptr;
    void (*transactionApply)(ASurfaceTransaction*)=nullptr;
    void (*setVisibility)(ASurfaceTransaction*,ASurfaceControl*,ASurfaceTransactionVisibility)=nullptr;
    void (*setZOrder)(ASurfaceTransaction*,ASurfaceControl*,int32_t)=nullptr;
    void (*setBuffer)(ASurfaceTransaction*,ASurfaceControl*,AHardwareBuffer*,int)=nullptr;
    void (*setBufferWithRelease)(ASurfaceTransaction*,ASurfaceControl*,AHardwareBuffer*,int,void*,ASurfaceTransaction_OnBufferRelease)=nullptr;
    void (*setDesiredPresentTime)(ASurfaceTransaction*,int64_t)=nullptr;
    void (*setOnComplete)(ASurfaceTransaction*,void*,ASurfaceTransaction_OnComplete)=nullptr;
    int (*getPresentFence)(ASurfaceTransactionStats*)=nullptr;
    int (*getPreviousReleaseFence)(ASurfaceTransactionStats*,ASurfaceControl*)=nullptr;
    int (*allocateBuffer)(const AHardwareBuffer_Desc*,AHardwareBuffer**)=nullptr;
    void (*releaseBuffer)(AHardwareBuffer*)=nullptr;
    int (*isBufferSupported)(const AHardwareBuffer_Desc*)=nullptr;
    void (*setFrameRate)(ASurfaceTransaction*,ASurfaceControl*,float,int8_t)=nullptr;
    bool ready=false;
    bool load(){
        library=dlopen("libandroid.so",RTLD_NOW|RTLD_LOCAL);
        if(!library){__android_log_print(ANDROID_LOG_ERROR,"VirtualFrameGenDirect","dlopen(libandroid.so) failed: %s",dlerror());return false;}
#define LOAD(member,symbol) member=reinterpret_cast<decltype(member)>(dlsym(library,symbol));
        LOAD(createFromWindow,"ASurfaceControl_createFromWindow")
        LOAD(releaseControl,"ASurfaceControl_release")
        LOAD(transactionCreate,"ASurfaceTransaction_create")
        LOAD(transactionDelete,"ASurfaceTransaction_delete")
        LOAD(transactionApply,"ASurfaceTransaction_apply")
        LOAD(setVisibility,"ASurfaceTransaction_setVisibility")
        LOAD(setZOrder,"ASurfaceTransaction_setZOrder")
        LOAD(setBuffer,"ASurfaceTransaction_setBuffer")
        LOAD(setBufferWithRelease,"ASurfaceTransaction_setBufferWithRelease")
        LOAD(setDesiredPresentTime,"ASurfaceTransaction_setDesiredPresentTime")
        LOAD(setFrameRate,"ASurfaceTransaction_setFrameRate")
        LOAD(setOnComplete,"ASurfaceTransaction_setOnComplete")
        LOAD(getPresentFence,"ASurfaceTransactionStats_getPresentFenceFd")
        LOAD(getPreviousReleaseFence,"ASurfaceTransactionStats_getPreviousReleaseFenceFd")
        LOAD(allocateBuffer,"AHardwareBuffer_allocate")
        LOAD(releaseBuffer,"AHardwareBuffer_release")
        LOAD(isBufferSupported,"AHardwareBuffer_isSupported")
#undef LOAD
        ready=createFromWindow&&releaseControl&&transactionCreate&&transactionDelete&&transactionApply&&
            setVisibility&&setZOrder&&setBuffer&&setDesiredPresentTime&&setOnComplete&&getPresentFence&&
            getPreviousReleaseFence&&allocateBuffer&&releaseBuffer&&isBufferSupported;
        if(!ready){
            __android_log_print(ANDROID_LOG_ERROR,"VirtualFrameGenDirect",
                "SurfaceControl API unavailable: create=%d release=%d txCreate=%d txDelete=%d txApply=%d visibility=%d z=%d setBuffer=%d complete=%d presentFence=%d releaseFence=%d ahbAlloc=%d ahbRelease=%d ahbSupported=%d",
                createFromWindow!=nullptr,releaseControl!=nullptr,transactionCreate!=nullptr,transactionDelete!=nullptr,
                transactionApply!=nullptr,setVisibility!=nullptr,setZOrder!=nullptr,setBuffer!=nullptr,setOnComplete!=nullptr,
                getPresentFence!=nullptr,getPreviousReleaseFence!=nullptr,allocateBuffer!=nullptr,releaseBuffer!=nullptr,
                isBufferSupported!=nullptr);
        }
        return ready;
    }
};
SurfaceControlApi surfaceControlApi;
std::once_flag surfaceControlApiOnce;
bool loadSurfaceControlApi(){std::call_once(surfaceControlApiOnce,[]{surfaceControlApi.load();});return surfaceControlApi.ready;}
using CreateImage = PFNEGLCREATEIMAGEKHRPROC;
using DestroyImage = PFNEGLDESTROYIMAGEKHRPROC;
using CreateSync = PFNEGLCREATESYNCKHRPROC;
using DestroySync = PFNEGLDESTROYSYNCKHRPROC;
using ClientWaitSync = PFNEGLCLIENTWAITSYNCKHRPROC;
using DupNativeFence = PFNEGLDUPNATIVEFENCEFDANDROIDPROC;
using GetNativeClientBuffer = PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC;
using ImageTargetTexture = PFNGLEGLIMAGETARGETTEXTURE2DOESPROC;
struct DirectCaptureSlot {
    GLuint texture=0;AHardwareBuffer* buffer=nullptr;EGLImageKHR image=EGL_NO_IMAGE_KHR;bool busy=false,historyPending=false,nativePending=false;
    EGLSyncKHR fence=EGL_NO_SYNC_KHR,reuse=EGL_NO_SYNC_KHR,nativeReuse=EGL_NO_SYNC_KHR;
    uint64_t timestamp=0;unsigned version=0;
    GLuint readbackTexture=0;
    bool readback=false;
    GLuint inputTexture() const { return readback ? readbackTexture : texture; }
};
struct CapturePayload {EGLSyncKHR fence=EGL_NO_SYNC_KHR;uint64_t timestamp=0;unsigned version=0;int readbackIndex=-1;};
struct DirectOutputSlot { AHardwareBuffer* buffer=nullptr; EGLImageKHR image=EGL_NO_IMAGE_KHR; GLuint texture=0; bool busy=false,releaseNotified=false,gpuObserved=false,synthetic=false,retiredAcquire=false;uint64_t gpuStarted=0; int releaseFence=-1; };
struct DirectReleaseContext { std::weak_ptr<DirectFrameGen> pipeline; size_t slot=0; };
struct DirectCompleteContext { std::weak_ptr<DirectFrameGen> pipeline; int previousSlot=-1; uint64_t deadline=0; bool synthetic=false; };
struct PreparedOutput { int slot=-1, fence=-1; uint64_t deadline=0; unsigned version=0; bool synthetic=false; uint64_t source=0,logical=0,readyAt=0; };
struct PresentFeedback { int fence=-1; uint64_t deadline=0, received=0; bool synthetic=false; };
// Linux sync-file timestamps are actual fence signal times, not polling times.
// If unavailable, report the fence completion separately without inventing a timestamp.
uint64_t fenceSignalNs(int fd) {
#if defined(SYNC_IOC_FILE_INFO)
    sync_file_info info{};
    if(ioctl(fd,SYNC_IOC_FILE_INFO,&info)!=0 || info.status!=1 || !info.num_fences || info.num_fences>16)return 0;
    std::array<sync_fence_info,16> entries{};
    info.sync_fence_info=uint64_t(reinterpret_cast<uintptr_t>(entries.data()));
    if(ioctl(fd,SYNC_IOC_FILE_INFO,&info)!=0 || info.status!=1 || info.num_fences>entries.size())return 0;
    uint64_t latest=0;
    for(unsigned i=0;i<info.num_fences;++i){
        if(entries[i].status!=1)return 0;
        latest=std::max(latest,uint64_t(entries[i].timestamp_ns));
    }
    return latest;
#else
    (void)fd;return 0;
#endif
}

}

class DirectFrameGen : public std::enable_shared_from_this<DirectFrameGen> {
public:
    DirectFrameGen(EGLDisplay display,EGLConfig config,EGLContext parent,ANativeWindow* window,
                   int width,int height,int clientVersion,float displayHz)
        :display_(display),config_(config),parent_(parent),window_(window),width_(width),height_(height),
         sourceGles3_(clientVersion >= 3),sourceGles1_(clientVersion == 1),
         displayPeriodNs_(displayHz > 0.f ? uint64_t(std::llround(1e9 / displayHz)) : 0),
         timing_(displayPeriodNs_),displayClock_(displayPeriodNs_),maxDisplayHz_(displayHz) {
        captureOwner_=captureOwner(parent_);
        ANativeWindow_acquire(window_);
    }
    ~DirectFrameGen(){
        {std::lock_guard<std::mutex> lock(captureOwner_->mutex);
            if(captureOwner_->live)for(auto name:producerTextures_)if(name){captureOwner_->retired.push_back(name);pendingCaptureImports.fetch_add(1);}
        }
        if(control_)surfaceControlApi.releaseControl(control_);
        if(window_)ANativeWindow_release(window_);
    }
    void start(){
        auto self=shared_from_this();
        std::thread([self]{self->run();}).detach();
    }
    void stop(){
        stopping_.store(true);
        queueCv_.notify_all();
    }
    void sourceTiming(uint64_t capture,uint64_t pace,uint64_t swap,uint64_t hook){
        sourceCaptureNs_.fetch_add(capture,std::memory_order_relaxed);
        sourcePaceNs_.fetch_add(pace,std::memory_order_relaxed);
        sourceSwapNs_.fetch_add(swap,std::memory_order_relaxed);
        atomicMax(sourceSwapMax_,swap);atomicMax(sourceHookMax_,hook);
        sourceTimingCount_.fetch_add(1,std::memory_order_relaxed);
    }
    bool ready()const{return ready_.load();}
    bool active()const{return active_.load();}
    bool failed()const{return failed_.load();}
    bool capture() {
        CpuProbe hookTime{captureHookCpuMax_};
        sourceObserved_.fetch_add(1);
        if (!ready() || failed() || stopping_.load()) return false;
        std::unique_lock<std::mutex> captureLock(captureMutex_,std::try_to_lock);
        if(!captureLock.owns_lock()){++captureLockSkipped_;return false;}
        drainCaptureImports(captureOwner_);
        if(!ready()||failed()||stopping_.load())return false;
        // Probe on the producer, not on the independent ES3 worker.
        if (sourceGles1_ && !legacyCaptureProbed_) {
            const auto* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
            legacyReadback_ = !legacyCaptureImages_ || !hasGlExtension(extensions, "GL_OES_EGL_image");
            if (hasGlExtension(extensions, "GL_OES_framebuffer_object")) {
                legacyBindFramebuffer_ = reinterpret_cast<LegacyBindFramebuffer>(
                    eglGetProcAddress("glBindFramebufferOES"));
                if (!legacyBindFramebuffer_) {
                    setFailure("GLES 1 OES framebuffer binding entry point unavailable");
                    return false;
                }
            }
            legacyCaptureProbed_ = true;
            __android_log_print(ANDROID_LOG_INFO, "VirtualFrameGenDirect",
                "GLES 1 source using isolated %s capture pipeline=%p", legacyReadback_ ? "readback" : "EGLImage", static_cast<void*>(this));
        }
        const uint64_t timestamp = nowNs();
        if(previousSwapTimestamp_&&timestamp>previousSwapTimestamp_&&timestamp-previousSwapTimestamp_<=500000000ULL){
            sourceSwapSampleNs_=timestamp-previousSwapTimestamp_;
            sourceSwapPeriodNs_=(7*sourceSwapPeriodNs_.load()+timestamp-previousSwapTimestamp_)/8;
        }
        previousSwapTimestamp_=timestamp;
        // Fast, unlocked render loops can swap several times per display slot.
        // Leave headroom for normal source jitter without copying every swap.
        if (timestamp - lastCaptureNs_ < displayPeriodNs_ * 3 / 4) return false;
        EGLSyncKHR fence=EGL_NO_SYNC_KHR;int slotIndex=-1;
        {
            std::unique_lock<std::mutex> lock(mutex_,std::try_to_lock);
            if(!lock.owns_lock()){++captureLockSkipped_;return false;}
            // No EGL fence polling on the game's thread. Reader workers own
            // recycling; pending flags protect this slot before publication.
            for(size_t i=0;i<captureSlots_.size();++i)if(!captureSlots_[i].busy){
                auto& c=captureSlots_[i];c.busy=true;c.historyPending=c.nativePending=true;
                slotIndex=int(i);break;
            }
        }
        if(slotIndex<0){droppedCapture_.fetch_add(1);return false;}
        auto& slot=captureSlots_[size_t(slotIndex)];
        GLuint producer=slot.texture;
        const auto copyBegan=nowNs();
        GLenum error=GL_NO_ERROR;
        int readbackIndex=-1;
        auto releaseSlot=[&]{
            std::lock_guard<std::mutex> lock(mutex_);
            slot.busy=slot.historyPending=slot.nativePending=false;
        };
        if(isolatedContext_ && !legacyReadback_){
            auto& imported=producerTextures_[size_t(slotIndex)];
            if(!imported){
                GLint previous=0;glGetIntegerv(GL_TEXTURE_BINDING_2D,&previous);
                glGenTextures(1,&imported);glBindTexture(GL_TEXTURE_2D,imported);
                imageTargetTexture_(GL_TEXTURE_2D,slot.image);
                if(sourceGles1_){
                    error=glGetError();
                    if(error!=GL_NO_ERROR)__android_log_print(ANDROID_LOG_WARN,"VirtualFrameGenDirect",
                        "GLES 1 EGLImage import failed GL=0x%x",error);
                }
                if(error==GL_NO_ERROR){
                    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
                }
                glBindTexture(GL_TEXTURE_2D,GLuint(previous));
            }
            producer=imported;
        }
        if(!legacyReadback_ && error==GL_NO_ERROR)
            error=sourceGles1_ ? copyLegacyBackBuffer(producer,width_,height_,legacyBindFramebuffer_)
                               : copyFrameGenBackBuffer(producer,width_,height_,sourceGles3_);
        if(sourceGles1_ && error!=GL_NO_ERROR && !legacyReadback_){
            legacyReadback_=true;
            __android_log_print(ANDROID_LOG_WARN,"VirtualFrameGenDirect",
                "GLES 1 direct capture failed GL=0x%x; switching to framebuffer readback",error);
        }
        if(legacyReadback_){
            const int index=reserveLegacyReadback();
            if(index<0){releaseSlot();++droppedCapture_;return false;}
            auto& staging=legacyReadbacks_[size_t(index)];
            if(!staging.pixels)staging.pixels.reset(new(std::nothrow) uint8_t[size_t(width_)*height_*4]);
            error=staging.pixels ? readLegacyBackBuffer(staging.pixels.get(),width_,height_,legacyBindFramebuffer_) : GL_OUT_OF_MEMORY;
            if(error==GL_NO_ERROR)readbackIndex=index;
            else{
                staging.used.store(false,std::memory_order_release);
                __android_log_print(ANDROID_LOG_WARN,"VirtualFrameGenDirect","GLES 1 framebuffer readback failed GL=0x%x",error);
            }
        }
        atomicMax(captureCopyCpuMax_,nowNs()-copyBegan);
        if(error!=GL_NO_ERROR){
            releaseSlot();
            if(++captureErrors_==3)setFailure("could not copy the game's default framebuffer");
            return false;
        }
        captureErrors_=0;
        if(readbackIndex<0){
            fence=createSync_(display_,EGL_SYNC_FENCE_KHR,nullptr);
            if(fence==EGL_NO_SYNC_KHR){releaseSlot();setFailure("capture EGL fence creation failed");return false;}
            glFlush();
        }
        lastCaptureNs_=timestamp;
        latestCaptureNs_.store(timestamp);
        if(!captureInbox_.publish(size_t(slotIndex),CapturePayload{fence,timestamp,frameGenGeneration.load(),readbackIndex})){
            if(fence!=EGL_NO_SYNC_KHR)destroySync_(display_,fence);
            if(readbackIndex>=0)legacyReadbacks_[size_t(readbackIndex)].used.store(false,std::memory_order_release);
            setFailure("capture inbox ownership violation");return false;
        }
        sourceCaptured_.fetch_add(1);queueCv_.notify_all();
        return true;
    }
    void markReleased(size_t index,int fence){
        std::lock_guard<std::mutex> lock(mutex_);
        if(stopping_.load()||failed_.load()||index>=outputSlots_.size()){if(fence>=0)close(fence);return;}
        auto& slot=outputSlots_[index];slot.releaseNotified=true;slot.releaseFence=fence;slot.retiredAcquire=false;
        if(fence<0){slot.busy=false;slot.releaseNotified=false;}
        queueCv_.notify_all();
    }
    void enqueueFeedback(int fence,uint64_t deadline,bool synthetic){
        if(fence<0){missingPresentFence_.fetch_add(1);return;}
        std::lock_guard<std::mutex> lock(mutex_);
        if(stopping_.load()||failed_.load()||feedback_.size()>=128){close(fence);missingPresentFence_.fetch_add(1);return;}
        feedback_.push_back({fence,deadline,nowNs(),synthetic});queueCv_.notify_all();
    }
    void markPreviousReleased(int index,int fence){if(index>=0)markReleased(size_t(index),fence);else if(fence>=0)close(fence);}
private:
    EGLDisplay display_;EGLConfig config_;EGLContext parent_;ANativeWindow* window_;int width_,height_;
    const bool sourceGles3_,sourceGles1_;
    bool legacyCaptureProbed_=false,legacyReadback_=false,legacyCaptureImages_=true;
    bool legacyReadbackLogged_=false;
    struct LegacyReadback {std::atomic<bool> used{false};std::unique_ptr<uint8_t[]> pixels;};
    std::array<LegacyReadback,2> legacyReadbacks_;
    int reserveLegacyReadback(){
        for(size_t i=0;i<legacyReadbacks_.size();++i){
            bool free=false;
            if(legacyReadbacks_[i].used.compare_exchange_strong(free,true,std::memory_order_acquire))return int(i);
        }
        return -1;
    }
    LegacyBindFramebuffer legacyBindFramebuffer_ = nullptr;
    std::atomic<uint64_t> displayPeriodNs_;
    FrameGenerationTiming timing_;
    FrameGenerationDisplayClock displayClock_;
    float maxDisplayHz_=0,lastRateVote_=0;
    uint64_t outputPeriod() const {
        const float ceiling = virtualFrameGenDisplayCeilingHz();
        return std::max(displayClock_.period(),frameRatePeriod(ceiling > 0.f ? ceiling : maxDisplayHz_));
    }
    uint64_t lastCaptureNs_ = 0;
    unsigned captureErrors_ = 0;
    std::mutex captureMutex_;
    bool isolatedContext_=false;
    std::shared_ptr<CaptureImports> captureOwner_;
    std::array<GLuint,frameGenDirectCaptureSlots> producerTextures_{};
    std::atomic<uint64_t> sourceCaptureNs_{0},sourcePaceNs_{0},sourceSwapNs_{0},sourceSwapMax_{0},sourceHookMax_{0},sourceTimingCount_{0};
    std::atomic<uint64_t> captureCopyCpuMax_{0},captureHookCpuMax_{0},captureLockSkipped_{0};
    ASurfaceControl* control_=nullptr;EGLContext workerContext_=EGL_NO_CONTEXT;EGLSurface workerSurface_=EGL_NO_SURFACE;
    CreateImage createImage_=nullptr;DestroyImage destroyImage_=nullptr;CreateSync createSync_=nullptr;
    DestroySync destroySync_=nullptr;ClientWaitSync clientWaitSync_=nullptr;DupNativeFence dupNativeFence_=nullptr;
    GetNativeClientBuffer getNativeClientBuffer_=nullptr;ImageTargetTexture imageTargetTexture_=nullptr;
    std::array<DirectCaptureSlot,frameGenDirectCaptureSlots> captureSlots_{};std::array<DirectOutputSlot,frameGenDirectOutputSlots> outputSlots_{};
    FrameGenCaptureInbox<CapturePayload,frameGenDirectCaptureSlots> captureInbox_;
    std::deque<size_t> captureQueue_;std::mutex mutex_;std::condition_variable queueCv_;
    std::deque<PreparedOutput> prepared_;
    std::deque<PresentFeedback> feedback_;
    std::thread presenter_,nativeWorker_;
    std::deque<size_t> nativeQueue_;
    EGLConfig sharedConfig_=nullptr;
    FrameGenerationPresenter presentation_;
    std::atomic<uint64_t> displayedLogical_{0};
    std::atomic<uint64_t> admissionSkipped_{0},superseded_{0},nativeCopies_{0},nativeInputDrops_{0},contentAgeMaxNs_{0},nativeGpuMaxNs_{0};
    std::atomic<uint64_t> missingPresentFence_{0}, signaledNoTimestamp_{0}, gpuLate_{0}, queueExpired_{0};
    // Cadence counters protected by mutex_, exact fence timestamps only.
    uint64_t lastFenceNs_=0,gapSum_=0,gapMin_=0,gapMax_=0,lateSum_=0;
    unsigned gapCount_=0,confirmedNative_=0,confirmedSynthetic_=0,lateCount_=0,duplicatePresent_=0;
    std::set<uint64_t> recentPresentTimes_;
    GLuint sampleProgram_=0,sampleTexture_=0,samplePbo_=0;
    GLsync sampleFence_=nullptr;
    uint64_t lastSampleNs_=0;
    unsigned pairVersion_=0;
    std::atomic<bool> ready_{false},active_{false},failed_{false},stopping_{false};
    bool displayedMetricRegistered_=false;
    FrameGenerationGpuTimers gpuTimers_;
    std::unique_ptr<FrameGenState> generator_;GLuint readFbo_=0;uint64_t previousTimestamp_=0,lastMetricNs_=0;
    std::atomic<uint64_t> sourceObserved_{0},sourceCaptured_{0},generatedCommands_{0},generatedSubmitted_{0},submitted_{0},surfacePresented_{0};
    std::atomic<uint64_t> droppedCapture_{0},droppedDeadline_{0},droppedOutputRing_{0},repeatedSlots_{0};
    uint64_t lastSourceCount_=0,lastCapturedCount_=0,lastGeneratedCount_=0,lastGeneratedSubmittedCount_=0,lastSubmittedCount_=0,lastPresentedCount_=0;
    bool surfaceVisible_=false;int lastOutputSlot_=-1;
    std::atomic<uint64_t> latestCaptureNs_{0};
    std::atomic<uint64_t> playbackDelayNs_{160000000},lastCompletionNs_{0},sourceSwapPeriodNs_{33333333},sourceSwapSampleNs_{33333333},nativeCapturePeriodNs_{33333333};
    std::atomic<unsigned> timelineReanchors_{0};
    uint64_t previousSwapTimestamp_=0;
    std::atomic<uint64_t> outputBackpressure_{0},gpuCompleted_{0},syntheticGpuCompleted_{0};
    std::atomic<uint64_t> gpuAdmissionLimited_{0},directAhbFrames_{0},stagedAhbFrames_{0};
    std::atomic<uint64_t> nativeReserveBlocked_{0},outputRingFull_{0};
    std::atomic<unsigned> nativeBusyHigh_{0};
    std::atomic<unsigned> syntheticFlightHigh_{0};
    bool directAhb_=false;
    std::atomic<uint64_t> captureFencePending_{0},captureAgeDrops_{0},captureWaitMax_{0},gpuCompleteMax_{0},retimed_{0},layerBypass_{0};
    std::atomic<unsigned> captureHighWater_{0},outputHighWater_{0},preparedHighWater_{0};
    uint64_t currentPairTimestamp_=0,currentLogical_=0;
    template<class T>static void atomicMax(std::atomic<T>& out,T value){T old=out.load();while(old<value&&!out.compare_exchange_weak(old,value)){} }


    struct CpuProbe {
        std::atomic<uint64_t>& maximum;uint64_t started=nowNs();
        ~CpuProbe(){atomicMax(maximum,nowNs()-started);}
    };
    void setFailure(const char* reason){
        if(!failed_.exchange(true))__android_log_print(ANDROID_LOG_ERROR,"VirtualFrameGenDirect","backend failed: %s",reason);
        ready_=false;queueCv_.notify_all();
    }
    template<class T>T eglProc(const char* name){return reinterpret_cast<T>(eglGetProcAddress(name));}
    bool loadEgl(){
        createImage_=eglProc<CreateImage>("eglCreateImageKHR");destroyImage_=eglProc<DestroyImage>("eglDestroyImageKHR");
        createSync_=eglProc<CreateSync>("eglCreateSyncKHR");destroySync_=eglProc<DestroySync>("eglDestroySyncKHR");
        clientWaitSync_=eglProc<ClientWaitSync>("eglClientWaitSyncKHR");dupNativeFence_=eglProc<DupNativeFence>("eglDupNativeFenceFDANDROID");
        getNativeClientBuffer_=eglProc<GetNativeClientBuffer>("eglGetNativeClientBufferANDROID");
        imageTargetTexture_=eglProc<ImageTargetTexture>("glEGLImageTargetTexture2DOES");
        const bool okay=createImage_&&destroyImage_&&createSync_&&destroySync_&&clientWaitSync_&&dupNativeFence_&&getNativeClientBuffer_&&imageTargetTexture_;
        if(!okay)__android_log_print(ANDROID_LOG_ERROR,"VirtualFrameGenDirect",
            "EGL sharing/sync unavailable: createImage=%d destroyImage=%d createSync=%d destroySync=%d wait=%d nativeFenceExport=%d nativeBuffer=%d imageTarget=%d extensions=%s",
            createImage_!=nullptr,destroyImage_!=nullptr,createSync_!=nullptr,destroySync_!=nullptr,
            clientWaitSync_!=nullptr,dupNativeFence_!=nullptr,getNativeClientBuffer_!=nullptr,imageTargetTexture_!=nullptr,
            eglQueryString(display_,EGL_EXTENSIONS)?eglQueryString(display_,EGL_EXTENSIONS):"<none>");
        return okay;
    }
    EGLConfig workerConfig(){
        EGLint configId=0;if(!eglQueryContext(display_,parent_,EGL_CONFIG_ID,&configId))return config_;
        EGLint count=0;eglGetConfigs(display_,nullptr,0,&count);if(count<=0)return config_;
        std::vector<EGLConfig> configs(static_cast<size_t>(count),EGL_NO_CONFIG_KHR);eglGetConfigs(display_,configs.data(),count,&count);
        EGLConfig fallback=config_;
        for(EGLint i=0;i<count;++i){EGLint id=0,surfaces=0,renderable=0;
            eglGetConfigAttrib(display_,configs[size_t(i)],EGL_CONFIG_ID,&id);
            eglGetConfigAttrib(display_,configs[size_t(i)],EGL_SURFACE_TYPE,&surfaces);
            eglGetConfigAttrib(display_,configs[size_t(i)],EGL_RENDERABLE_TYPE,&renderable);
            if (!(surfaces & EGL_PBUFFER_BIT) || !(renderable & EGL_OPENGL_ES3_BIT_KHR)) continue;
            if (id == configId) return configs[size_t(i)];
            fallback = configs[size_t(i)];
        }
        return fallback;
    }
    bool makeWorkerCurrent(bool share=false){
        EGLConfig cfg=workerConfig();sharedConfig_=cfg;
        const EGLint contextAttrs[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
        AHardwareBuffer_Desc desc{};desc.width=uint32_t(width_);desc.height=uint32_t(height_);desc.layers=1;
        desc.format=AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
        desc.usage=AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT|AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
        char legacy[PROP_VALUE_MAX]{};__system_property_get("debug.rgt.fg.shared_capture",legacy);
        const bool supportCaptureImage = surfaceControlApi.isBufferSupported(&desc) == 1;
        // ES1 is never asked to share an ES3 share group. Only an image and
        // producer/reader fences cross the client-version boundary.
        if (sourceGles1_ && share) return false;
        legacyCaptureImages_=supportCaptureImage;
        isolatedContext_ = sourceGles1_ || (sourceGles3_ && !share && legacy[0] != '1' && supportCaptureImage);
        workerContext_=eglCreateContext(display_,cfg,isolatedContext_?EGL_NO_CONTEXT:parent_,contextAttrs);
        if(workerContext_==EGL_NO_CONTEXT&&isolatedContext_&&!sourceGles1_){
            isolatedContext_=false;workerContext_=eglCreateContext(display_,cfg,parent_,contextAttrs);
        }
        if(workerContext_==EGL_NO_CONTEXT)return false;
        const EGLint pbufferAttrs[]={EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE};
        workerSurface_=eglCreatePbufferSurface(display_,cfg,pbufferAttrs);
        if(workerSurface_==EGL_NO_SURFACE){
            const char* ext=eglQueryString(display_,EGL_EXTENSIONS);
            if(!ext||!strstr(ext,"EGL_KHR_surfaceless_context")){__android_log_print(ANDROID_LOG_ERROR,"VirtualFrameGenDirect","eglCreatePbufferSurface failed EGL error=0x%x; no surfaceless context extension",eglGetError());return false;}
        }
        if(eglMakeCurrent(display_,workerSurface_,workerSurface_,workerContext_)!=EGL_TRUE){__android_log_print(ANDROID_LOG_ERROR,"VirtualFrameGenDirect","eglMakeCurrent(worker) failed EGL error=0x%x",eglGetError());return false;}
        return true;
    }
    bool createLayer(){
        if(!loadSurfaceControlApi())return false;
        if(!loadEgl())return false;
        control_=surfaceControlApi.createFromWindow(window_,"RootGameTurbo.FrameGeneration");
        if(!control_){__android_log_print(ANDROID_LOG_ERROR,"VirtualFrameGenDirect","ASurfaceControl_createFromWindow failed");return false;}
        ASurfaceTransaction* tx=surfaceControlApi.transactionCreate();if(!tx){__android_log_print(ANDROID_LOG_ERROR,"VirtualFrameGenDirect","ASurfaceTransaction_create failed");return false;}
        surfaceControlApi.setVisibility(tx,control_,ASURFACE_TRANSACTION_VISIBILITY_HIDE);
        surfaceControlApi.setZOrder(tx,control_,1);surfaceControlApi.transactionApply(tx);surfaceControlApi.transactionDelete(tx);
        return true;
    }
    bool createBuffers(){
        AHardwareBuffer_Desc desc{};desc.width=uint32_t(width_);desc.height=uint32_t(height_);desc.layers=1;
        desc.format=AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
        desc.usage=AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT|AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE|AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
        // AHardwareBuffer_isSupported returns 1 for a supported allocation and 0 otherwise.
        // Some devices cannot scan out this usage combination, so retain the GPU sampled/color
        // usage required by EGL and SurfaceControl while retrying without the optional overlay bit.
        if(surfaceControlApi.isBufferSupported(&desc)==0){
            desc.usage=AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT|AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
            if(surfaceControlApi.isBufferSupported(&desc)==0){
                __android_log_print(ANDROID_LOG_ERROR,"VirtualFrameGenDirect","AHardwareBuffer format unsupported: %ux%u format=%u usage=0x%llx",
                    desc.width,desc.height,desc.format,static_cast<unsigned long long>(desc.usage));
                return false;
            }
        }
        if(isolatedContext_ && (!sourceGles1_ || legacyCaptureImages_)){
            auto captureDesc=desc;captureDesc.usage=AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT|AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
            bool supported=true;
            for(auto& slot:captureSlots_){
                if(surfaceControlApi.allocateBuffer(&captureDesc,&slot.buffer)!=0||!slot.buffer){supported=false;break;}
                const EGLint attrs[]={EGL_IMAGE_PRESERVED_KHR,EGL_TRUE,EGL_NONE};
                slot.image=createImage_(display_,EGL_NO_CONTEXT,EGL_NATIVE_BUFFER_ANDROID,getNativeClientBuffer_(slot.buffer),attrs);
                if(slot.image==EGL_NO_IMAGE_KHR){supported=false;break;}
                glGenTextures(1,&slot.texture);glBindTexture(GL_TEXTURE_2D,slot.texture);
                imageTargetTexture_(GL_TEXTURE_2D,slot.image);
                glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
                if(glGetError()!=GL_NO_ERROR){supported=false;break;}
            }
            if(!supported){
                // Preserve the original shared-context path on drivers that
                // cannot import the capture buffers. No work is in flight yet.
                for(auto& slot:captureSlots_){
                    if(slot.texture)glDeleteTextures(1,&slot.texture);
                    if(slot.image!=EGL_NO_IMAGE_KHR)destroyImage_(display_,slot.image);
                    if(slot.buffer)surfaceControlApi.releaseBuffer(slot.buffer);
                    slot={};
                }
                if(sourceGles1_)legacyCaptureImages_=false;
                else{
                    eglMakeCurrent(display_,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
                    eglDestroyContext(display_,workerContext_);workerContext_=EGL_NO_CONTEXT;
                    if(workerSurface_!=EGL_NO_SURFACE)eglDestroySurface(display_,workerSurface_);workerSurface_=EGL_NO_SURFACE;
                    if(!makeWorkerCurrent(true))return false;
                }
            }
        }
        if(!isolatedContext_)for(auto& slot:captureSlots_){
            glGenTextures(1,&slot.texture);if(!slot.texture||!allocateFrameGenTexture(slot.texture,width_,height_))return false;
        }
        for(auto& slot:outputSlots_){
            int32_t allocation=surfaceControlApi.allocateBuffer(&desc,&slot.buffer);
            if(allocation!=0||!slot.buffer){__android_log_print(ANDROID_LOG_ERROR,"VirtualFrameGenDirect","AHardwareBuffer_allocate failed status=%d slot=%zu",allocation,size_t(&slot-&outputSlots_[0]));return false;}
            EGLClientBuffer client=getNativeClientBuffer_(slot.buffer);if(!client){__android_log_print(ANDROID_LOG_ERROR,"VirtualFrameGenDirect","eglGetNativeClientBufferANDROID returned null");return false;}
            const EGLint attrs[]={EGL_IMAGE_PRESERVED_KHR,EGL_TRUE,EGL_NONE};
            slot.image=createImage_(display_,EGL_NO_CONTEXT,EGL_NATIVE_BUFFER_ANDROID,client,attrs);
            if(slot.image==EGL_NO_IMAGE_KHR){__android_log_print(ANDROID_LOG_ERROR,"VirtualFrameGenDirect","eglCreateImageKHR(AHardwareBuffer) failed EGL error=0x%x",eglGetError());return false;}
            glGenTextures(1,&slot.texture);glBindTexture(GL_TEXTURE_2D,slot.texture);imageTargetTexture_(GL_TEXTURE_2D,slot.image);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
            GLenum error=glGetError();if(error!=GL_NO_ERROR){__android_log_print(ANDROID_LOG_ERROR,"VirtualFrameGenDirect","glEGLImageTargetTexture2DOES failed GL error=0x%x",error);return false;}
        }
        glGenFramebuffers(1,&readFbo_);
        generator_=std::make_unique<FrameGenState>(workerContext_,width_,height_);
        if(!initializeFrameGen(*generator_)){__android_log_print(ANDROID_LOG_ERROR,"VirtualFrameGenDirect","FrameGenState GLES resources/shaders failed GL error=0x%x",glGetError());return false;}
        if(!generator_->offscreen){glGenTextures(1,&generator_->offscreen);if(!allocateFrameGenTexture(generator_->offscreen,width_,height_))return false;}
        // Validate the imported AHB render targets before enabling direct
        // resolve. Keep the original intermediate path as a compatibility
        // fallback and for the unflipped content diagnostic.
        directAhb_=true;
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,generator_->fbo);
        for(auto& slot:outputSlots_){
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,slot.texture,0);
            if(glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE||glGetError()!=GL_NO_ERROR){
                directAhb_=false;break;
            }
        }
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,0,0);
        __android_log_print(ANDROID_LOG_INFO,"VirtualFrameGenDirect","AHB direct resolve=%d; generation GPU priority=normal",directAhb_);
        // Optional asynchronous content diagnostic (32x18 RGBA8; no full-frame
        // readback). Failure disables sampling, never the display backend.
        constexpr const char* diagnostic="#version 300 es\nprecision highp float;uniform sampler2D previousFrame,currentFrame,flowFrame;in vec2 uv;out vec4 color;float dist(vec3 a,vec3 b){return dot(abs(a-b),vec3(.25,.5,.25));}void main(){vec3 a=texture(previousFrame,uv).rgb,b=texture(currentFrame,uv).rgb,g=texture(flowFrame,uv).rgb;color=vec4(dist(a,b),dist(a,g),dist(b,g),1.0);}";
        sampleProgram_=detailedMotionDiagnostics()?program(diagnostic):0;
        if(sampleProgram_){
            glGenTextures(1,&sampleTexture_);
            glGenBuffers(1,&samplePbo_);
            if(!sampleTexture_||!samplePbo_||!allocateFrameGenTexture(sampleTexture_,32,18)){
                glDeleteProgram(sampleProgram_);sampleProgram_=0;
            }else{
                glBindBuffer(GL_PIXEL_PACK_BUFFER,samplePbo_);
                glBufferData(GL_PIXEL_PACK_BUFFER,32*18*4,nullptr,GL_STREAM_READ);
                glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
                if(glGetError()!=GL_NO_ERROR){glDeleteProgram(sampleProgram_);sampleProgram_=0;}
            }
        }
        return true;
    }
    bool copyTexture(GLuint source,GLuint target){
        glBindFramebuffer(GL_READ_FRAMEBUFFER,readFbo_);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,source,0);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,generator_->fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,target,0);
        if(glCheckFramebufferStatus(GL_READ_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE||
           glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)return false;
        glBlitFramebuffer(0,0,width_,height_,0,0,width_,height_,GL_COLOR_BUFFER_BIT,GL_NEAREST);
        return glGetError()==GL_NO_ERROR;
    }
    bool copyToOutput(GLuint source,GLuint target){
        glBindFramebuffer(GL_READ_FRAMEBUFFER,readFbo_);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,source,0);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,generator_->fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,target,0);
        if(glCheckFramebufferStatus(GL_READ_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE||
           glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)return false;
        // GLES texture/FBO coordinates start at the lower-left, while an Android
        // HardwareBuffer consumed by SurfaceFlinger is interpreted from the top-left.
        // Flip only at the independent display handoff; interpolation history remains
        // in GLES coordinates and the in-game path is left unchanged.
        glBlitFramebuffer(0,height_,width_,0,0,0,width_,height_,GL_COLOR_BUFFER_BIT,GL_NEAREST);
        return glGetError()==GL_NO_ERROR;
    }
    // mutex_ protects each ownership epoch; count a fence completion once,
    // including work retired before it could become a presentation candidate.
    // Both reader contexts share regular ES3 textures. A fence gates
    // use of the uploaded image just as for direct producer captures.
    bool uploadLegacyFrame(DirectCaptureSlot& slot,int index){
        auto& staging=legacyReadbacks_[size_t(index)];
        GLint previous=0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D,&previous);
        bool okay=true;
        if(!slot.readbackTexture){
            glGenTextures(1,&slot.readbackTexture);
            okay=slot.readbackTexture&&allocateFrameGenTexture(slot.readbackTexture,width_,height_);
        }
        if(okay){
            glBindTexture(GL_TEXTURE_2D,slot.readbackTexture);
            glTexSubImage2D(GL_TEXTURE_2D,0,0,0,width_,height_,GL_RGBA,GL_UNSIGNED_BYTE,staging.pixels.get());
            okay=glGetError()==GL_NO_ERROR;
        }
        glBindTexture(GL_TEXTURE_2D,GLuint(previous));
        staging.used.store(false,std::memory_order_release);
        if(!okay)return false;
        slot.fence=createSync_(display_,EGL_SYNC_FENCE_KHR,nullptr);
        if(slot.fence==EGL_NO_SYNC_KHR)return false;
        glFlush();
        if(!legacyReadbackLogged_){
            legacyReadbackLogged_=true;
            __android_log_print(ANDROID_LOG_INFO,"VirtualFrameGenDirect",
                "GLES 1 framebuffer readback uploaded pipeline=%p",static_cast<void*>(this));
        }
        return true;
    }
    void drainCapturesLocked(){
        captureInbox_.drainOrdered([&](size_t index,const CapturePayload& payload){
            auto& slot=captureSlots_[index];slot.fence=payload.fence;slot.timestamp=payload.timestamp;slot.version=payload.version;
            slot.readback=payload.readbackIndex>=0;
            if(slot.readback&&!uploadLegacyFrame(slot,payload.readbackIndex)){
                slot.busy=slot.historyPending=slot.nativePending=false;
                setFailure("GLES 1 framebuffer readback upload/fence failed");
                return;
            }
            frameGenAdmitCapture(captureQueue_,index,[&](size_t old){captureSlots_[old].historyPending=false;++captureAgeDrops_;});
            frameGenAdmitCapture(nativeQueue_,index,[&](size_t old){captureSlots_[old].nativePending=false;++nativeInputDrops_;});
            atomicMax(captureHighWater_,unsigned(captureQueue_.size()));
        },[](const CapturePayload& a,const CapturePayload& b){return a.timestamp<b.timestamp;});
    }
    bool captureFenceReady(EGLSyncKHR fence){return fence!=EGL_NO_SYNC_KHR&&clientWaitSync_(display_,fence,0,0)==EGL_CONDITION_SATISFIED_KHR;}
    void recycleCapturesLocked(){
        for(auto& c:captureSlots_){
            if(!c.busy||c.historyPending||c.nativePending)continue;
            if(!captureFenceReady(c.fence)||(c.reuse!=EGL_NO_SYNC_KHR&&!captureFenceReady(c.reuse))||
               (c.nativeReuse!=EGL_NO_SYNC_KHR&&!captureFenceReady(c.nativeReuse)))continue;
            destroySync_(display_,c.fence);c.fence=EGL_NO_SYNC_KHR;
            if(c.reuse!=EGL_NO_SYNC_KHR)destroySync_(display_,c.reuse);
            if(c.nativeReuse!=EGL_NO_SYNC_KHR)destroySync_(display_,c.nativeReuse);
            c.reuse=c.nativeReuse=EGL_NO_SYNC_KHR;c.busy=false;
        }
    }
    // A separate, optionally high-priority GL context only copies native frames.
    // Its commands and fences never depend on the motion-estimation command queue.
    void nativeLoop(){
        setpriority(PRIO_PROCESS,0,-4); // Optional foreground copy priority; permission failure is harmless.
        EGLContext context=EGL_NO_CONTEXT;EGLSurface surface=EGL_NO_SURFACE;
        const EGLint normal[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
        const EGLint high[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_CONTEXT_PRIORITY_LEVEL_IMG,EGL_CONTEXT_PRIORITY_HIGH_IMG,EGL_NONE};
        const char* extensions=eglQueryString(display_,EGL_EXTENSIONS);
        if(extensions&&strstr(extensions,"EGL_IMG_context_priority"))context=eglCreateContext(display_,sharedConfig_,workerContext_,high);
        if(context==EGL_NO_CONTEXT)context=eglCreateContext(display_,sharedConfig_,workerContext_,normal);
        const EGLint attrs[]={EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE};
        if(context!=EGL_NO_CONTEXT)surface=eglCreatePbufferSurface(display_,sharedConfig_,attrs);
        if(context==EGL_NO_CONTEXT||!eglMakeCurrent(display_,surface,surface,context)){
            setFailure("native copy shared context unavailable");
            if(context!=EGL_NO_CONTEXT)eglDestroyContext(display_,context);
            if(surface!=EGL_NO_SURFACE)eglDestroySurface(display_,surface);return;
        }
        GLuint fbos[2]{};glGenFramebuffers(2,fbos);
        FrameGenerationGpuTimers nativeTimers;
        while(!stopping_&&!failed()){
            size_t index=SIZE_MAX;int output=-1;uint64_t selectedSource=0;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                drainCapturesLocked();recycleCapturesLocked();
                for(auto it=nativeQueue_.begin();it!=nativeQueue_.end();){
                    auto& c=captureSlots_[*it];
                    if(c.version!=frameGenGeneration.load()||c.timestamp+playbackDelayNs_.load()<=nowNs()){
                        c.nativePending=false;it=nativeQueue_.erase(it);++nativeInputDrops_;continue;
                    }
                    if(captureFenceReady(c.fence)){index=*it;selectedSource=c.timestamp;break;}
                    ++it;
                }
                if(index==SIZE_MAX){queueCv_.wait_for(lock,std::chrono::milliseconds(1));continue;}
            }
            output=acquireOutput(false);
            if(output<0){std::unique_lock<std::mutex> lock(mutex_);queueCv_.wait_for(lock,std::chrono::milliseconds(1));continue;}
            // Remove only after reserving output; pending ownership protects the
            // capture texture across producer coalescing and this unlocked blit.
            uint64_t source=0;unsigned version=0;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                auto it=std::find(nativeQueue_.begin(),nativeQueue_.end(),index);
                if(it==nativeQueue_.end()||captureSlots_[index].timestamp!=selectedSource||!captureFenceReady(captureSlots_[index].fence)){outputSlots_[size_t(output)].busy=false;continue;}
                nativeQueue_.erase(it);source=captureSlots_[index].timestamp;version=captureSlots_[index].version;
            }
            const auto started=nowNs();
            glBindFramebuffer(GL_READ_FRAMEBUFFER,fbos[0]);
            glFramebufferTexture2D(GL_READ_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,captureSlots_[index].inputTexture(),0);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fbos[1]);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,outputSlots_[size_t(output)].texture,0);
            if(glCheckFramebufferStatus(GL_READ_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE||glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE){setFailure("native copy framebuffer unavailable");break;}
            nativeTimers.begin(FrameGenerationGpuTimers::NativeCopy);
            glBlitFramebuffer(0,height_,width_,0,0,0,width_,height_,GL_COLOR_BUFFER_BIT,GL_NEAREST);
            nativeTimers.end();
            auto reuse=createSync_(display_,EGL_SYNC_FENCE_KHR,nullptr);glFlush();
            if(reuse==EGL_NO_SYNC_KHR||glGetError()!=GL_NO_ERROR){setFailure("native copy/fence failed");break;}
            {
                std::lock_guard<std::mutex> lock(mutex_);
                captureSlots_[index].nativeReuse=reuse;captureSlots_[index].nativePending=false;
            }
            const auto deadline=frameGenAlignDisplay(source+playbackDelayNs_.load(),outputPeriod(),displayClock_.phase());
            if(!enqueueOutput(output,deadline,false,version,source,source,started))break;
            ++nativeCopies_;
        }
        nativeTimers.release();
        glDeleteFramebuffers(2,fbos);
        eglMakeCurrent(display_,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
        eglDestroyContext(display_,context);if(surface!=EGL_NO_SURFACE)eglDestroySurface(display_,surface);
    }
    void observeOutputGpu(size_t index,uint64_t signal){
        auto& slot=outputSlots_[index];if(slot.gpuObserved)return;
        slot.gpuObserved=true;++gpuCompleted_;if(slot.synthetic)++syntheticGpuCompleted_;
        const auto age=signal>slot.gpuStarted?signal-slot.gpuStarted:0;
        atomicMax(gpuCompleteMax_,age);if(!slot.synthetic)atomicMax(nativeGpuMaxNs_,age);
    }
    void pollOutputFences(){
        std::lock_guard<std::mutex> lock(mutex_);
        for(auto& slot:outputSlots_)if(slot.busy&&slot.releaseNotified&&slot.releaseFence>=0){
            pollfd pfd{slot.releaseFence,POLLIN,0};int result=poll(&pfd,1,0);
            if(result>0&&((pfd.revents&POLLIN)&&!(pfd.revents&POLLERR))){
                // Only an abandoned output's acquire fence measures GPU
                // completion. A compositor release fence measures ownership.
                if(slot.retiredAcquire){
                    auto signal=fenceSignalNs(slot.releaseFence);
                    observeOutputGpu(size_t(&slot-&outputSlots_[0]),signal?signal:nowNs());
                }
                close(slot.releaseFence);slot.releaseFence=-1;slot.releaseNotified=false;slot.retiredAcquire=false;slot.busy=false;
            }else if(result>0&&(pfd.revents&(POLLERR|POLLNVAL))){
                // A broken fence cannot prove safe reuse. Fail back to native
                // rather than leaking slots or overwriting an in-use buffer.
                setFailure("output ownership fence failed");
            }
        }
    }
    int acquireOutput(bool synthetic){
        pollOutputFences();std::lock_guard<std::mutex> lock(mutex_);
        if(failed()||stopping_)return -1;
        if(synthetic){
            const unsigned unfinished=unsigned(std::count_if(outputSlots_.begin(),outputSlots_.end(),
                [](const auto& s){return s.busy&&s.synthetic&&!s.gpuObserved;}));
            if(!frameGenCanSubmitSynthetic(unfinished,frameGenMultiplier())){
                ++gpuAdmissionLimited_;return -2;
            }
            atomicMax(syntheticFlightHigh_,unfinished+1);
        }
        const unsigned free=unsigned(std::count_if(outputSlots_.begin(),outputSlots_.end(),[](const auto& s){return !s.busy;}));
        const unsigned nativeBusy=unsigned(std::count_if(outputSlots_.begin(),outputSlots_.end(),
            [](const auto& s){return s.busy&&!s.synthetic;}));
        // The reserve includes native buffers already in the ring. Requiring
        // the entire reserve to stay empty double-counts native ownership and
        // rejects healthy 30->120 playback around 18/24 occupied buffers.
        const unsigned reserve=frameGenNativeReserve(playbackDelayNs_.load(),nativeCapturePeriodNs_.load(),outputPeriod());
        if(frameGenCanAcquireOutput(free,nativeBusy,reserve,synthetic)){
            for(size_t i=0;i<outputSlots_.size();++i)if(!outputSlots_[i].busy){
                auto& slot=outputSlots_[i];
                slot.busy=true;slot.releaseNotified=false;slot.gpuObserved=false;slot.synthetic=synthetic;slot.retiredAcquire=false;
                atomicMax(outputHighWater_,unsigned(outputSlots_.size()-free+1));
                atomicMax(nativeBusyHigh_,nativeBusy+unsigned(!synthetic));
                return int(i);
            }
        }
        if(!free)++outputRingFull_;else ++nativeReserveBlocked_;
        ++outputBackpressure_;return -1;
    }
    static void transactionComplete(void* opaque,ASurfaceTransactionStats* stats){
        std::unique_ptr<DirectCompleteContext> context(static_cast<DirectCompleteContext*>(opaque));
        auto self = context->pipeline.lock();
        if (!self || self->stopping_.load() || self->failed()) return;
        self->lastCompletionNs_=nowNs();
        int presentFence = surfaceControlApi.getPresentFence(stats);
        self->enqueueFeedback(presentFence,context->deadline,context->synthetic);
        if (context->previousSlot < 0) return;
        int release;
        {
            std::lock_guard<std::mutex> lock(self->mutex_);
            if (!self->control_) return;
            release = surfaceControlApi.getPreviousReleaseFence(stats, self->control_);
        }
        self->markPreviousReleased(context->previousSlot, release);
    }
    static void bufferReleased(void* opaque,int releaseFence){
        std::unique_ptr<DirectReleaseContext> context(static_cast<DirectReleaseContext*>(opaque));
        if(auto self=context->pipeline.lock())self->markReleased(context->slot,releaseFence);else if(releaseFence>=0)close(releaseFence);
    }
    void retirePrepared(const PreparedOutput& frame){
        // GPU may still write the abandoned buffer. Recycle only after its
        // acquire fence signals; never return an in-flight image to the ring.
        std::lock_guard<std::mutex> lock(mutex_);
        auto& slot=outputSlots_[size_t(frame.slot)];
        slot.releaseFence=frame.fence;slot.releaseNotified=true;slot.retiredAcquire=true;
        if(frame.fence<0){slot.busy=false;slot.releaseNotified=false;}
    }
    bool enqueueOutput(int slotIndex,uint64_t deadline,bool synthetic,unsigned version,uint64_t source,uint64_t logical,uint64_t gpuStarted){
        const EGLint attrs[]={EGL_SYNC_NATIVE_FENCE_FD_ANDROID,EGL_NO_NATIVE_FENCE_FD_ANDROID,EGL_NONE};
        auto fence=createSync_(display_,EGL_SYNC_NATIVE_FENCE_ANDROID,attrs);
        if(fence==EGL_NO_SYNC_KHR){setFailure("output fence creation failed");return false;}
        glFlush();int fd=dupNativeFence_(display_,fence);destroySync_(display_,fence);
        if(fd<0){setFailure("output fence export failed");return false;}
        PreparedOutput f;f.slot=slotIndex;f.fence=fd;f.deadline=deadline;f.version=version;
        f.synthetic=synthetic;f.source=source;f.logical=logical;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto& slot=outputSlots_[size_t(slotIndex)];slot.synthetic=synthetic;slot.gpuStarted=gpuStarted;
            prepared_.push_back(f);atomicMax(preparedHighWater_,unsigned(prepared_.size()));
        }
        queueCv_.notify_all();return true;
    }
    bool queuePrepared(int slot,uint64_t deadline,bool generated,unsigned version,bool direct,uint64_t started){
        if(!direct){
            gpuTimers_.begin(FrameGenerationGpuTimers::OutputCopy);
            const bool copied=copyToOutput(generator_->offscreen,outputSlots_[size_t(slot)].texture);
            gpuTimers_.end();
            if(!copied){setFailure("output copy failed");return false;}
        }
        if(!enqueueOutput(slot,deadline,generated,version,currentPairTimestamp_,currentLogical_,started))return false;
        if(direct)++directAhbFrames_;else ++stagedAhbFrames_;
        return true;
    }
    bool publishPrepared(const PreparedOutput& frame){
        const int slotIndex=frame.slot,acquire=frame.fence;
        const uint64_t desiredNs=frame.deadline;
        const bool generatedCandidate=frame.synthetic;
        auto& slot=outputSlots_[size_t(slotIndex)];
        ASurfaceTransaction* tx=surfaceControlApi.transactionCreate();if(!tx){retirePrepared(frame);setFailure("SurfaceControl transaction allocation failed");return false;}
        auto* complete=new(std::nothrow) DirectCompleteContext{weak_from_this(),surfaceControlApi.setBufferWithRelease?-1:lastOutputSlot_,desiredNs,generatedCandidate};
        auto* release=surfaceControlApi.setBufferWithRelease
            ? new(std::nothrow) DirectReleaseContext{weak_from_this(),size_t(slotIndex)} : nullptr;
        if(!complete||(surfaceControlApi.setBufferWithRelease&&!release)){
            delete complete;delete release;surfaceControlApi.transactionDelete(tx);retirePrepared(frame);setFailure("transaction callback allocation failed");return false;
        }
        if(surfaceControlApi.setBufferWithRelease){
            surfaceControlApi.setBufferWithRelease(tx,control_,slot.buffer,acquire,release,&DirectFrameGen::bufferReleased);
        }else{
            surfaceControlApi.setBuffer(tx,control_,slot.buffer,acquire);
        }
        surfaceControlApi.setDesiredPresentTime(tx, int64_t(desiredNs));
        const float ceiling=virtualFrameGenDisplayCeilingHz();
        const float vote=std::min(ceiling>0.f?ceiling:float(1e9/outputPeriod()),float(1e9/std::max<uint64_t>(1,sourceSwapPeriodNs_.load()))*std::max(1,frameGenMultiplier()));
        if(surfaceControlApi.setFrameRate&&std::abs(vote-lastRateVote_)>1.f){surfaceControlApi.setFrameRate(tx,control_,vote,0);lastRateVote_=vote;}
        if(!surfaceVisible_){lastCompletionNs_=nowNs();surfaceControlApi.setVisibility(tx,control_,ASURFACE_TRANSACTION_VISIBILITY_SHOW);}
        if(!surfaceControlApi.setBufferWithRelease)lastOutputSlot_=slotIndex;
        surfaceControlApi.setOnComplete(tx,complete,&DirectFrameGen::transactionComplete);
        surfaceControlApi.transactionApply(tx);surfaceControlApi.transactionDelete(tx);
        if(desiredNs>frame.logical)atomicMax(contentAgeMaxNs_,desiredNs-frame.logical);
        surfaceVisible_=true;active_=true;submitted_.fetch_add(1);
        if(generatedCandidate)generatedSubmitted_.fetch_add(1);
        return true;
    }
    bool candidate(uint64_t deadline, float phase, bool generated) {
        // Never spend GPU time on obsolete output or queue work far ahead.
        const auto admissionNow=nowNs();
        if(!frameGenCanAdmit(deadline,admissionNow,currentLogical_,displayedLogical_.load())){
            if(deadline<=admissionNow){++queueExpired_;++droppedDeadline_;}
            ++admissionSkipped_;return false;
        }
        // Output-ring pressure must never stall capture/history estimation.
        // A later source pair can use the next free slot while this phase is
        // abandoned before issuing any GPU work.
        const int slot=acquireOutput(generated);
        if(slot<0){++admissionSkipped_;if(slot==-1)++droppedOutputRing_;return false;}
        const auto started=nowNs();
        const bool direct=generated&&directAhb_&&!detailedMotionDiagnostics();
        if(generated)drawFrameGen(*generator_,phase,
            direct?outputSlots_[size_t(slot)].texture:generator_->offscreen,direct,&gpuTimers_);
        else if(!copyTexture(generator_->frames[generator_->write],generator_->offscreen)){
            setFailure("native endpoint copy failed");return false;
        }
        if (glGetError() != GL_NO_ERROR || generator_->renderError!=GL_NO_ERROR) {
            { std::lock_guard<std::mutex> lock(mutex_); outputSlots_[size_t(slot)].busy=false; }
            setFailure("frame generation shader failed");
            return false;
        }
        if (generated) generatedCommands_.fetch_add(1);
        if (!queuePrepared(slot,deadline,generated,pairVersion_,direct,started)) return false;

        if(generated&&!direct) sampleMotion();
        return true;
    }
    void sampleMotion(){
        if(!detailedMotionDiagnostics()||!sampleProgram_||sampleFence_||nowNs()-lastSampleNs_<2000000000ULL)return;
        lastSampleNs_=nowNs();
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,generator_->fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,sampleTexture_,0);
        glBindFramebuffer(GL_READ_FRAMEBUFFER,generator_->fbo);
        if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)return;
        glViewport(0,0,32,18);glUseProgram(sampleProgram_);glBindVertexArray(generator_->vao);
        glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,generator_->frames[1-generator_->write]);
        glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,generator_->frames[generator_->write]);
        glActiveTexture(GL_TEXTURE2);glBindTexture(GL_TEXTURE_2D,generator_->offscreen);
        glDrawArrays(GL_TRIANGLES,0,3);
        glBindBuffer(GL_PIXEL_PACK_BUFFER,samplePbo_);
        glReadPixels(0,0,32,18,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
        glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
        if(glGetError()==GL_NO_ERROR){sampleFence_=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);glFlush();}
        if(!sampleFence_) { glGetError(); glDeleteProgram(sampleProgram_);sampleProgram_=0; }
    }
    void pollMotionSample(){
        if(!sampleFence_)return;
        const GLenum status=glClientWaitSync(sampleFence_,0,0);
        if(status==GL_TIMEOUT_EXPIRED)return;
        glDeleteSync(sampleFence_);sampleFence_=nullptr;
        if(status==GL_WAIT_FAILED)return;
        glBindBuffer(GL_PIXEL_PACK_BUFFER,samplePbo_);
        const auto* data=static_cast<const uint8_t*>(glMapBufferRange(GL_PIXEL_PACK_BUFFER,0,32*18*4,GL_MAP_READ_BIT));
        if(data){
            unsigned changed=0,distinct=0,nearOld=0,nearNew=0;
            for(unsigned i=0;i<32*18;++i){
                if(data[4*i]<8)continue;
                ++changed;
                if(data[4*i+1]>=5&&data[4*i+2]>=5)++distinct;
                if(data[4*i+1]<5)++nearOld;
                if(data[4*i+2]<5)++nearNew;
            }
            __android_log_print(ANDROID_LOG_INFO,"VirtualFrameGenMotion",
                "sampled=576 changed=%u distinctFromBoth=%u nearPrevious=%u nearCurrent=%u intermediateRatio=%.2f",
                changed,distinct,nearOld,nearNew,changed?double(distinct)/changed:0.0);
            glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
        }
        glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
    }
    void pollFeedback(){
        bool confirmed=false;
        std::lock_guard<std::mutex> lock(mutex_);
        for(auto it=feedback_.begin();it!=feedback_.end();){
            pollfd pfd{it->fence,POLLIN,0};
            const int status=poll(&pfd,1,0);
            if(status<=0&&nowNs()-it->received<500000000ULL){++it;continue;}
            const uint64_t signal=status>0&&(pfd.revents&POLLIN)&&!(pfd.revents&POLLERR)?fenceSignalNs(it->fence):0;
            close(it->fence);
            if(signal){
                if(recentPresentTimes_.insert(signal).second){
                    while(recentPresentTimes_.size()>256)recentPresentTimes_.erase(recentPresentTimes_.begin());
                    ++surfacePresented_;confirmed=true;
                    if(it->synthetic)++confirmedSynthetic_;else ++confirmedNative_;
                    if(lastFenceNs_&&signal>lastFenceNs_){
                        const uint64_t gap=signal-lastFenceNs_;
                        gapSum_+=gap;gapMin_=gapCount_?std::min(gapMin_,gap):gap;
                        gapMax_=std::max(gapMax_,gap);++gapCount_;
                    }
                    lastFenceNs_=std::max(lastFenceNs_,signal);
                    if(signal>it->deadline){lateSum_+=signal-it->deadline;++lateCount_;}
                }else ++duplicatePresent_;
            }else if(status>0&&(pfd.revents&POLLIN)&&!(pfd.revents&POLLERR))++signaledNoTimestamp_;
            else ++missingPresentFence_;
            it=feedback_.erase(it);
        }
        if(confirmed&&surfaceVisible_&&!displayedMetricRegistered_){
            setVirtualFrameGenDisplayedSourceActive(true);displayedMetricRegistered_=true;
        }
    }
    void revealNative(){
        if(!surfaceVisible_)return;
        auto* tx=surfaceControlApi.transactionCreate();
        if(!tx)return;
        surfaceControlApi.setVisibility(tx,control_,ASURFACE_TRANSACTION_VISIBILITY_HIDE);
        surfaceControlApi.transactionApply(tx);surfaceControlApi.transactionDelete(tx);
        surfaceVisible_=false;active_=false;++layerBypass_;
        if(displayedMetricRegistered_){setVirtualFrameGenDisplayedSourceActive(false);displayedMetricRegistered_=false;}
    }
    void pollPreparedGpu(){
        std::lock_guard<std::mutex> lock(mutex_);
        for(auto& f:prepared_){
            if(f.readyAt)continue;
            pollfd fd{f.fence,POLLIN,0};
            if(poll(&fd,1,0)>0&&(fd.revents&POLLIN)&&!(fd.revents&POLLERR)){
                f.readyAt=fenceSignalNs(f.fence);if(!f.readyAt)f.readyAt=nowNs();
                if(f.readyAt>f.deadline)++gpuLate_;
                observeOutputGpu(size_t(f.slot),f.readyAt);
            }
        }
    }
    void presentLoop(){
        setpriority(PRIO_PROCESS,0,-4);
        uint64_t lastOutputDeadline=0;
        while(!stopping_&&!failed()){
            pollFeedback();pollOutputFences();pollPreparedGpu();
            const auto now=nowNs(),refresh=outputPeriod();
            const auto latest=latestCaptureNs_.load();
            // Hide only for stream inactivity/lifecycle, never for an individual
            // late synthetic frame or delayed compositor timing callback.
            if(latest&&now>latest+500000000ULL)revealNative();
            const auto slot=presentation_.slot(now,refresh,displayClock_.phase());
            if(!presentation_.due(now)){
                std::unique_lock<std::mutex> lock(mutex_);queueCv_.wait_for(lock,std::chrono::microseconds(500));continue;
            }
            const auto configuredPeriod=virtualFrameGenConfiguredDisplayPeriod();
            if(configuredPeriod&&!frameGenOutputSlotAllowed(lastOutputDeadline,slot,configuredPeriod)){
                presentation_.finish(displayClock_.phase());continue;
            }
            PreparedOutput selected;std::vector<PreparedOutput> retired;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                std::array<FrameGenReadyFrame,frameGenDirectOutputSlots> frames{};
                for(size_t i=0;i<prepared_.size();++i){
                    const auto& f=prepared_[i];frames[i]={f.logical,f.readyAt!=0,f.version==frameGenGeneration.load(),!f.synthetic};
                }
                const int best=frameGenSelectReady(frames.data(),prepared_.size(),presentation_.cursor(),presentation_.target(playbackDelayNs_.load()));
                if(best>=0)selected=prepared_[size_t(best)];
                const auto cursor=best>=0?selected.logical:presentation_.cursor();
                for(auto it=prepared_.begin();it!=prepared_.end();){
                    if(it->slot==selected.slot){it=prepared_.erase(it);continue;}
                    if(it->version!=frameGenGeneration.load()||it->logical<=cursor){retired.push_back(*it);it=prepared_.erase(it);}
                    else ++it;
                }
            }
            for(auto& f:retired){++superseded_;retirePrepared(f);}
            if(selected.slot>=0){
                selected.deadline=slot;
                if(!publishPrepared(selected))break;
                lastOutputDeadline=slot;
                presentation_.publish(selected.logical);displayedLogical_=selected.logical;
            }
            presentation_.finish(displayClock_.phase());
        }
        revealNative();
        std::lock_guard<std::mutex> lock(mutex_);
        for(auto& f:prepared_)if(f.fence>=0)close(f.fence);prepared_.clear();
        for(auto& f:feedback_)if(f.fence>=0)close(f.fence);feedback_.clear();
    }
    void processFrame(size_t index){
        auto& input=captureSlots_[index];EGLSyncKHR captureFence=EGL_NO_SYNC_KHR;uint64_t timestamp=0;
        {std::lock_guard<std::mutex> lock(mutex_);captureFence=input.fence;timestamp=input.timestamp;}
        if(clientWaitSync_(display_,captureFence,0,0)!=EGL_CONDITION_SATISFIED_KHR){
            // Do not hand an unsynchronized texture back to the producer.
            if(!stopping_.load()&&!failed_.load())setFailure("capture fence wait failed");
            return;
        }
        gpuTimers_.begin(FrameGenerationGpuTimers::HistoryCopy);
        const bool copied=copyTexture(input.inputTexture(), generator_->frames[generator_->write]);
        gpuTimers_.end();
        if (!copied) {
            setFailure("source frame history copy failed");
            return;
        }
        // Only the history blit reads the capture texture. Release it
        // before running expensive flow/resolve commands, not after them.
        EGLSyncKHR reuse=createSync_(display_,EGL_SYNC_FENCE_KHR,nullptr);
        if(reuse==EGL_NO_SYNC_KHR){
            const EGLint error=eglGetError();
            if(!stopping_.load())__android_log_print(ANDROID_LOG_WARN,"VirtualFrameGenDirect","capture reuse fence creation failed eglError=0x%x",error);
            if(!stopping_.load()&&!failed_.load())setFailure("capture buffer reuse fence creation failed");
            return;
        }
        glFlush();
        {std::lock_guard<std::mutex> lock(mutex_);input.reuse=reuse;input.historyPending=false;}
        if(stopping_.load()||failed_.load())return;
        const uint64_t delta = timestamp > previousTimestamp_ ? timestamp - previousTimestamp_ : 0;
        if(delta)nativeCapturePeriodNs_=delta;
        currentPairTimestamp_=timestamp;
        displayPeriodNs_=outputPeriod();timing_.updateDisplay(outputPeriod(),displayClock_.phase());
        const int multiplier = frameGenMultiplier();
        const unsigned version=frameGenGeneration.load();
        if(pairVersion_!=version){timing_.resetCadence();generator_->temporalValid=false;}
        pairVersion_=version;
        if (generator_->history && delta > 0 && delta <= 500000000ULL && multiplier > 1) {
            timing_.beginPair(delta,sourceSwapSampleNs_.load());
            playbackDelayNs_=timing_.playbackDelay();
            const int output=timing_.outputCount(multiplier);
            for(int phase=1;phase<output&&!failed()&&!stopping_.load();++phase){
                currentLogical_=previousTimestamp_+delta*uint64_t(phase)/uint64_t(output);
                const auto deadline=timing_.align(currentLogical_+playbackDelayNs_.load());
                candidate(deadline,float(phase)/output,true);
            }
            if(!generator_->flowReady) generator_->temporalValid=false;
        } else {
            timing_.resetCadence();
            generator_->temporalValid=false;
            // Native endpoints are always copied by the independent context.

        }
        generator_->history = true;
        generator_->write = 1 - generator_->write;
        generator_->flowReady = false;
        previousTimestamp_ = timestamp;
        // GL command ordering protects the ping-pong history and flow textures.
        // Do not wait for all phases before admitting the next source pair.
        glFlush();

    }
    void reportMetrics(){
        const uint64_t now=nowNs();if(!lastMetricNs_){lastMetricNs_=now;lastGeneratedSubmittedCount_=generatedSubmitted_.load();lastPresentedCount_=surfacePresented_.load();return;}
        if(now-lastMetricNs_<1000000000ULL)return;
        double seconds=double(now-lastMetricNs_)/1e9;
        uint64_t source=sourceObserved_.load(),captured=sourceCaptured_.load(),generated=generatedCommands_.load(),generatedSubmitted=generatedSubmitted_.load(),submitted=submitted_.load(),presented=surfacePresented_.load();
        size_t queueDepth=0;{std::lock_guard<std::mutex> lock(mutex_);queueDepth=captureQueue_.size();}
        const int multiplier=std::max(2,frameGenMultiplier());
        recordVirtualFrameGenMetrics(generatedSubmitted-lastGeneratedSubmittedCount_,presented-lastPresentedCount_);
        __android_log_print(ANDROID_LOG_INFO,"VirtualFrameGenDirect",
            "api=GLES pipeline=%p size=%dx%d mode=%s algorithm=Balanced sourceHookFPS=%.1f capturedFPS=%.1f generatedGpuSubmitFPS=%.1f generatedSubmitFPS=%.1f requestedTotalFPS=%.1f submittedFPS=%.1f surfacePresentedFPS=%.1f physicalRefresh=%.1fHz droppedCapture=%llu droppedDeadline=%llu droppedOutputBuffer=%llu queue=%zu x%d",
            static_cast<void*>(this),width_,height_,active_.load()?"DIRECT_ACTIVE":"DIRECT_PREPARING",double(source-lastSourceCount_)/seconds,
            double(captured-lastCapturedCount_)/seconds,
            double(generated-lastGeneratedCount_)/seconds,
            double(generatedSubmitted-lastGeneratedSubmittedCount_)/seconds,
            double(source-lastSourceCount_)/seconds*multiplier,double(submitted-lastSubmittedCount_)/seconds,
            double(presented-lastPresentedCount_)/seconds,double(displayPeriodNs_>0?1e9/double(displayPeriodNs_):0.0),
            static_cast<unsigned long long>(droppedCapture_.load()),static_cast<unsigned long long>(droppedDeadline_.load()),
            static_cast<unsigned long long>(droppedOutputRing_.load()),queueDepth,multiplier);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            __android_log_print(ANDROID_LOG_INFO,"VirtualFrameGenCadence",
                "api=GLES pipeline=%p backend=DIRECT nativeDisplayedFPS=%.1f syntheticDisplayedFPS=%.1f gapAvgMs=%.2f gapMinMs=%.2f gapMaxMs=%.2f lateAvgMs=%.2f exactSamples=%u duplicateFence=%u missingFence=%llu noTimestamp=%llu gpuLate=%llu expired=%llu prepared=%zu",
                static_cast<void*>(this),confirmedNative_/seconds,confirmedSynthetic_/seconds,
                gapCount_?gapSum_/(1e6*gapCount_):-1.0,gapCount_?gapMin_/1e6:-1.0,gapCount_?gapMax_/1e6:-1.0,
                lateCount_?lateSum_/(1e6*lateCount_):0.0,gapCount_,duplicatePresent_,
                (unsigned long long)missingPresentFence_.load(),(unsigned long long)signaledNoTimestamp_.load(),
                (unsigned long long)gpuLate_.load(),(unsigned long long)queueExpired_.load(),prepared_.size());
            gapSum_=gapMin_=gapMax_=lateSum_=0;gapCount_=confirmedNative_=confirmedSynthetic_=lateCount_=duplicatePresent_=0;
        }
        const auto completion=lastCompletionNs_.load();
        const double sourceSamples=std::max<uint64_t>(1,sourceTimingCount_.exchange(0));
        const auto captureAverage=sourceCaptureNs_.exchange(0)/(1e6*sourceSamples);
        const auto paceAverage=sourcePaceNs_.exchange(0)/(1e6*sourceSamples);
        const auto swapAverage=sourceSwapNs_.exchange(0)/(1e6*sourceSamples);
        __android_log_print(ANDROID_LOG_INFO,"VirtualFrameGenPipeline",
            "pipeline=%p captureQueueHigh=%u/%zu outputBusyHigh=%u/%zu preparedHigh=%u captureFencePendingPolls=%llu captureAgeDrops=%llu captureWaitMaxMs=%.2f gpuQueueCompletionMaxMs=%.2f playbackDelayMs=%.2f deadlineRetimed=%llu layerNativeBypass=%llu displayClock=%d actualRefreshHz=%.3f detailedDiagnostics=%d outputBackpressurePolls=%llu completionCallbackAgeMs=%.2f timelineReanchors=%u nativeSwapPeriodMs=%.2f gpuCompleted=%llu syntheticGpuCompleted=%llu nativeCopies=%llu nativeInputDrops=%llu admissionSkipped=%llu superseded=%llu targetContentAgeMaxMs=%.2f nativeCopyGpuMaxMs=%.2f gpuAdmissionLimited=%llu syntheticFlightHigh=%u directAhbFrames=%llu stagedAhbFrames=%llu nativeReserveBlocked=%llu outputRingFull=%llu nativeBusyHigh=%u isolatedContext=%d captureCopyCpuMaxMs=%.2f captureLockSkipped=%llu captureHookCpuMaxMs=%.2f captureInbox=1 sourceCaptureAvgMs=%.2f sourcePaceAvgMs=%.2f sourceSwapAvgMs=%.2f sourceSwapMaxMs=%.2f sourceHookMaxMs=%.2f",
            static_cast<void*>(this),captureHighWater_.exchange(0),captureSlots_.size(),outputHighWater_.exchange(0),outputSlots_.size(),preparedHighWater_.exchange(0),
            (unsigned long long)captureFencePending_.load(),(unsigned long long)captureAgeDrops_.load(),captureWaitMax_.exchange(0)/1e6,gpuCompleteMax_.exchange(0)/1e6,playbackDelayNs_.load()/1e6,
            (unsigned long long)retimed_.load(),(unsigned long long)layerBypass_.load(),displayClock_.source(),1e9/outputPeriod(),detailedMotionDiagnostics(),(unsigned long long)outputBackpressure_.load(),completion?(now>completion?(now-completion)/1e6:0.0):-1.0,timelineReanchors_.load(),sourceSwapPeriodNs_.load()/1e6,(unsigned long long)gpuCompleted_.load(),(unsigned long long)syntheticGpuCompleted_.load(),(unsigned long long)nativeCopies_.load(),(unsigned long long)nativeInputDrops_.load(),(unsigned long long)admissionSkipped_.load(),(unsigned long long)superseded_.load(),contentAgeMaxNs_.exchange(0)/1e6,nativeGpuMaxNs_.exchange(0)/1e6,(unsigned long long)gpuAdmissionLimited_.load(),syntheticFlightHigh_.exchange(0),(unsigned long long)directAhbFrames_.load(),(unsigned long long)stagedAhbFrames_.load(),(unsigned long long)nativeReserveBlocked_.load(),(unsigned long long)outputRingFull_.load(),nativeBusyHigh_.exchange(0),isolatedContext_,captureCopyCpuMax_.exchange(0)/1e6,(unsigned long long)captureLockSkipped_.load(),captureHookCpuMax_.exchange(0)/1e6,captureAverage,paceAverage,swapAverage,sourceSwapMax_.exchange(0)/1e6,sourceHookMax_.exchange(0)/1e6);
        lastSourceCount_=source;lastCapturedCount_=captured;lastGeneratedCount_=generated;lastGeneratedSubmittedCount_=generatedSubmitted;lastSubmittedCount_=submitted;lastPresentedCount_=presented;lastMetricNs_=now;
    }
    void teardownWorker(){
        // A capture that entered before ready_ cleared can still be filling a
        // texture or enqueueing a fence. Wait for it before deleting either.
        std::lock_guard<std::mutex> captureLock(captureMutex_);
        active_ = false;
        if(displayedMetricRegistered_){setVirtualFrameGenDisplayedSourceActive(false);displayedMetricRegistered_=false;}
        if(sampleFence_)glDeleteSync(sampleFence_);
        if(samplePbo_)glDeleteBuffers(1,&samplePbo_);
        if(sampleTexture_)glDeleteTextures(1,&sampleTexture_);
        if(sampleProgram_)glDeleteProgram(sampleProgram_);
        gpuTimers_.release();
        if(generator_){generator_->release();generator_.reset();}
        if(readFbo_)glDeleteFramebuffers(1,&readFbo_);
        captureInbox_.drain([&](size_t,const CapturePayload& payload){if(payload.fence!=EGL_NO_SYNC_KHR)destroySync_(display_,payload.fence);});
        for (auto& slot : captureSlots_) {
            if (slot.fence != EGL_NO_SYNC_KHR) destroySync_(display_, slot.fence);
            if (slot.reuse != EGL_NO_SYNC_KHR) destroySync_(display_, slot.reuse);
            if (slot.nativeReuse != EGL_NO_SYNC_KHR) destroySync_(display_, slot.nativeReuse);
            if (slot.readbackTexture) glDeleteTextures(1, &slot.readbackTexture);
            if (slot.texture) glDeleteTextures(1, &slot.texture);
            if(slot.image!=EGL_NO_IMAGE_KHR)destroyImage_(display_,slot.image);
            if(slot.buffer)surfaceControlApi.releaseBuffer(slot.buffer);
        }
        for (auto& slot : outputSlots_) {
            if (slot.texture) glDeleteTextures(1, &slot.texture);
            if (slot.image != EGL_NO_IMAGE_KHR) destroyImage_(display_, slot.image);
            if (slot.buffer) surfaceControlApi.releaseBuffer(slot.buffer);
        }
        if(workerContext_!=EGL_NO_CONTEXT){eglMakeCurrent(display_,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);eglDestroyContext(display_,workerContext_);workerContext_=EGL_NO_CONTEXT;}
        if(workerSurface_!=EGL_NO_SURFACE){eglDestroySurface(display_,workerSurface_);workerSurface_=EGL_NO_SURFACE;}
        ASurfaceControl* control;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (auto& slot : outputSlots_) {
                if (slot.releaseFence >= 0) close(slot.releaseFence);
            }
            control = control_;
            control_ = nullptr;
        }
        if(control){
            ASurfaceTransaction* tx=surfaceControlApi.transactionCreate();
            if(tx){surfaceControlApi.setVisibility(tx,control,ASURFACE_TRANSACTION_VISIBILITY_HIDE);surfaceControlApi.transactionApply(tx);surfaceControlApi.transactionDelete(tx);}
            surfaceControlApi.releaseControl(control);
        }
        if(window_){ANativeWindow_release(window_);window_=nullptr;}
    }
    void run(){
        // Normal CPU priority; native copy and presentation retain their
        // optional foreground priority. Avoid starving flow submission.
        if(!createLayer()||!makeWorkerCurrent()||!createBuffers()){
            setFailure("SurfaceControl, EGL sharing, native fences, or AHardwareBuffer capability unavailable");
            if(workerContext_!=EGL_NO_CONTEXT&&eglGetCurrentContext()!=workerContext_)eglMakeCurrent(display_,workerSurface_,workerSurface_,workerContext_);
            teardownWorker();return;
        }
        displayClock_.start();
        presenter_=std::thread([this]{presentLoop();});
        nativeWorker_=std::thread([this]{nativeLoop();});
        ready_=true;
        __android_log_print(ANDROID_LOG_INFO,"VirtualFrameGenDirect","GLES independent worker ready pipeline=%p %dx%d output=ASurfaceControl ring=%zu refresh=%.1fHz",static_cast<void*>(this),width_,height_,outputSlots_.size(),displayPeriodNs_>0?1e9/double(displayPeriodNs_):0.0);
        while(!stopping_.load()&&!failed_.load()){
            size_t index=SIZE_MAX;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                queueCv_.wait_for(lock,std::chrono::milliseconds(20),[&]{return stopping_.load()||failed_.load()||!captureQueue_.empty()||captureInbox_.pending();});
                if(stopping_.load()||failed_.load())break;
                drainCapturesLocked();recycleCapturesLocked();
                if(!captureQueue_.empty()){
                    const auto next=captureQueue_.front();auto& input=captureSlots_[next];
                    const auto refresh=outputPeriod();
                    const auto delta=previousTimestamp_&&input.timestamp>previousTimestamp_?input.timestamp-previousTimestamp_:0;
                    const auto count=delta?unsigned(std::clamp<long>(std::lround(double(delta)/refresh),1,std::max(1,frameGenMultiplier()))):1;
                    const auto firstLogical=delta?previousTimestamp_+delta/count:input.timestamp;
                    if(input.version!=frameGenGeneration.load()||input.timestamp+playbackDelayNs_.load()<=nowNs()){
                        input.historyPending=false;captureQueue_.pop_front();++captureAgeDrops_;
                    }else if(clientWaitSync_(display_,input.fence,0,0)==EGL_CONDITION_SATISFIED_KHR){
                        index=next;captureQueue_.pop_front();atomicMax(captureWaitMax_,nowNs()-input.timestamp);
                    }else if(!captureFenceReady(input.fence))++captureFencePending_;
                }
                if(index==SIZE_MAX)queueCv_.wait_for(lock,std::chrono::milliseconds(1));
            }
            pollOutputFences();
            if(index!=SIZE_MAX)processFrame(index);
            gpuTimers_.poll();
            pollMotionSample();if(sampleProgram_)discardDiagnosticErrors();
            reportMetrics();
        }
        ready_=false;queueCv_.notify_all();
        displayClock_.stop();
        if(nativeWorker_.joinable())nativeWorker_.join();
        if(presenter_.joinable())presenter_.join();
        // A worker may have queued a final image after the presenter exited.
        {std::lock_guard<std::mutex> lock(mutex_);for(auto& f:prepared_)if(f.fence>=0)close(f.fence);prepared_.clear();}
        teardownWorker();
    }
};

std::shared_ptr<DirectFrameGen> createDirectFrameGen(EGLDisplay display,EGLConfig config,EGLContext gameContext,
                                                     ANativeWindow* window,int width,int height,int clientVersion,float displayHz){
    if(!window||gameContext==EGL_NO_CONTEXT||width<=0||height<=0||uint64_t(width)*uint64_t(height)>4194304)return nullptr;
    auto pipeline=std::make_shared<DirectFrameGen>(display,config,gameContext,window,width,height,clientVersion,displayHz);
    pipeline->start();return pipeline;
}
bool captureDirectFrameGen(const std::shared_ptr<DirectFrameGen>& pipeline){
    return pipeline&&pipeline->capture();
}
void drainDirectCaptureImports(){
    if(!pendingCaptureImports.load(std::memory_order_relaxed))return;
    auto context=eglGetCurrentContext();std::shared_ptr<CaptureImports> owner;
    {std::unique_lock<std::mutex> lock(registry,std::try_to_lock);if(!lock.owns_lock())return;
     auto it=captureImports.find(context);if(it!=captureImports.end())owner=it->second;}
    if(owner)drainCaptureImports(owner);
}
void recordDirectSourceTiming(const std::shared_ptr<DirectFrameGen>& pipeline,uint64_t capture,uint64_t pace,uint64_t swap,uint64_t hook){
    if(pipeline)pipeline->sourceTiming(capture,pace,swap,hook);
}
bool directFrameGenActive(const std::shared_ptr<DirectFrameGen>& pipeline){return pipeline&&pipeline->active();}
bool directFrameGenFailed(const std::shared_ptr<DirectFrameGen>& pipeline){return pipeline&&pipeline->failed();}
void releaseDirectFrameGen(std::shared_ptr<DirectFrameGen>& pipeline){if(pipeline)pipeline->stop();pipeline.reset();}

void configureFrameGen(int multiplier){
    int level=multiplier==16?16:multiplier==8?8:multiplier==4?4:multiplier==2?2:0;
    int oldLevel=frameGenLevel.exchange(level);
    if(oldLevel!=level)++frameGenGeneration;
}
bool frameGenEnabled(){return frameGenLevel.load()>1;}
int frameGenMultiplier(){return frameGenLevel.load();}
bool prepareFrameGenGles(EGLDisplay display,EGLSurface surface,int outputFrames){
    if(outputFrames<2||!frameGenEnabled())return false;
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
    if(s.version!=version||(s.last&&now-s.last>500000000ull)){s.history=false;s.announced=false;s.temporalValid=false;}
    s.version=version;s.last=now;
    if (copyFrameGenBackBuffer(s.frames[s.write], w, h, true) != GL_NO_ERROR) {
        s.history = false;
        return false;
    }
    if(!s.history){s.history=true;s.write=1-s.write;return false;}
    s.flowReady=false;
    drawFrameGen(s, 1.f / outputFrames);
    if(s.renderError!=GL_NO_ERROR)return false;
    if(!s.announced){s.announced=true;__android_log_print(ANDROID_LOG_INFO,"VirtualFrameGen","OpenGL x%d Balanced motion interpolation active %dx%d flow=%dx%d",outputFrames,w,h,s.flowWidth,s.flowHeight);}
    return true;
}
bool generateOffscreenFrameGles(EGLDisplay display,EGLSurface surface){
    if(frameGenMultiplier()!=2)return false;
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
    if(s.version!=version||(s.last&&now-s.last>500000000ull)){s.history=false;s.announced=false;s.temporalValid=false;}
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
    if(!s.offscreen){glGenTextures(1,&s.offscreen);if(!allocateFrameGenTexture(s.offscreen,w,h)){s.failed=true;__android_log_print(ANDROID_LOG_WARN,"VirtualFrameGen","Offscreen texture allocation failed");return false;}}
    s.flowReady=false;
    drawFrameGen(s,0.5f,s.offscreen);
    if(GLenum error=glGetError();error!=GL_NO_ERROR||s.renderError!=GL_NO_ERROR){s.failed=true;__android_log_print(ANDROID_LOG_WARN,"VirtualFrameGen","Offscreen generation failed GL=0x%x",error);return false;}
    s.write=1-s.write;
    if(!s.announced){s.announced=true;__android_log_print(ANDROID_LOG_INFO,"VirtualFrameGen","OpenGL x2 offscreen generation active %dx%d flow=%dx%d; synthetic frames are computed but not displayed",w,h,s.flowWidth,s.flowHeight);}
    return true;
}
void drawFrameGenGles(EGLSurface surface,float phase){
    std::lock_guard<std::mutex> lock(registry);
    auto found=frameGenStates.find({eglGetCurrentContext(),surface});if(found==frameGenStates.end()||found->second->failed)return;
    Saved saved;drawFrameGen(*found->second,phase);
}
void finishFrameGenGles(EGLDisplay display,EGLSurface surface){
    std::lock_guard<std::mutex> lock(registry);
    auto found=frameGenStates.find({eglGetCurrentContext(),surface});if(found==frameGenStates.end()||found->second->failed)return;
    Saved saved;drawFrameGen(*found->second,1.f);found->second->write=1-found->second->write;
}
void releaseSurface(EGLDisplay,EGLSurface surface){
    std::lock_guard<std::mutex> lock(registry);
    for(auto it=upscaleStates.begin();it!=upscaleStates.end();){
        if(it->first.second!=surface){++it;continue;}
        if(it->first.first==eglGetCurrentContext())it->second->release();
        else retiredUpscaleStates.emplace(it->first.first,std::move(it->second));
        it=upscaleStates.erase(it);
    }
    for(auto it=colorStates.begin();it!=colorStates.end();){
        if(it->first.second!=surface){++it;continue;}
        if(it->first.first==eglGetCurrentContext())it->second->release();
        else retiredColorStates.emplace(it->first.first,std::move(it->second));
        it=colorStates.erase(it);
    }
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
    auto imports=captureImports.find(context);
    if(imports!=captureImports.end()){
        auto& owner=*imports->second;std::lock_guard<std::mutex> ownerLock(owner.mutex);owner.live=false;
        if(eglGetCurrentContext()==context&&!owner.retired.empty())glDeleteTextures(GLsizei(owner.retired.size()),owner.retired.data());
        pendingCaptureImports.fetch_sub(unsigned(owner.retired.size()));owner.retired.clear();captureImports.erase(imports);
    }
    for(auto it=colorStates.begin();it!=colorStates.end();)if(it->first.first==context){if(eglGetCurrentContext()==context)it->second->release();it=colorStates.erase(it);}else ++it;
    for(auto it=upscaleStates.begin();it!=upscaleStates.end();)if(it->first.first==context){if(eglGetCurrentContext()==context)it->second->release();it=upscaleStates.erase(it);}else ++it;
    auto pendingUpscale=retiredUpscaleStates.equal_range(context);for(auto it=pendingUpscale.first;it!=pendingUpscale.second;++it)if(eglGetCurrentContext()==context)it->second->release();retiredUpscaleStates.erase(pendingUpscale.first,pendingUpscale.second);
    auto pendingColor=retiredColorStates.equal_range(context);for(auto it=pendingColor.first;it!=pendingColor.second;++it)if(eglGetCurrentContext()==context)it->second->release();retiredColorStates.erase(pendingColor.first,pendingColor.second);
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
    virtual_blur::Settings options=virtual_blur::settings();
    options.strength=std::isfinite(strength)?std::clamp(strength,0.f,8.f):4.f;
    options.exposureMs=std::isfinite(exposure)?std::clamp(exposure,1.f,50.f):16.667f;
    options.scale=std::clamp(int(scale),1,4);options.timeoutMs=std::clamp(int(timeout),16,250);options.memoryMb=std::clamp(int(memory),8,128);
    options.debug=debug;options.log=log;
    virtual_blur::configureSettings(options);
}
