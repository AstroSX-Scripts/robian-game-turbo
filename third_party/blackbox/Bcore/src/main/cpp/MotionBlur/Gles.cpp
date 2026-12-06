#include "MotionBlur.h"
#include "shaders.h"
#include "UpscaleShaders.h"
#include "../Utils/VirtualScreen.h"
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <EGL/eglext.h>
#include <jni.h>
#include <android/log.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <map>
#include <memory>
#include <mutex>
#include <time.h>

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
    // source has the window's color format; fbo holds it for blit copies.
    GLuint source=0,fbo=0,vao=0,program=0;
    GLint viewport=-1;
    // Copy with glBlitFramebuffer: the window is multisampled, or
    // glCopyTexSubImage2D refused its format.
    bool blit=false;
    bool failed=false;
    bool announced=false;
    void release(){
        if(source)glDeleteTextures(1,&source);
        if(fbo)glDeleteFramebuffers(1,&fbo);
        if(vao)glDeleteVertexArrays(1,&vao);
        if(program)glDeleteProgram(program);
        source=fbo=vao=program=0;
    }
};
using Key=std::pair<EGLContext,EGLSurface>;
std::mutex registry;
// Copying the window framebuffer also resolves its implicit MSAA without
// requiring the window color format to match RGBA8.
GLenum copyBackBuffer(GLuint target, int width, int height, bool gles3) {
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
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, width, height);
    if (gles3 && readBuffer != GL_BACK) glReadBuffer(GLenum(readBuffer));
    glBindFramebuffer(framebufferTarget, GLuint(previousFramebuffer));
    glBindTexture(GL_TEXTURE_2D, GLuint(previousTexture));
    glActiveTexture(GLenum(previousUnit));
    return glGetError();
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
// The vertex shader must use the fragment shader's GLSL ES version to link.
GLuint program(const char* fragment,const char* version="#version 300 es\n") {
    const std::string vertexSource=std::string(version)+"precision highp float;out vec2 uv;void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);uv=p;gl_Position=vec4(p*2.0-1.0,0,1);}";
    GLuint v=shader(GL_VERTEX_SHADER,vertexSource.c_str()),f=shader(GL_FRAGMENT_SHADER,fragment);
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
// Called with the window framebuffer bound for drawing and reading.
bool initializeUpscaleState(UpscaleState& s,int inputWidth,int inputHeight,int mode) {
    s.inputWidth=inputWidth;s.inputHeight=inputHeight;s.mode=mode;
    // glCopyTexSubImage2D needs every texture component in the window, and a
    // multisample resolve needs identical formats: follow the window's.
    GLint red=0,green=0,blue=0,alpha=0,samples=0;
    glGetIntegerv(GL_RED_BITS,&red);glGetIntegerv(GL_GREEN_BITS,&green);glGetIntegerv(GL_BLUE_BITS,&blue);
    glGetIntegerv(GL_ALPHA_BITS,&alpha);glGetIntegerv(GL_SAMPLE_BUFFERS,&samples);
    GLenum internal=GL_RGBA8,format=GL_RGBA,type=GL_UNSIGNED_BYTE;
    if(red==5&&green==6&&blue==5){internal=GL_RGB565;format=GL_RGB;type=GL_UNSIGNED_SHORT_5_6_5;}
    else if(red==10&&green==10&&blue==10&&alpha==2){internal=GL_RGB10_A2;type=GL_UNSIGNED_INT_2_10_10_10_REV;}
    else if(red==8&&green==8&&blue==8&&alpha==0){internal=GL_RGB8;format=GL_RGB;}
    // An sRGB window (Unity in linear color space) copies only into an sRGB
    // texture: a texture copy or a multisample resolve into a linear one is
    // refused (GL_INVALID_OPERATION). Sampling decodes it, the window encodes
    // the upscaled result again.
    GLint encoding=GL_LINEAR;
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER,GL_BACK,GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING,&encoding);
    for(int i=0;i<8&&glGetError()!=GL_NO_ERROR;++i){}
    const bool srgb=encoding==GL_SRGB&&red==8&&green==8&&blue==8;
    if(srgb){internal=GL_SRGB8_ALPHA8;format=GL_RGBA;type=GL_UNSIGNED_BYTE;}
    s.blit=samples>0;
    __android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","GLES window R%dG%dB%dA%d%s samples=%d copy=%s",
                        red,green,blue,alpha,srgb?" sRGB":"",samples,s.blit?"blit":"texture");
    glGenTextures(1,&s.source);
    glBindTexture(GL_TEXTURE_2D,s.source);
    glTexImage2D(GL_TEXTURE_2D,0,GLint(internal),inputWidth,inputHeight,0,format,type,nullptr);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1,&s.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,s.fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.source,0);
    const bool renderable=glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    if(!renderable){glDeleteFramebuffers(1,&s.fbo);s.fbo=0;if(s.blit)return false;}
    glGenVertexArrays(1,&s.vao);
    const char* variant=mode==UpscaleNearest?"#define UPSCALE_NEAREST\n":
        mode==UpscaleSgsrQuality?"#define UPSCALE_SGSR\n#define SGSR_EDGE_DIRECTION\n":"#define UPSCALE_SGSR\n";
    // GLES 3.1 and later gather the four luma texels in one fetch, as upstream SGSR does.
    const char* version=reinterpret_cast<const char*>(glGetString(GL_VERSION));
    int major=0,minor=0;
    const bool gather=mode!=UpscaleNearest&&version&&std::sscanf(version,"OpenGL ES %d.%d",&major,&minor)==2&&
        (major>3||(major==3&&minor>=1));
    if(gather){
        const std::string fragment=std::string(upscaleGatherFragmentHeader)+variant+upscaleFragmentBody;
        s.program=program(fragment.c_str(),"#version 310 es\n");
        if(!s.program)for(int i=0;i<8&&glGetError()!=GL_NO_ERROR;++i){}
    }
    const bool gathered=s.program!=0;
    if(!s.program){
        const std::string fragment=std::string(upscaleFragmentHeader)+variant+upscaleFragmentBody;
        s.program=program(fragment.c_str());
    }
    if(s.program)__android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","GLES upscaler shader %s",
                                     gathered?"ES 3.1 gather":"ES 3.0");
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
    if(copyBackBuffer(state.source,width,height,true)!=GL_NO_ERROR)return;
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
// Copies the bottom-left region of the window into s.source.
GLenum copyUpscaleSource(UpscaleState& s,int width,int height) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER,0);
    GLint readBuffer=GL_BACK;glGetIntegerv(GL_READ_BUFFER,&readBuffer);
    if(readBuffer!=GL_BACK)glReadBuffer(GL_BACK);
    if(s.blit){
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,s.fbo);
        glBlitFramebuffer(0,0,width,height,0,0,width,height,GL_COLOR_BUFFER_BIT,GL_NEAREST);
    }else{
        glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,s.source);
        glCopyTexSubImage2D(GL_TEXTURE_2D,0,0,0,0,0,width,height);
    }
    if(readBuffer!=GL_BACK)glReadBuffer(GLenum(readBuffer));
    return glGetError();
}
bool drawUpscaleGles(EGLDisplay display,EGLSurface surface,int inputWidth,int inputHeight,int mode,bool rotated) {
    if(mode<=UpscaleOff||mode>UpscaleNearest||inputWidth<=0||inputHeight<=0)return false;
    EGLContext context=eglGetCurrentContext();EGLint width=0,height=0;
    if(context==EGL_NO_CONTEXT||eglGetCurrentSurface(EGL_DRAW)!=surface||!currentContextSupportsGles3(display))return false;
    if(!eglQuerySurface(display,surface,EGL_WIDTH,&width)||!eglQuerySurface(display,surface,EGL_HEIGHT,&height)||
       width<=0||height<=0||uint64_t(width)*height>16777216)return false;
    // The window still has the reduced size (for example before the full-size
    // geometry reached the queue): the image already fills it.
    if(width<=inputWidth&&height<=inputHeight){
        static std::atomic<bool> logged{false};
        if(!logged.exchange(true))__android_log_print(ANDROID_LOG_INFO,"VirtualUpscale",
            "GLES upscale skipped: the surface is %dx%d, no larger than the render size %dx%d",width,height,inputWidth,inputHeight);
        return true;
    }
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
        glBindFramebuffer(GL_FRAMEBUFFER,0);
        pointer=std::make_unique<UpscaleState>();
        pointer->failed=!initializeUpscaleState(*pointer,inputWidth,inputHeight,mode);
        if(pointer->failed)__android_log_print(ANDROID_LOG_WARN,"VirtualUpscale","GLES upscaler setup failed mode=%d input=%dx%d",mode,inputWidth,inputHeight);
    }
    UpscaleState& state=*pointer;
    if(state.failed)return false;
    // A multisampled window can only be copied with a blit (a resolve), which
    // reads a pre-rotated window in its stored orientation.
    if(state.blit&&rotated){
        state.failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualUpscale","GLES upscale unavailable: multisampled window may be stored pre-rotated");
        return false;
    }

    // The game rasterized into the bottom-left inputWidth x inputHeight region
    // of the full-size back buffer. Copy it out (resolving window MSAA), then
    // cover the whole buffer with the upscaled image.
    // A refused copy is not retried with a blit: Adreno refuses it for a
    // pre-rotated window (a landscape game on a portrait phone, its buffer
    // stored rotated), and a blit then reads the buffer's own orientation, a
    // rotated region (Stardew Valley showed a corner of its frame, stretched).
    GLenum copied=copyUpscaleSource(state,inputWidth,inputHeight);
    if(copied!=GL_NO_ERROR){
        state.failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualUpscale","GLES back buffer copy failed %dx%d (0x%x)",inputWidth,inputHeight,copied);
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
    for(auto it=states.begin();it!=states.end();){
        if(it->first.second!=surface){++it;continue;}
        if(it->first.first==eglGetCurrentContext())it->second->release();
        else retired.emplace(it->first.first,std::move(it->second));
        it=states.erase(it);
    }
}
void releaseContext(EGLContext context){
    std::lock_guard<std::mutex> lock(registry);
    for(auto it=colorStates.begin();it!=colorStates.end();)if(it->first.first==context){if(eglGetCurrentContext()==context)it->second->release();it=colorStates.erase(it);}else ++it;
    for(auto it=upscaleStates.begin();it!=upscaleStates.end();)if(it->first.first==context){if(eglGetCurrentContext()==context)it->second->release();it=upscaleStates.erase(it);}else ++it;
    auto pendingUpscale=retiredUpscaleStates.equal_range(context);for(auto it=pendingUpscale.first;it!=pendingUpscale.second;++it)if(eglGetCurrentContext()==context)it->second->release();retiredUpscaleStates.erase(pendingUpscale.first,pendingUpscale.second);
    auto pendingColor=retiredColorStates.equal_range(context);for(auto it=pendingColor.first;it!=pendingColor.second;++it)if(eglGetCurrentContext()==context)it->second->release();retiredColorStates.erase(pendingColor.first,pendingColor.second);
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

