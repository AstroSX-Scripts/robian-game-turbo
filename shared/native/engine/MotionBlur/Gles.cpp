#include "MotionBlur.h"
#include "shaders.h"
#include "UpscaleShaders.h"
#include "FxaaShaders.h"
#include "SmaaShaders.h"
#include "FrameBlendShaders.h"
#include "SmaaTextures.h"
#include "../VirtualScreen.h"
#include "../Engine.h"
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
// Anti-aliasing programs and textures, and for passes into a texture its
// target. FXAA is one pass; SMAA writes edges, then blending weights, then
// blends the neighborhood into the target.
struct AntiAliasPass {
    GLuint texture=0,fbo=0;
    int width=0,height=0;
    // The target texture cannot be made: nothing works.
    bool failed=false;
    GLuint fxaaProgram=0;GLint fxaaParams=-1,fxaaSize=-1,fxaaDecode=-1;
    bool fxaaFailed=false;
    GLuint smaaPrograms[3]{};GLint smaaMetrics[3]{-1,-1,-1},smaaParams[3]{-1,-1,-1};
    GLuint edges=0,blend=0,edgesFbo=0,blendFbo=0,area=0,search=0;
    int smaaWidth=0,smaaHeight=0;
    bool smaaFailed=false;
    // The mode last logged as active.
    int announced=AntiAliasOff;
    void release(){
        if(texture)glDeleteTextures(1,&texture);
        if(fbo)glDeleteFramebuffers(1,&fbo);
        if(fxaaProgram)glDeleteProgram(fxaaProgram);
        for(GLuint& program:smaaPrograms)if(program){glDeleteProgram(program);program=0;}
        for(GLuint* t:{&edges,&blend,&area,&search})if(*t){glDeleteTextures(1,t);*t=0;}
        for(GLuint* f:{&edgesFbo,&blendFbo})if(*f){glDeleteFramebuffers(1,f);*f=0;}
        texture=fbo=fxaaProgram=0;width=height=smaaWidth=smaaHeight=0;
    }
};
// The window's color format, kept to make textures it can be copied into.
struct ColorFormat {
    GLenum internal=GL_RGBA8,format=GL_RGBA,type=GL_UNSIGNED_BYTE;
    bool srgb=false;
};
struct UpscaleState {
    int inputWidth=0,inputHeight=0,mode=UpscaleOff;
    ColorFormat color;
    // Anti-aliasing of the input before it is upscaled.
    AntiAliasPass antiAlias;
    // source has the window's color format; fbo holds it for blit copies.
    GLuint source=0,fbo=0,vao=0,program=0;
    // Depth and stencil of a redirect.
    GLuint depth=0;
    GLint viewport=-1;
    // Copy with glBlitFramebuffer: the window is multisampled, or
    // glCopyTexSubImage2D refused its format.
    bool blit=false;
    // The game renders into fbo in place of the window (see upscaleRedirectGles):
    // nothing is copied from the window.
    bool redirect=false;
    bool failed=false;
    bool announced=false;
    void release(){
        if(source)glDeleteTextures(1,&source);
        if(fbo)glDeleteFramebuffers(1,&fbo);
        if(depth)glDeleteRenderbuffers(1,&depth);
        if(vao)glDeleteVertexArrays(1,&vao);
        if(program)glDeleteProgram(program);
        source=fbo=depth=vao=program=0;
        antiAlias.release();
    }
};
// Anti-aliasing of a window that is not upscaled: the back buffer is copied to source.
struct AntiAliasState {
    int width=0,height=0;
    ColorFormat color;
    GLuint source=0,copyFbo=0,vao=0;
    bool blit=false,failed=false,announced=false;
    AntiAliasPass pass;
    void release(){
        if(source)glDeleteTextures(1,&source);
        if(copyFbo)glDeleteFramebuffers(1,&copyFbo);
        if(vao)glDeleteVertexArrays(1,&vao);
        source=copyFbo=vao=0;
        pass.release();
    }
};
// Frame blending of a window: the back buffer is copied to source and blended
// into the history, which ping-pongs between two textures.
struct BlendState {
    int width=0,height=0;
    ColorFormat color;
    GLuint source=0,copyFbo=0,vao=0,program=0;
    GLuint history[2]{},historyFbo[2]{};
    GLint weight=-1;
    // The history texture holding the latest blend.
    int current=0;
    uint64_t last=0;
    unsigned version=0;
    bool blit=false,valid=false,failed=false,announced=false;
    void release(){
        if(source)glDeleteTextures(1,&source);
        if(copyFbo)glDeleteFramebuffers(1,&copyFbo);
        if(vao)glDeleteVertexArrays(1,&vao);
        if(program)glDeleteProgram(program);
        glDeleteTextures(2,history);glDeleteFramebuffers(2,historyFbo);
        source=copyFbo=vao=program=0;
        history[0]=history[1]=historyFbo[0]=historyFbo[1]=0;
        valid=false;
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
std::map<Key,std::unique_ptr<AntiAliasState>> antiAliasStates;
std::multimap<EGLContext,std::unique_ptr<AntiAliasState>> retiredAntiAliasStates;
std::map<Key,std::unique_ptr<BlendState>> blendStates;
std::multimap<EGLContext,std::unique_ptr<BlendState>> retiredBlendStates;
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
// The window's color format, read with the window bound: a copy into the
// source texture, a multisample resolve and a redirect must all match it.
struct WindowFormat {
    GLenum internal=GL_RGBA8,format=GL_RGBA,type=GL_UNSIGNED_BYTE;
    GLint samples=0;
    bool srgb=false;
};
WindowFormat windowFormat() {
    WindowFormat f;
    GLint red=0,green=0,blue=0,alpha=0,sampleBuffers=0;
    glGetIntegerv(GL_RED_BITS,&red);glGetIntegerv(GL_GREEN_BITS,&green);glGetIntegerv(GL_BLUE_BITS,&blue);
    glGetIntegerv(GL_ALPHA_BITS,&alpha);glGetIntegerv(GL_SAMPLE_BUFFERS,&sampleBuffers);
    if(sampleBuffers>0){glGetIntegerv(GL_SAMPLES,&f.samples);f.samples=std::max<GLint>(f.samples,1);}
    if(red==5&&green==6&&blue==5){f.internal=GL_RGB565;f.format=GL_RGB;f.type=GL_UNSIGNED_SHORT_5_6_5;}
    else if(red==10&&green==10&&blue==10&&alpha==2){f.internal=GL_RGB10_A2;f.type=GL_UNSIGNED_INT_2_10_10_10_REV;}
    else if(red==8&&green==8&&blue==8&&alpha==0){f.internal=GL_RGB8;f.format=GL_RGB;}
    // An sRGB window (Unity in linear color space) copies only into an sRGB
    // texture: a texture copy or a multisample resolve into a linear one is
    // refused (GL_INVALID_OPERATION). Sampling decodes it, the window encodes
    // the upscaled result again.
    GLint encoding=GL_LINEAR;
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER,GL_BACK,GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING,&encoding);
    for(int i=0;i<8&&glGetError()!=GL_NO_ERROR;++i){}
    f.srgb=encoding==GL_SRGB&&red==8&&green==8&&blue==8;
    if(f.srgb){f.internal=GL_SRGB8_ALPHA8;f.format=GL_RGBA;f.type=GL_UNSIGNED_BYTE;}
    __android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","GLES window R%dG%dB%dA%d%s samples=%d",
                        red,green,blue,alpha,f.srgb?" sRGB":"",f.samples);
    return f;
}
ColorFormat colorFormat(const WindowFormat& f){ColorFormat c;c.internal=f.internal;c.format=f.format;c.type=f.type;c.srgb=f.srgb;return c;}
GLuint sourceTexture(const ColorFormat& f,int width,int height) {
    GLuint texture=0;
    glGenTextures(1,&texture);
    glBindTexture(GL_TEXTURE_2D,texture);
    glTexImage2D(GL_TEXTURE_2D,0,GLint(f.internal),width,height,0,f.format,f.type,nullptr);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    return texture;
}
// The upscale shader for |mode|; kept when only the render size changes.
bool initializeUpscaleProgram(UpscaleState& s,int mode) {
    if(s.program){glDeleteProgram(s.program);s.program=0;s.viewport=-1;}
    s.mode=mode;
    if(!s.vao)glGenVertexArrays(1,&s.vao);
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
    return s.vao&&s.program&&s.viewport>=0;
}
bool initializeUpscaleState(UpscaleState& s,int inputWidth,int inputHeight,int mode) {
    s.inputWidth=inputWidth;s.inputHeight=inputHeight;
    const WindowFormat f=windowFormat();
    s.blit=f.samples>0;
    s.color=colorFormat(f);
    __android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","GLES upscale copies the window with a %s",s.blit?"blit":"texture copy");
    s.source=sourceTexture(s.color,inputWidth,inputHeight);
    glGenFramebuffers(1,&s.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,s.fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.source,0);
    const bool renderable=glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    if(!renderable){glDeleteFramebuffers(1,&s.fbo);s.fbo=0;if(s.blit)return false;}
    return initializeUpscaleProgram(s,mode)&&s.source&&glGetError()==GL_NO_ERROR;
}
// The game renders into s.fbo in place of the window: a color texture of the
// window's format and the depth, stencil and multisampling of the window.
// The window must be bound. EXT_multisampled_render_to_texture keeps the
// window's multisampling (resolved when the texture is sampled); without it
// the redirect is single-sampled.
bool initializeUpscaleRedirect(UpscaleState& s,int inputWidth,int inputHeight,int mode) {
    s.inputWidth=inputWidth;s.inputHeight=inputHeight;s.redirect=true;
    const WindowFormat f=windowFormat();
    GLint depthBits=0,stencilBits=0;
    glGetIntegerv(GL_DEPTH_BITS,&depthBits);glGetIntegerv(GL_STENCIL_BITS,&stencilBits);
    if(!initializeUpscaleProgram(s,mode))return false;
    using TextureMultisample=void(GL_APIENTRYP)(GLenum,GLenum,GLenum,GLuint,GLint,GLsizei);
    using StorageMultisample=void(GL_APIENTRYP)(GLenum,GLsizei,GLenum,GLsizei,GLsizei);
    TextureMultisample textureMultisample=nullptr;StorageMultisample storageMultisample=nullptr;
    GLint samples=0;
    if(f.samples>0){
        const char* extensions=reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
        if(extensions&&std::strstr(extensions,"GL_EXT_multisampled_render_to_texture")){
            textureMultisample=reinterpret_cast<TextureMultisample>(eglGetProcAddress("glFramebufferTexture2DMultisampleEXT"));
            storageMultisample=reinterpret_cast<StorageMultisample>(eglGetProcAddress("glRenderbufferStorageMultisampleEXT"));
        }
        if(textureMultisample&&storageMultisample){
            GLint most=0;glGetIntegerv(0x9135/*GL_MAX_SAMPLES_EXT*/,&most);
            samples=std::min(f.samples,std::max<GLint>(most,1));
        }
    }
    s.color=colorFormat(f);
    s.source=sourceTexture(s.color,inputWidth,inputHeight);
    glGenFramebuffers(1,&s.fbo);
    glBindFramebuffer(GL_FRAMEBUFFER,s.fbo);
    if(samples>0)textureMultisample(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.source,0,samples);
    else glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.source,0);
    if(depthBits>0||stencilBits>0){
        GLint previous=0;glGetIntegerv(GL_RENDERBUFFER_BINDING,&previous);
        const GLenum format=stencilBits>0?(depthBits>0?GL_DEPTH24_STENCIL8:GL_STENCIL_INDEX8):
            depthBits>16?GL_DEPTH_COMPONENT24:GL_DEPTH_COMPONENT16;
        const GLenum attachment=stencilBits>0?(depthBits>0?GL_DEPTH_STENCIL_ATTACHMENT:GL_STENCIL_ATTACHMENT):GL_DEPTH_ATTACHMENT;
        glGenRenderbuffers(1,&s.depth);
        glBindRenderbuffer(GL_RENDERBUFFER,s.depth);
        if(samples>0)storageMultisample(GL_RENDERBUFFER,samples,format,inputWidth,inputHeight);
        else glRenderbufferStorage(GL_RENDERBUFFER,format,inputWidth,inputHeight);
        glBindRenderbuffer(GL_RENDERBUFFER,GLuint(previous));
        glFramebufferRenderbuffer(GL_FRAMEBUFFER,attachment,GL_RENDERBUFFER,s.depth);
    }
    if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)return false;
    // Start from a cleared frame, as a new window buffer does. Saved has
    // turned off the scissor test and opened the color mask.
    GLboolean depthMask=GL_TRUE;GLint stencilMask=0xff;
    glGetBooleanv(GL_DEPTH_WRITEMASK,&depthMask);glGetIntegerv(GL_STENCIL_WRITEMASK,&stencilMask);
    glDepthMask(GL_TRUE);glStencilMask(0xff);
    const GLfloat black[4]={0.f,0.f,0.f,1.f};
    glClearBufferfv(GL_COLOR,0,black);
    if(depthBits>0&&stencilBits>0)glClearBufferfi(GL_DEPTH_STENCIL,0,1.f,0);
    else if(depthBits>0){const GLfloat far=1.f;glClearBufferfv(GL_DEPTH,0,&far);}
    else if(stencilBits>0){const GLint zero=0;glClearBufferiv(GL_STENCIL,0,&zero);}
    glDepthMask(depthMask);glStencilMask(GLuint(stencilMask));
    __android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","GLES upscale redirect %dx%d depth=%d stencil=%d samples=%d%s",
                        inputWidth,inputHeight,depthBits,stencilBits,samples,
                        f.samples>0&&samples==0?" (window multisampling unavailable)":"");
    return s.source&&glGetError()==GL_NO_ERROR;
}
bool initializeFxaaProgram(AntiAliasPass& f) {
    const std::string fragment=std::string(fxaaFragmentHeader)+fxaaFragmentBody;
    f.fxaaProgram=program(fragment.c_str());
    if(!f.fxaaProgram)return false;
    f.fxaaParams=glGetUniformLocation(f.fxaaProgram,"fxaaParams");
    f.fxaaSize=glGetUniformLocation(f.fxaaProgram,"fxaaSize");
    f.fxaaDecode=glGetUniformLocation(f.fxaaProgram,"fxaaDecode");
    return f.fxaaParams>=0&&f.fxaaSize>=0;
}
// Texture units of the SMAA passes: colorTex 1, edgesTex and blendTex 2,
// areaTex 3, searchTex 4 (Saved restores units 0 to 4).
bool initializeSmaaPrograms(AntiAliasPass& f) {
    const char* passes[]={"#define SMAA_PASS_EDGES\n","#define SMAA_PASS_WEIGHTS\n","#define SMAA_PASS_BLEND\n"};
    for(int i=0;i<3;++i){
        const std::string fragment=std::string(smaaFragmentHeader)+passes[i]+smaaPrelude+smaaLibrary+smaaMain;
        f.smaaPrograms[i]=program(fragment.c_str());
        if(!f.smaaPrograms[i])return false;
        const GLuint p=f.smaaPrograms[i];
        glUniform1i(glGetUniformLocation(p,"colorTex"),1);
        glUniform1i(glGetUniformLocation(p,"edgesTex"),2);
        glUniform1i(glGetUniformLocation(p,"blendTex"),2);
        glUniform1i(glGetUniformLocation(p,"areaTex"),3);
        glUniform1i(glGetUniformLocation(p,"searchTex"),4);
        f.smaaMetrics[i]=glGetUniformLocation(p,"smaaMetrics");
        f.smaaParams[i]=glGetUniformLocation(p,"smaaParams");
        if(f.smaaMetrics[i]<0)return false;
    }
    return true;
}
GLuint lookupTexture(GLenum internal,GLenum format,int width,int height,const void* data,GLenum filter) {
    GLint alignment=4,rowLength=0,skipRows=0,skipPixels=0;
    glGetIntegerv(GL_UNPACK_ALIGNMENT,&alignment);glGetIntegerv(GL_UNPACK_ROW_LENGTH,&rowLength);
    glGetIntegerv(GL_UNPACK_SKIP_ROWS,&skipRows);glGetIntegerv(GL_UNPACK_SKIP_PIXELS,&skipPixels);
    glPixelStorei(GL_UNPACK_ALIGNMENT,1);glPixelStorei(GL_UNPACK_ROW_LENGTH,0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS,0);glPixelStorei(GL_UNPACK_SKIP_PIXELS,0);
    GLuint texture=0;
    glGenTextures(1,&texture);
    glBindTexture(GL_TEXTURE_2D,texture);
    glTexImage2D(GL_TEXTURE_2D,0,GLint(internal),width,height,0,format,GL_UNSIGNED_BYTE,data);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GLint(filter));
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GLint(filter));
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT,alignment);glPixelStorei(GL_UNPACK_ROW_LENGTH,rowLength);
    glPixelStorei(GL_UNPACK_SKIP_ROWS,skipRows);glPixelStorei(GL_UNPACK_SKIP_PIXELS,skipPixels);
    return texture;
}
// An RGBA8 texture of width x height in its own framebuffer.
bool renderTexture(GLuint& texture,GLuint& framebuffer,int width,int height) {
    if(texture)glDeleteTextures(1,&texture);
    const ColorFormat rgba;
    texture=sourceTexture(rgba,width,height);
    if(!framebuffer)glGenFramebuffers(1,&framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,framebuffer);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,texture,0);
    return texture&&glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
}
bool prepareSmaa(AntiAliasPass& f,int width,int height) {
    if(!f.smaaPrograms[0]&&!initializeSmaaPrograms(f))return false;
    if(!f.area)f.area=lookupTexture(GL_RG8,GL_RG,smaaAreaWidth,smaaAreaHeight,smaaAreaTexture,GL_LINEAR);
    if(!f.search)f.search=lookupTexture(GL_R8,GL_RED,smaaSearchWidth,smaaSearchHeight,smaaSearchTexture,GL_NEAREST);
    if(!f.area||!f.search)return false;
    if(f.smaaWidth!=width||f.smaaHeight!=height){
        f.smaaWidth=width;f.smaaHeight=height;
        if(!renderTexture(f.edges,f.edgesFbo,width,height)||!renderTexture(f.blend,f.blendFbo,width,height))return false;
    }
    return glGetError()==GL_NO_ERROR;
}
// Binds |framebuffer| for drawing into its color attachment (the back
// buffer for the window's framebuffer 0).
void drawInto(GLuint framebuffer) {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,framebuffer);
    const GLenum buffer=framebuffer?GL_COLOR_ATTACHMENT0:GL_BACK;
    glDrawBuffers(1,&buffer);
}
// Draws |mode|'s anti-aliasing of |source| (width x height) into |target|
// (0: the window). Saved owns the state this changes; the caller restores the
// window's draw buffer.
bool drawAntiAlias(AntiAliasPass& f,int mode,GLuint vao,GLuint source,int width,int height,bool srgb,GLuint target) {
    const Settings options=settings();
    glViewport(0,0,width,height);
    glBindVertexArray(vao);
    if(mode==AntiAliasSmaa){
        if(f.smaaFailed)return false;
        if(!prepareSmaa(f,width,height)){
            f.smaaFailed=true;
            __android_log_print(ANDROID_LOG_WARN,"VirtualAntiAlias","GLES SMAA setup failed");
            return false;
        }
        float parameters[4];
        smaaParameters(options,parameters);
        const float metrics[4]={1.f/float(width),1.f/float(height),float(width),float(height)};
        const GLuint targets[3]={f.edgesFbo,f.blendFbo,target};
        for(int i=0;i<3;++i){
            drawInto(targets[i]);
            glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,source);glBindSampler(1,0);
            glActiveTexture(GL_TEXTURE2);glBindTexture(GL_TEXTURE_2D,i==2?f.blend:f.edges);glBindSampler(2,0);
            glActiveTexture(GL_TEXTURE3);glBindTexture(GL_TEXTURE_2D,f.area);glBindSampler(3,0);
            glActiveTexture(GL_TEXTURE4);glBindTexture(GL_TEXTURE_2D,f.search);glBindSampler(4,0);
            glUseProgram(f.smaaPrograms[i]);
            glUniform4fv(f.smaaMetrics[i],1,metrics);
            if(f.smaaParams[i]>=0)glUniform4fv(f.smaaParams[i],1,parameters);
            glDrawArrays(GL_TRIANGLES,0,3);
        }
        return true;
    }
    if(f.fxaaFailed)return false;
    if(!f.fxaaProgram&&!initializeFxaaProgram(f)){
        f.fxaaFailed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualAntiAlias","GLES FXAA setup failed");
        return false;
    }
    float parameters[4];
    fxaaParameters(options,parameters);
    drawInto(target);
    glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,source);glBindSampler(1,0);
    glUseProgram(f.fxaaProgram);
    glUniform4fv(f.fxaaParams,1,parameters);
    glUniform2f(f.fxaaSize,float(width),float(height));
    if(f.fxaaDecode>=0)glUniform1f(f.fxaaDecode,srgb?1.f:0.f);
    glDrawArrays(GL_TRIANGLES,0,3);
    return true;
}
const char* antiAliasName(int mode){return mode==AntiAliasSmaa?"SMAA":"FXAA";}
// Marks |mode| failed after a GL error in its pass.
void antiAliasFailed(AntiAliasPass& f,int mode){if(mode==AntiAliasSmaa)f.smaaFailed=true;else f.fxaaFailed=true;}
// Anti-aliasing of the upscaler's input into a texture of the same size and
// format, or 0 when it cannot be done (the input is then upscaled as it is).
GLuint antiAliasUpscaleInput(UpscaleState& s,int mode) {
    AntiAliasPass& f=s.antiAlias;
    if(f.failed)return 0;
    if(!f.texture||f.width!=s.inputWidth||f.height!=s.inputHeight){
        if(f.texture){glDeleteTextures(1,&f.texture);f.texture=0;}
        if(!f.fbo)glGenFramebuffers(1,&f.fbo);
        f.texture=sourceTexture(s.color,s.inputWidth,s.inputHeight);
        f.width=s.inputWidth;f.height=s.inputHeight;
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,f.fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,f.texture,0);
        if(glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE){
            f.failed=true;
            __android_log_print(ANDROID_LOG_WARN,"VirtualAntiAlias","GLES anti-aliasing target unavailable; upscaling without it");
            return 0;
        }
    }
    if(!drawAntiAlias(f,mode,s.vao,s.source,s.inputWidth,s.inputHeight,s.color.srgb,f.fbo))return 0;
    if(glGetError()!=GL_NO_ERROR){
        antiAliasFailed(f,mode);
        __android_log_print(ANDROID_LOG_WARN,"VirtualAntiAlias","GLES %s pass failed; upscaling without it",antiAliasName(mode));
        return 0;
    }
    if(f.announced!=mode){
        f.announced=mode;
        __android_log_print(ANDROID_LOG_INFO,"VirtualAntiAlias","GLES %s active on the upscaler input %dx%d",
                            antiAliasName(mode),s.inputWidth,s.inputHeight);
    }
    return f.texture;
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
int antiAliasing(){return settings().antiAliasing;}
void smaaParameters(const Settings& options,float out[4]){
    // SMAA.hlsl's presets. Corner rounding 100 rounds nothing: corner
    // detection off, as the low and medium presets have it.
    static constexpr float presets[4][4]={{0.15f,4.f,0.f,100.f},{0.1f,8.f,0.f,100.f},{0.1f,16.f,8.f,25.f},{0.05f,32.f,16.f,25.f}};
    const int quality=std::clamp(options.smaaQuality,0,3);
    for(int i=0;i<4;++i)out[i]=presets[quality][i];
}
void fxaaParameters(const Settings& options,float out[4]){
    const float precision=std::clamp(options.fxaaPrecision,0.f,1.f);
    out[0]=std::clamp(options.fxaaStrength,0.f,1.f);
    // FXAA 3.11's range: 0.333 (fastest) to 0.063 (overkill); 0.166 is its default.
    out[1]=0.25f+(0.063f-0.25f)*precision;
    out[2]=0.0833f+(0.0312f-0.0833f)*precision;
    // Edge-end search steps: 4 to 12.
    out[3]=std::round(4.f+8.f*precision);
}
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
void drawAntiAliasGles(EGLDisplay display,EGLSurface surface,bool rotated) {
    const int mode=antiAliasing();
    if(mode==AntiAliasOff)return;
    EGLContext context=eglGetCurrentContext();EGLint width=0,height=0;
    if(context==EGL_NO_CONTEXT||eglGetCurrentSurface(EGL_DRAW)!=surface||eglGetCurrentSurface(EGL_READ)!=surface||
       !currentContextSupportsGles3(display)||
       !eglQuerySurface(display,surface,EGL_WIDTH,&width)||!eglQuerySurface(display,surface,EGL_HEIGHT,&height)||
       width<=0||height<=0||uint64_t(width)*height>16777216)return;
    // A query or transform feedback still active at swap is game state that a
    // draw would corrupt: skip this frame.
    GLint query=0;glGetQueryiv(GL_ANY_SAMPLES_PASSED,GL_CURRENT_QUERY,&query);if(query)return;
    glGetQueryiv(GL_ANY_SAMPLES_PASSED_CONSERVATIVE,GL_CURRENT_QUERY,&query);if(query)return;
    GLboolean feedback=GL_FALSE;glGetBooleanv(GL_TRANSFORM_FEEDBACK_ACTIVE,&feedback);if(feedback)return;
    for(int i=0;i<8&&glGetError()!=GL_NO_ERROR;++i){}
    std::lock_guard<std::mutex> lock(registry);
    auto pending=retiredAntiAliasStates.equal_range(context);
    for(auto it=pending.first;it!=pending.second;++it)it->second->release();
    retiredAntiAliasStates.erase(pending.first,pending.second);
    Saved saved;
    auto& pointer=antiAliasStates[{context,surface}];
    if(pointer&&(pointer->width!=width||pointer->height!=height)){pointer->release();pointer.reset();}
    if(!pointer){
        pointer=std::make_unique<AntiAliasState>();
        AntiAliasState& s=*pointer;
        s.width=width;s.height=height;
        glBindFramebuffer(GL_FRAMEBUFFER,0);
        const WindowFormat f=windowFormat();
        s.color=colorFormat(f);s.blit=f.samples>0;
        s.source=sourceTexture(s.color,width,height);
        glGenVertexArrays(1,&s.vao);
        if(s.blit){
            glGenFramebuffers(1,&s.copyFbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER,s.copyFbo);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.source,0);
            s.failed=glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE;
        }
        s.failed=s.failed||!s.source||!s.vao||glGetError()!=GL_NO_ERROR;
        // A multisampled window copies only with a blit (a resolve), which
        // reads a pre-rotated window in its stored orientation.
        if(s.blit&&rotated)s.failed=true;
        if(s.failed)__android_log_print(ANDROID_LOG_WARN,"VirtualAntiAlias","GLES anti-aliasing unavailable for this window %dx%d%s",
                                        width,height,s.blit&&rotated?" (multisampled, may be stored pre-rotated)":"");
    }
    AntiAliasState& state=*pointer;
    if(state.failed)return;
    glBindFramebuffer(GL_READ_FRAMEBUFFER,0);
    GLint readBuffer=GL_BACK;glGetIntegerv(GL_READ_BUFFER,&readBuffer);
    if(readBuffer!=GL_BACK)glReadBuffer(GL_BACK);
    if(state.blit){
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,state.copyFbo);
        glBlitFramebuffer(0,0,width,height,0,0,width,height,GL_COLOR_BUFFER_BIT,GL_NEAREST);
    }else{
        glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,state.source);
        glCopyTexSubImage2D(GL_TEXTURE_2D,0,0,0,0,0,width,height);
    }
    if(readBuffer!=GL_BACK)glReadBuffer(GLenum(readBuffer));
    if(const GLenum copied=glGetError();copied!=GL_NO_ERROR){
        state.failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualAntiAlias","GLES anti-aliasing back buffer copy failed %dx%d (0x%x)",width,height,copied);
        return;
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    GLint defaultDrawBuffer=GL_BACK;
    glGetIntegerv(GL_DRAW_BUFFER0,&defaultDrawBuffer);
    const bool drawn=drawAntiAlias(state.pass,mode,state.vao,state.source,width,height,state.color.srgb,0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    const GLenum restore=GLenum(defaultDrawBuffer);
    glDrawBuffers(1,&restore);
    if(!drawn)return;
    if(glGetError()!=GL_NO_ERROR){
        antiAliasFailed(state.pass,mode);
        __android_log_print(ANDROID_LOG_WARN,"VirtualAntiAlias","GLES %s pass failed; disabling it for this window",antiAliasName(mode));
        return;
    }
    if(state.pass.announced!=mode){
        state.pass.announced=mode;
        __android_log_print(ANDROID_LOG_INFO,"VirtualAntiAlias","GLES %s active %dx%d%s",antiAliasName(mode),width,height,
                            state.blit?" (multisampled window)":"");
    }
}
bool frameBlendEnabled(){return settings().frameBlend>0.f;}
float frameBlendWeight(const Settings& options,int64_t intervalNs){
    // Longer than a quarter second apart: a pause, not motion to blend.
    if(options.frameBlend<=0.f||options.displayHz<=0.f||intervalNs<=0||intervalNs>250000000)return 1.f;
    const double shutter=1e9/double(options.displayHz)*double(options.frameBlend);
    return float(std::min(1.0,double(intervalNs)/shutter));
}
namespace {
bool initializeBlendState(BlendState& s,int width,int height,bool rotated){
    s.width=width;s.height=height;
    glBindFramebuffer(GL_FRAMEBUFFER,0);
    const WindowFormat f=windowFormat();
    s.color=colorFormat(f);s.blit=f.samples>0;
    s.source=sourceTexture(s.color,width,height);
    glGenVertexArrays(1,&s.vao);
    if(s.blit){
        glGenFramebuffers(1,&s.copyFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,s.copyFbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.source,0);
        if(glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)return false;
    }
    // A multisampled window copies only with a blit, which reads a
    // pre-rotated window in its stored orientation.
    if(!s.source||!s.vao||(s.blit&&rotated))return false;
    // Half floats keep a running average of many frames from drifting by
    // rounding; without them, 8 bits (sRGB-encoded for an sRGB window).
    glGenFramebuffers(2,s.historyFbo);glGenTextures(2,s.history);
    ColorFormat history;history.internal=GL_RGBA16F;history.type=GL_HALF_FLOAT;
    for(int attempt=0;attempt<2;++attempt){
        bool complete=true;
        for(int i=0;i<2;++i){
            glBindTexture(GL_TEXTURE_2D,s.history[i]);
            glTexImage2D(GL_TEXTURE_2D,0,GLint(history.internal),width,height,0,history.format,history.type,nullptr);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER,s.historyFbo[i]);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.history[i],0);
            complete=complete&&glGetError()==GL_NO_ERROR&&glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
        }
        if(complete)break;
        if(attempt==1)return false;
        for(int i=0;i<8&&glGetError()!=GL_NO_ERROR;++i){}
        history=ColorFormat{};
        if(s.color.srgb)history.internal=GL_SRGB8_ALPHA8;
    }
    const std::string fragment=std::string(frameBlendFragmentHeader)+frameBlendFragmentBody;
    s.program=program(fragment.c_str());
    if(!s.program)return false;
    s.weight=glGetUniformLocation(s.program,"blendWeight");
    __android_log_print(ANDROID_LOG_INFO,"VirtualFrameBlend","GLES history %dx%d %s",width,height,
                        history.internal==GL_RGBA16F?"half float":"8-bit");
    return glGetError()==GL_NO_ERROR;
}
}
void drawFrameBlendGles(EGLDisplay display,EGLSurface surface,bool rotated,int64_t intervalNs) {
    const Settings options=settings();
    if(options.frameBlend<=0.f||options.displayHz<=0.f)return;
    EGLContext context=eglGetCurrentContext();EGLint width=0,height=0;
    if(context==EGL_NO_CONTEXT||eglGetCurrentSurface(EGL_DRAW)!=surface||eglGetCurrentSurface(EGL_READ)!=surface||
       !currentContextSupportsGles3(display)||
       !eglQuerySurface(display,surface,EGL_WIDTH,&width)||!eglQuerySurface(display,surface,EGL_HEIGHT,&height)||
       width<=0||height<=0||uint64_t(width)*height>16777216)return;
    // A query or transform feedback still active at swap is game state that a
    // draw would corrupt: skip this frame.
    GLint query=0;glGetQueryiv(GL_ANY_SAMPLES_PASSED,GL_CURRENT_QUERY,&query);if(query)return;
    glGetQueryiv(GL_ANY_SAMPLES_PASSED_CONSERVATIVE,GL_CURRENT_QUERY,&query);if(query)return;
    GLboolean feedback=GL_FALSE;glGetBooleanv(GL_TRANSFORM_FEEDBACK_ACTIVE,&feedback);if(feedback)return;
    for(int i=0;i<8&&glGetError()!=GL_NO_ERROR;++i){}
    std::lock_guard<std::mutex> lock(registry);
    // As far apart as the shutter is long: nothing to merge, so no copy either.
    if(intervalNs>0&&frameBlendWeight(options,intervalNs)>=.99f){
        const auto alone=blendStates.find({context,surface});
        if(alone!=blendStates.end())alone->second->valid=false;
        return;
    }
    auto pending=retiredBlendStates.equal_range(context);
    for(auto it=pending.first;it!=pending.second;++it)it->second->release();
    retiredBlendStates.erase(pending.first,pending.second);
    Saved saved;
    auto& pointer=blendStates[{context,surface}];
    if(pointer&&(pointer->width!=width||pointer->height!=height)){pointer->release();pointer.reset();}
    if(!pointer){
        pointer=std::make_unique<BlendState>();
        pointer->failed=!initializeBlendState(*pointer,width,height,rotated);
        if(pointer->failed)__android_log_print(ANDROID_LOG_WARN,"VirtualFrameBlend","GLES frame blending unavailable for this window %dx%d",width,height);
    }
    BlendState& state=*pointer;
    if(state.failed)return;
    const uint64_t now=nowNs();
    const int64_t interval=intervalNs>0?intervalNs:state.last?int64_t(now-state.last):0;
    state.last=now;
    // A settings change starts over: the history may be from before a pause.
    float weight=frameBlendWeight(options,interval);
    if(!state.valid||state.version!=generation.load())weight=1.f;
    state.version=generation.load();

    glBindFramebuffer(GL_READ_FRAMEBUFFER,0);
    GLint readBuffer=GL_BACK;glGetIntegerv(GL_READ_BUFFER,&readBuffer);
    if(readBuffer!=GL_BACK)glReadBuffer(GL_BACK);
    if(state.blit){
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,state.copyFbo);
        glBlitFramebuffer(0,0,width,height,0,0,width,height,GL_COLOR_BUFFER_BIT,GL_NEAREST);
    }else{
        glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,state.source);
        glCopyTexSubImage2D(GL_TEXTURE_2D,0,0,0,0,0,width,height);
    }
    if(readBuffer!=GL_BACK)glReadBuffer(GLenum(readBuffer));
    if(const GLenum copied=glGetError();copied!=GL_NO_ERROR){
        state.failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualFrameBlend","GLES back buffer copy failed %dx%d (0x%x)",width,height,copied);
        return;
    }
    const int next=1-state.current;
    glUseProgram(state.program);glBindVertexArray(state.vao);glViewport(0,0,width,height);
    glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,state.history[state.current]);
    glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,state.source);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,state.historyFbo[next]);
    glUniform1f(state.weight,weight);
    glDrawArrays(GL_TRIANGLES,0,3);
    if(weight<1.f){
        // The blend replaces the frame: drawn from the history at weight 1.
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
        GLint defaultDrawBuffer=GL_BACK;glGetIntegerv(GL_DRAW_BUFFER0,&defaultDrawBuffer);
        const GLenum back=GL_BACK;glDrawBuffers(1,&back);
        glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,state.history[next]);
        glUniform1f(state.weight,1.f);
        glDrawArrays(GL_TRIANGLES,0,3);
        const GLenum restore=GLenum(defaultDrawBuffer);glDrawBuffers(1,&restore);
    }
    if(glGetError()!=GL_NO_ERROR){
        state.failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualFrameBlend","GLES frame blending failed; disabling it for this window");
        return;
    }
    state.current=next;state.valid=true;
    if(!state.announced&&weight<1.f){
        state.announced=true;
        __android_log_print(ANDROID_LOG_INFO,"VirtualFrameBlend","GLES active %dx%d to %.0f Hz, shutter %.0f%%",
                            width,height,options.displayHz,options.frameBlend*100.f);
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
namespace {
// Caller holds |registry|: states whose surface is gone, deleted now that
// their context is current.
void releaseRetiredUpscale(EGLContext context) {
    auto pending=retiredUpscaleStates.equal_range(context);
    for(auto it=pending.first;it!=pending.second;++it)it->second->release();
    retiredUpscaleStates.erase(pending.first,pending.second);
}
std::atomic<bool> anyRedirect{false};
// Covers the whole window with the upscaled state.source.
bool presentUpscaled(UpscaleState& state,int width,int height) {
    GLuint input=state.source;
    if(const int mode=antiAliasing();mode!=AntiAliasOff)if(GLuint filtered=antiAliasUpscaleInput(state,mode))input=filtered;
    glBindFramebuffer(GL_FRAMEBUFFER,0);
    GLint defaultDrawBuffer=GL_BACK;
    glGetIntegerv(GL_DRAW_BUFFER0,&defaultDrawBuffer);
    const GLenum back=GL_BACK;
    glDrawBuffers(1,&back);
    glViewport(0,0,width,height);
    glBindVertexArray(state.vao);
    glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,input);glBindSampler(1,0);
    glUseProgram(state.program);
    glUniform4f(state.viewport,1.f/float(state.inputWidth),1.f/float(state.inputHeight),
                float(state.inputWidth),float(state.inputHeight));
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
        __android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","GLES upscaler active mode=%d %dx%d -> %dx%d%s",state.mode,
                            state.inputWidth,state.inputHeight,width,height,state.redirect?" (redirect)":"");
    }
    return true;
}
}
unsigned upscaleRedirectGles(EGLDisplay display,EGLSurface surface,int inputWidth,int inputHeight,int mode) {
    if(mode<=UpscaleOff||mode>UpscaleNearest||inputWidth<=0||inputHeight<=0)return 0;
    EGLContext context=eglGetCurrentContext();
    if(context==EGL_NO_CONTEXT||eglGetCurrentSurface(EGL_DRAW)!=surface||!currentContextSupportsGles3(display))return 0;
    std::lock_guard<std::mutex> lock(registry);
    releaseRetiredUpscale(context);
    auto found=upscaleStates.find({context,surface});
    if(found!=upscaleStates.end()){
        const UpscaleState& state=*found->second;
        if(state.redirect&&!state.failed&&state.inputWidth==inputWidth&&state.inputHeight==inputHeight)return state.fbo;
        // Deleting a bound redirect returns that binding to the window.
        found->second->release();
        upscaleStates.erase(found);
    }
    for(int i=0;i<8&&glGetError()!=GL_NO_ERROR;++i){}
    auto state=std::make_unique<UpscaleState>();
    bool ready;
    {
        Saved saved;
        glBindFramebuffer(GL_FRAMEBUFFER,0);
        ready=initializeUpscaleRedirect(*state,inputWidth,inputHeight,mode);
    }
    if(!ready){
        const GLenum error=glGetError();
        __android_log_print(ANDROID_LOG_WARN,"VirtualUpscale","GLES upscale redirect unavailable %dx%d (0x%x); copying the window instead",
                            inputWidth,inputHeight,error);
        state->release();
        for(int i=0;i<8&&glGetError()!=GL_NO_ERROR;++i){}
        return 0;
    }
    anyRedirect=true;
    const GLuint framebuffer=state->fbo;
    upscaleStates[{context,surface}]=std::move(state);
    return framebuffer;
}
void releaseUpscaleRedirectGles(EGLSurface surface) {
    if(!anyRedirect.load())return;
    EGLContext context=eglGetCurrentContext();
    if(context==EGL_NO_CONTEXT)return;
    std::lock_guard<std::mutex> lock(registry);
    releaseRetiredUpscale(context);
    auto found=upscaleStates.find({context,surface});
    if(found==upscaleStates.end()||!found->second->redirect)return;
    found->second->release();
    upscaleStates.erase(found);
}
bool isUpscaleRedirectGles(unsigned framebuffer) {
    if(!framebuffer||!anyRedirect.load())return false;
    EGLContext context=eglGetCurrentContext();
    std::lock_guard<std::mutex> lock(registry);
    for(const auto& entry:upscaleStates)
        if(entry.first.first==context&&entry.second->redirect&&entry.second->fbo==framebuffer)return true;
    auto pending=retiredUpscaleStates.equal_range(context);
    for(auto it=pending.first;it!=pending.second;++it)if(it->second->redirect&&it->second->fbo==framebuffer)return true;
    return false;
}
bool hasUpscaleRedirectsGles(){return anyRedirect.load();}
bool drawUpscaleGles(EGLDisplay display,EGLSurface surface,int inputWidth,int inputHeight,int mode,bool rotated) {
    if(mode<=UpscaleOff||mode>UpscaleNearest||inputWidth<=0||inputHeight<=0)return false;
    EGLContext context=eglGetCurrentContext();EGLint width=0,height=0;
    if(context==EGL_NO_CONTEXT||eglGetCurrentSurface(EGL_DRAW)!=surface||!currentContextSupportsGles3(display))return false;
    if(!eglQuerySurface(display,surface,EGL_WIDTH,&width)||!eglQuerySurface(display,surface,EGL_HEIGHT,&height)||
       width<=0||height<=0||uint64_t(width)*height>16777216)return false;
    std::lock_guard<std::mutex> lock(registry);
    releaseRetiredUpscale(context);
    auto found=upscaleStates.find({context,surface});
    if(found!=upscaleStates.end()&&found->second->redirect){
        // The game rendered this frame into the redirect: it must reach the
        // window whatever its size, or nothing is shown.
        UpscaleState& state=*found->second;
        if(state.failed)return false;
        for(int i=0;i<8&&glGetError()!=GL_NO_ERROR;++i){}
        GLboolean feedback=GL_FALSE,paused=GL_FALSE;
        glGetBooleanv(GL_TRANSFORM_FEEDBACK_ACTIVE,&feedback);glGetBooleanv(GL_TRANSFORM_FEEDBACK_PAUSED,&paused);
        const bool pause=feedback&&!paused;
        if(pause)glPauseTransformFeedback();
        bool drawn;
        {
            Saved saved;
            if(state.mode!=mode&&!initializeUpscaleProgram(state,mode)){
                state.failed=true;
                __android_log_print(ANDROID_LOG_WARN,"VirtualUpscale","GLES upscaler setup failed mode=%d",mode);
                return false;
            }
            drawn=presentUpscaled(state,width,height);
        }
        if(pause)glResumeTransformFeedback();
        return drawn;
    }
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
    return presentUpscaled(state,width,height);
}
void drawGles(EGLDisplay display,EGLSurface surface,int64_t intervalNs) {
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
    uint64_t now=nowNs(),delta=intervalNs>0?uint64_t(intervalNs):now-s.last;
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
    for(auto it=antiAliasStates.begin();it!=antiAliasStates.end();){
        if(it->first.second!=surface){++it;continue;}
        if(it->first.first==eglGetCurrentContext())it->second->release();
        else retiredAntiAliasStates.emplace(it->first.first,std::move(it->second));
        it=antiAliasStates.erase(it);
    }
    for(auto it=blendStates.begin();it!=blendStates.end();){
        if(it->first.second!=surface){++it;continue;}
        if(it->first.first==eglGetCurrentContext())it->second->release();
        else retiredBlendStates.emplace(it->first.first,std::move(it->second));
        it=blendStates.erase(it);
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
    for(auto it=antiAliasStates.begin();it!=antiAliasStates.end();)if(it->first.first==context){if(eglGetCurrentContext()==context)it->second->release();it=antiAliasStates.erase(it);}else ++it;
    auto pendingAntiAlias=retiredAntiAliasStates.equal_range(context);for(auto it=pendingAntiAlias.first;it!=pendingAntiAlias.second;++it)if(eglGetCurrentContext()==context)it->second->release();retiredAntiAliasStates.erase(pendingAntiAlias.first,pendingAntiAlias.second);
    auto pendingColor=retiredColorStates.equal_range(context);for(auto it=pendingColor.first;it!=pendingColor.second;++it)if(eglGetCurrentContext()==context)it->second->release();retiredColorStates.erase(pendingColor.first,pendingColor.second);
    for(auto it=blendStates.begin();it!=blendStates.end();)if(it->first.first==context){if(eglGetCurrentContext()==context)it->second->release();it=blendStates.erase(it);}else ++it;
    auto pendingBlend=retiredBlendStates.equal_range(context);for(auto it=pendingBlend.first;it!=pendingBlend.second;++it)if(eglGetCurrentContext()==context)it->second->release();retiredBlendStates.erase(pendingBlend.first,pendingBlend.second);
    for(auto it=states.begin();it!=states.end();)if(it->first.first==context){if(eglGetCurrentContext()==context)it->second->release();it=states.erase(it);}else ++it;
    auto pending=retired.equal_range(context);for(auto it=pending.first;it!=pending.second;++it)if(eglGetCurrentContext()==context)it->second->release();retired.erase(pending.first,pending.second);
}
}
namespace rgt::engine {
void setMotionBlur(bool value){
    virtual_blur::configure(value);
    if(value){installVirtualPresentationHooks();virtual_blur::installVulkan();}
}
void setMotionBlurSettings(float strength,float exposure,int scale,int timeout,int memory,bool debug,bool log){
    virtual_blur::Settings options=virtual_blur::settings();
    options.strength=std::isfinite(strength)?std::clamp(strength,0.f,8.f):4.f;
    options.exposureMs=std::isfinite(exposure)?std::clamp(exposure,1.f,50.f):16.667f;
    options.scale=std::clamp(int(scale),1,4);options.timeoutMs=std::clamp(int(timeout),16,250);options.memoryMb=std::clamp(int(memory),8,128);
    options.debug=debug;options.log=log;
    virtual_blur::configureSettings(options);
}
}
