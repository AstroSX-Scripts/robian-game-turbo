#include "MotionBlur.h"
#include "shaders.h"
#include "UpscaleShaders.h"
#include "FxaaShaders.h"
#include "SmaaShaders.h"
#include "FrameBlendShaders.h"
#include "ColorShaders.h"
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
// The window's color format, kept to make textures it can be copied into.
struct ColorFormat {
    GLenum internal=GL_RGBA8,format=GL_RGBA,type=GL_UNSIGNED_BYTE;
    bool srgb=false;
};
// A texture that can be drawn and blitted into through its own framebuffer.
struct Image {
    int width=0,height=0;
    ColorFormat color;
    GLuint texture=0,fbo=0;
    bool create(int width,int height,const ColorFormat& color={},GLenum filter=GL_LINEAR);
    void release(){
        if(texture)glDeleteTextures(1,&texture);
        if(fbo)glDeleteFramebuffers(1,&fbo);
        texture=fbo=0;width=height=0;
    }
};
// The window's back buffer (its bottom-left region) copied into a texture of
// the window's own format: what every effect reads.
struct WindowCopy : Image {
    // Copied with glBlitFramebuffer, a resolve, in place of glCopyTexSubImage2D.
    bool blit=false,mayBlit=false;
    // |mayBlit|: off for a window that may be stored pre-rotated, whose blits
    // read a rotated region.
    // |image|: the copy is itself blitted from.
    bool create(int width,int height,bool mayBlit,bool image=false);
    // Copies the current frame. A failure is logged under |tag| and is for good.
    bool take(const char* tag);
};
struct State {
    int width,height,historyWidth,historyHeight;
    Settings options;
    // The window's frame. At a smaller history scale the last two frames are
    // made from it; at full scale it is one of them (see drawGles).
    WindowCopy copies[2];
    Image scaled[2],flow,guide;
    GLuint vao=0,programs[3]{};
    unsigned write=0,version=0; uint64_t last=0; bool history=false,failed=false,announced=false;
    State(int w,int h,Settings settings):width(w),height(h),
        historyWidth((w+settings.scale-1)/settings.scale),historyHeight((h+settings.scale-1)/settings.scale),options(settings){}
    void release() {
        for(Image* image:{static_cast<Image*>(&copies[0]),static_cast<Image*>(&copies[1]),&scaled[0],&scaled[1],&flow,&guide})image->release();
        if(vao)glDeleteVertexArrays(1,&vao);
        for(auto p:programs)if(p)glDeleteProgram(p);
    }
};
struct ColorState {
    WindowCopy copy;
    GLuint vao=0,program=0;
    GLint correction=-1,encoded=-1;
    bool failed=false,announced=false;
    void release(){
        copy.release();
        if(vao)glDeleteVertexArrays(1,&vao);
        if(program)glDeleteProgram(program);
        vao=program=0;
    }
};
// Anti-aliasing programs and textures, and for passes into a texture its
// target. FXAA is one pass; SMAA writes edges, then blending weights, then
// blends the neighborhood into the target.
struct AntiAliasPass {
    Image target;
    // The target texture cannot be made: nothing works.
    bool failed=false;
    GLuint fxaaProgram=0;GLint fxaaParams=-1,fxaaSize=-1,fxaaDecode=-1;
    bool fxaaFailed=false;
    GLuint smaaPrograms[3]{};GLint smaaMetrics[3]{-1,-1,-1},smaaParams[3]{-1,-1,-1};
    Image edges,blend;
    GLuint area=0,search=0;
    bool smaaFailed=false;
    // The mode last logged as active.
    int announced=AntiAliasOff;
    void release(){
        for(Image* image:{&target,&edges,&blend})image->release();
        if(fxaaProgram)glDeleteProgram(fxaaProgram);
        for(GLuint& program:smaaPrograms)if(program){glDeleteProgram(program);program=0;}
        for(GLuint* t:{&area,&search})if(*t){glDeleteTextures(1,t);*t=0;}
        fxaaProgram=0;
    }
};
struct UpscaleState {
    int mode=UpscaleOff;
    // The game's reduced region of the window, or with |redirect| what it
    // renders into in place of the window (copy.fbo).
    WindowCopy copy;
    // Anti-aliasing of the input before it is upscaled.
    AntiAliasPass antiAlias;
    GLuint vao=0,program=0;
    // Depth and stencil of a redirect.
    GLuint depth=0;
    GLint viewport=-1;
    // The game renders into copy.fbo in place of the window (see upscaleRedirectGles):
    // nothing is copied from the window.
    bool redirect=false;
    bool failed=false;
    bool announced=false;
    void release(){
        copy.release();
        if(depth)glDeleteRenderbuffers(1,&depth);
        if(vao)glDeleteVertexArrays(1,&vao);
        if(program)glDeleteProgram(program);
        depth=vao=program=0;
        antiAlias.release();
    }
};
// Anti-aliasing of a window that is not upscaled.
struct AntiAliasState {
    WindowCopy copy;
    GLuint vao=0;
    bool failed=false;
    AntiAliasPass pass;
    void release(){
        copy.release();
        if(vao)glDeleteVertexArrays(1,&vao);
        vao=0;
        pass.release();
    }
};
// Frame blending of a window: its copy is blended into the history, which
// ping-pongs between two textures.
struct BlendState {
    WindowCopy copy;
    GLuint vao=0,program=0;
    Image history[2];
    GLint weight=-1;
    // The history texture holding the latest blend.
    int current=0;
    uint64_t last=0;
    unsigned version=0;
    bool valid=false,failed=false,announced=false;
    void release(){
        copy.release();
        if(vao)glDeleteVertexArrays(1,&vao);
        if(program)glDeleteProgram(program);
        for(Image& image:history)image.release();
        vao=program=0;
        valid=false;
    }
};
using Key=std::pair<EGLContext,EGLSurface>;
std::mutex registry;
// An effect's states, one per context and surface. GL objects can be deleted
// only while their context is current: a state whose surface goes under another
// context is retired until its own is.
template<class T> struct States {
    std::map<Key,std::unique_ptr<T>> live;
    std::multimap<EGLContext,std::unique_ptr<T>> retired;
    // |context| is current: delete what was waiting for it.
    void collect(EGLContext context) {
        auto pending=retired.equal_range(context);
        for(auto it=pending.first;it!=pending.second;++it)it->second->release();
        retired.erase(pending.first,pending.second);
    }
    void releaseSurface(EGLSurface surface) {
        for(auto it=live.begin();it!=live.end();){
            if(it->first.second!=surface){++it;continue;}
            if(it->first.first==eglGetCurrentContext())it->second->release();
            else retired.emplace(it->first.first,std::move(it->second));
            it=live.erase(it);
        }
    }
    // The state of the current |context| and |surface|, none when it has to
    // be made: also when there is one that |fits| turns down.
    template<class Fits> std::unique_ptr<T>& find(EGLContext context,EGLSurface surface,Fits fits) {
        auto& state=live[{context,surface}];
        if(state&&!fits(*state)){state->release();state.reset();}
        return state;
    }
    // The objects of a context that is not current go with it.
    void releaseContext(EGLContext context) {
        const bool current=eglGetCurrentContext()==context;
        for(auto it=live.begin();it!=live.end();){
            if(it->first.first!=context){++it;continue;}
            if(current)it->second->release();
            it=live.erase(it);
        }
        if(current)collect(context);
        else retired.erase(context);
    }
};
States<State> blurStates;
States<ColorState> colorStates;
States<UpscaleState> upscaleStates;
States<AntiAliasState> antiAliasStates;
States<BlendState> blendStates;
void drainErrors(){for(int i=0;i<8&&glGetError()!=GL_NO_ERROR;++i){}}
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
// The window's color format, read with the window bound: a copy into the
// source texture, a multisample resolve and a redirect must all match it.
struct WindowFormat {
    ColorFormat color;
    GLint samples=0;
    bool alpha=true;
    // More than the 10 bits a channel the effects keep (a float window).
    bool deep=false;
};
WindowFormat windowFormat() {
    WindowFormat f;
    GLint red=0,green=0,blue=0,alpha=0,sampleBuffers=0;
    glGetIntegerv(GL_RED_BITS,&red);glGetIntegerv(GL_GREEN_BITS,&green);glGetIntegerv(GL_BLUE_BITS,&blue);
    glGetIntegerv(GL_ALPHA_BITS,&alpha);glGetIntegerv(GL_SAMPLE_BUFFERS,&sampleBuffers);
    if(sampleBuffers>0){glGetIntegerv(GL_SAMPLES,&f.samples);f.samples=std::max<GLint>(f.samples,1);}
    f.alpha=alpha>0;f.deep=red>10;
    ColorFormat& c=f.color;
    if(red==5&&green==6&&blue==5)c={GL_RGB565,GL_RGB,GL_UNSIGNED_SHORT_5_6_5};
    else if(red==10&&green==10&&blue==10&&alpha==2)c={GL_RGB10_A2,GL_RGBA,GL_UNSIGNED_INT_2_10_10_10_REV};
    else if(red==8&&green==8&&blue==8&&alpha==0)c={GL_RGB8,GL_RGB,GL_UNSIGNED_BYTE};
    // An sRGB window (Unity in linear color space) copies only into an sRGB
    // texture: a texture copy or a multisample resolve into a linear one is
    // refused (GL_INVALID_OPERATION). Sampling decodes it, the window encodes
    // the upscaled result again.
    GLint encoding=GL_LINEAR;
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER,GL_BACK,GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING,&encoding);
    drainErrors();
    if(encoding==GL_SRGB&&red==8&&green==8&&blue==8)c={GL_SRGB8_ALPHA8,GL_RGBA,GL_UNSIGNED_BYTE,true};
    __android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","GLES window R%dG%dB%dA%d%s samples=%d",
                        red,green,blue,alpha,c.srgb?" sRGB":"",f.samples);
    return f;
}
GLuint sourceTexture(const ColorFormat& f,int width,int height,GLenum filter=GL_LINEAR) {
    GLuint texture=0;
    glGenTextures(1,&texture);
    glBindTexture(GL_TEXTURE_2D,texture);
    glTexImage2D(GL_TEXTURE_2D,0,GLint(f.internal),width,height,0,f.format,f.type,nullptr);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GLint(filter));
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GLint(filter));
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    return texture;
}
bool Image::create(int w,int h,const ColorFormat& format,GLenum filter) {
    release();
    width=w;height=h;color=format;
    texture=sourceTexture(color,width,height,filter);
    glGenFramebuffers(1,&fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,texture,0);
    return glGetError()==GL_NO_ERROR&&glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
}
bool WindowCopy::create(int w,int h,bool blits,bool image) {
    width=w;height=h;
    glBindFramebuffer(GL_FRAMEBUFFER,0);
    const WindowFormat f=windowFormat();
    // A blit resolves a multisampled window on every driver, a texture copy on some.
    mayBlit=blits;blit=f.samples>0&&mayBlit;
    if(f.deep){
        __android_log_print(ANDROID_LOG_WARN,"VirtualUpscale","GLES windows of more than 10 bits a channel cannot be copied");
        return false;
    }
    // A texture copy cannot add the alpha that sRGB render targets always have.
    if(f.color.srgb&&!f.alpha&&!blit&&!image){
        color={GL_SRGB8,GL_RGB,GL_UNSIGNED_BYTE,true};
        texture=sourceTexture(color,width,height);
        return glGetError()==GL_NO_ERROR;
    }
    return Image::create(w,h,f.color);
}
// A copy refused is retried with a blit only where that is safe: Adreno
// refuses it for a pre-rotated window (a landscape game on a portrait phone,
// its buffer stored rotated), and a blit then reads the buffer's own
// orientation, a rotated region (Stardew Valley showed a corner of its frame,
// stretched).
bool WindowCopy::take(const char* tag) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER,0);
    GLint readBuffer=GL_BACK;glGetIntegerv(GL_READ_BUFFER,&readBuffer);
    if(readBuffer!=GL_BACK)glReadBuffer(GL_BACK);
    GLenum error=GL_NO_ERROR;
    if(!blit){
        glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,texture);
        glCopyTexSubImage2D(GL_TEXTURE_2D,0,0,0,0,0,width,height);
        error=glGetError();
        blit=error!=GL_NO_ERROR&&mayBlit&&fbo;
    }
    if(blit){
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo);
        glBlitFramebuffer(0,0,width,height,0,0,width,height,GL_COLOR_BUFFER_BIT,GL_NEAREST);
        error=glGetError();
    }
    if(readBuffer!=GL_BACK)glReadBuffer(GLenum(readBuffer));
    if(error!=GL_NO_ERROR)__android_log_print(ANDROID_LOG_WARN,tag,"GLES back buffer copy failed %dx%d (0x%x); disabled for this window",width,height,error);
    return error==GL_NO_ERROR;
}
// While this lives, draws into framebuffer 0 go to the back buffer, whatever
// draw buffer the game chose for it.
struct WindowTarget {
    GLint before=GL_BACK;
    WindowTarget(){glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);glGetIntegerv(GL_DRAW_BUFFER0,&before);set(GL_BACK);}
    ~WindowTarget(){glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);set(GLenum(before));}
    static void set(GLenum buffer){glDrawBuffers(1,&buffer);}
};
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
        if(!s.program)drainErrors();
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
bool initializeUpscaleState(UpscaleState& s,int inputWidth,int inputHeight,int mode,bool rotated) {
    return s.copy.create(inputWidth,inputHeight,!rotated)&&initializeUpscaleProgram(s,mode)&&glGetError()==GL_NO_ERROR;
}
// The game renders into s.copy.fbo in place of the window: a color texture of the
// window's format and the depth, stencil and multisampling of the window.
// The window must be bound. EXT_multisampled_render_to_texture keeps the
// window's multisampling (resolved when the texture is sampled); without it
// the redirect is single-sampled.
bool initializeUpscaleRedirect(UpscaleState& s,int inputWidth,int inputHeight,int mode) {
    s.copy.width=inputWidth;s.copy.height=inputHeight;s.redirect=true;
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
    s.copy.color=f.color;
    s.copy.texture=sourceTexture(s.copy.color,inputWidth,inputHeight);
    glGenFramebuffers(1,&s.copy.fbo);
    glBindFramebuffer(GL_FRAMEBUFFER,s.copy.fbo);
    if(samples>0)textureMultisample(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.copy.texture,0,samples);
    else glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.copy.texture,0);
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
    return s.copy.texture&&glGetError()==GL_NO_ERROR;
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
    const GLuint texture=sourceTexture({internal,format,GL_UNSIGNED_BYTE},width,height,filter);
    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,width,height,format,GL_UNSIGNED_BYTE,data);
    glPixelStorei(GL_UNPACK_ALIGNMENT,alignment);glPixelStorei(GL_UNPACK_ROW_LENGTH,rowLength);
    glPixelStorei(GL_UNPACK_SKIP_ROWS,skipRows);glPixelStorei(GL_UNPACK_SKIP_PIXELS,skipPixels);
    return texture;
}
bool prepareSmaa(AntiAliasPass& f,int width,int height) {
    if(!f.smaaPrograms[0]&&!initializeSmaaPrograms(f))return false;
    if(!f.area)f.area=lookupTexture(GL_RG8,GL_RG,smaaAreaWidth,smaaAreaHeight,smaaAreaTexture,GL_LINEAR);
    if(!f.search)f.search=lookupTexture(GL_R8,GL_RED,smaaSearchWidth,smaaSearchHeight,smaaSearchTexture,GL_NEAREST);
    if(!f.area||!f.search)return false;
    if((f.edges.width!=width||f.edges.height!=height)&&
       (!f.edges.create(width,height)||!f.blend.create(width,height)))return false;
    return glGetError()==GL_NO_ERROR;
}
// Binds |framebuffer| for drawing into its color attachment (the back
// buffer for the window's framebuffer 0).
void drawInto(GLuint framebuffer) {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,framebuffer);
    const GLenum buffer=framebuffer?GL_COLOR_ATTACHMENT0:GL_BACK;
    glDrawBuffers(1,&buffer);
}
// Draws |mode|'s anti-aliasing of |input| into |target| (0: the window, within
// a WindowTarget). Saved owns the state this changes.
bool drawAntiAlias(AntiAliasPass& f,int mode,GLuint vao,const Image& input,GLuint target) {
    const Settings options=settings();
    const int width=input.width,height=input.height;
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
        const GLuint targets[3]={f.edges.fbo,f.blend.fbo,target};
        for(int i=0;i<3;++i){
            drawInto(targets[i]);
            glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,input.texture);glBindSampler(1,0);
            glActiveTexture(GL_TEXTURE2);glBindTexture(GL_TEXTURE_2D,i==2?f.blend.texture:f.edges.texture);glBindSampler(2,0);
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
    glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,input.texture);glBindSampler(1,0);
    glUseProgram(f.fxaaProgram);
    glUniform4fv(f.fxaaParams,1,parameters);
    glUniform2f(f.fxaaSize,float(width),float(height));
    if(f.fxaaDecode>=0)glUniform1f(f.fxaaDecode,input.color.srgb?1.f:0.f);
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
    const WindowCopy& input=s.copy;
    if(f.target.width!=input.width||f.target.height!=input.height){
        ColorFormat color=input.color;
        if(color.srgb)color={GL_SRGB8_ALPHA8,GL_RGBA,GL_UNSIGNED_BYTE,true};
        if(!f.target.create(input.width,input.height,color)){
            f.failed=true;
            __android_log_print(ANDROID_LOG_WARN,"VirtualAntiAlias","GLES anti-aliasing target unavailable; upscaling without it");
            return 0;
        }
    }
    if(!drawAntiAlias(f,mode,s.vao,input,f.target.fbo))return 0;
    if(glGetError()!=GL_NO_ERROR){
        antiAliasFailed(f,mode);
        __android_log_print(ANDROID_LOG_WARN,"VirtualAntiAlias","GLES %s pass failed; upscaling without it",antiAliasName(mode));
        return 0;
    }
    if(f.announced!=mode){
        f.announced=mode;
        __android_log_print(ANDROID_LOG_INFO,"VirtualAntiAlias","GLES %s active on the upscaler input %dx%d",
                            antiAliasName(mode),input.width,input.height);
    }
    return f.target.texture;
}
bool initialize(State& s) {
    uint64_t pixels=uint64_t(s.historyWidth)*s.historyHeight;
    uint64_t memory=pixels*8+uint64_t((s.historyWidth+15)/16)*((s.historyHeight+15)/16)*4+4;
    const bool scaled=s.options.scale>1;
    if(scaled)memory+=uint64_t(s.width)*s.height*4;
    if(memory>uint64_t(s.options.memoryMb)*1024*1024)return false;
    glActiveTexture(GL_TEXTURE0);glGenVertexArrays(1,&s.vao);
    // A window that may be stored pre-rotated is blitted too when the copy is
    // refused, as this effect always did.
    if(!s.copies[0].create(s.width,s.height,true,scaled)||(!scaled&&!s.copies[1].create(s.width,s.height,true)))return false;
    if(scaled)for(Image& image:s.scaled)if(!image.create(s.historyWidth,s.historyHeight,s.copies[0].color))return false;
    if(!s.flow.create((s.historyWidth+15)/16,(s.historyHeight+15)/16)||!s.guide.create(1,1))return false;
    const char* sources[]={guideFragment,motionFragment,resolveFragment};
    for(int i=0;i<3;++i) { s.programs[i]=program(sources[i]);if(!s.programs[i])return false; }
    return true;
}
// Draws |stage| over all of |target|, 0 for the window (within a WindowTarget).
void use(State& s,int stage,GLuint target,int w,int h,float strength) {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,target);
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
namespace {
// A query or transform feedback still active at swap is game state that a
// draw would corrupt.
bool gameStateActive() {
    for(const GLenum kind:{GL_ANY_SAMPLES_PASSED,GL_ANY_SAMPLES_PASSED_CONSERVATIVE}){
        GLint query=0;glGetQueryiv(kind,GL_CURRENT_QUERY,&query);if(query)return true;
    }
    GLboolean feedback=GL_FALSE;glGetBooleanv(GL_TRANSFORM_FEEDBACK_ACTIVE,&feedback);
    return feedback;
}
// What an effect needs to read the window and draw over it: |surface| current
// for both in a GLES 3 context, a size, and no game state in the way (this
// frame then goes without). Returns the context, or none. Errors the game left
// behind are cleared: they must not count as a failure of the effect.
EGLContext effectContext(EGLDisplay display,EGLSurface surface,EGLint& width,EGLint& height) {
    const EGLContext context=eglGetCurrentContext();
    if(context==EGL_NO_CONTEXT||eglGetCurrentSurface(EGL_DRAW)!=surface||eglGetCurrentSurface(EGL_READ)!=surface)return EGL_NO_CONTEXT;
    if(!currentContextSupportsGles3(display)){
        static std::atomic<bool> logged{false};
        if(!logged.exchange(true))__android_log_print(ANDROID_LOG_WARN,"VirtualUpscale",
            "GLES effects need GLES 3; the game's context is %s",reinterpret_cast<const char*>(glGetString(GL_VERSION)));
        return EGL_NO_CONTEXT;
    }
    if(!eglQuerySurface(display,surface,EGL_WIDTH,&width)||!eglQuerySurface(display,surface,EGL_HEIGHT,&height)||
       width<=0||height<=0||uint64_t(width)*height>16777216||gameStateActive())return EGL_NO_CONTEXT;
    drainErrors();
    return context;
}
bool initializeColorState(ColorState& s,int width,int height,bool rotated) {
    if(!s.copy.create(width,height,!rotated))return false;
    glGenVertexArrays(1,&s.vao);
    const std::string fragment=std::string(colorFragmentHeader)+colorCorrectFunction+colorFragmentBody;
    s.program=program(fragment.c_str());
    if(!s.program)return false;
    s.correction=glGetUniformLocation(s.program,"colorCorrection");
    s.encoded=glGetUniformLocation(s.program,"colorLinear");
    return glGetError()==GL_NO_ERROR;
}
}
void drawColorCorrectionGles(EGLDisplay display,EGLSurface surface,bool rotated) {
    if(!colorCorrectionEnabled())return;
    EGLint width=0,height=0;
    const EGLContext context=effectContext(display,surface,width,height);
    if(context==EGL_NO_CONTEXT)return;
    std::lock_guard<std::mutex> lock(registry);
    colorStates.collect(context);
    Saved saved;
    auto& pointer=colorStates.find(context,surface,[&](const ColorState& s){return s.copy.width==width&&s.copy.height==height;});
    if(!pointer){
        pointer=std::make_unique<ColorState>();
        pointer->failed=!initializeColorState(*pointer,width,height,rotated);
        if(pointer->failed)__android_log_print(ANDROID_LOG_WARN,"VirtualColor","GLES color correction unavailable for this window %dx%d",width,height);
    }
    ColorState& state=*pointer;
    if(state.failed)return;
    if(!state.copy.take("VirtualColor")){state.failed=true;return;}
    const Settings options=settings();
    {
        const WindowTarget window;
        glViewport(0,0,width,height);
        glBindVertexArray(state.vao);
        glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,state.copy.texture);
        glUseProgram(state.program);
        glUniform4f(state.correction,options.colorRed,options.colorGreen,options.colorBlue,options.colorSaturation);
        glUniform1i(state.encoded,state.copy.color.srgb);
        glDrawArrays(GL_TRIANGLES,0,3);
    }
    if(glGetError()!=GL_NO_ERROR){
        state.failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualColor","GLES color correction failed; disabling for this surface");
    }else if(!state.announced){
        state.announced=true;
        __android_log_print(ANDROID_LOG_INFO,"VirtualColor","GLES color correction active %dx%d",width,height);
    }
}
void drawAntiAliasGles(EGLDisplay display,EGLSurface surface,bool rotated) {
    const int mode=antiAliasing();
    if(mode==AntiAliasOff)return;
    EGLint width=0,height=0;
    const EGLContext context=effectContext(display,surface,width,height);
    if(context==EGL_NO_CONTEXT)return;
    std::lock_guard<std::mutex> lock(registry);
    antiAliasStates.collect(context);
    Saved saved;
    auto& pointer=antiAliasStates.find(context,surface,[&](const AntiAliasState& s){return s.copy.width==width&&s.copy.height==height;});
    if(!pointer){
        pointer=std::make_unique<AntiAliasState>();
        glGenVertexArrays(1,&pointer->vao);
        pointer->failed=!pointer->copy.create(width,height,!rotated);
        if(pointer->failed)__android_log_print(ANDROID_LOG_WARN,"VirtualAntiAlias","GLES anti-aliasing unavailable for this window %dx%d",width,height);
    }
    AntiAliasState& state=*pointer;
    if(state.failed)return;
    if(!state.copy.take("VirtualAntiAlias")){state.failed=true;return;}
    {
        const WindowTarget window;
        if(!drawAntiAlias(state.pass,mode,state.vao,state.copy,0))return;
    }
    if(glGetError()!=GL_NO_ERROR){
        antiAliasFailed(state.pass,mode);
        __android_log_print(ANDROID_LOG_WARN,"VirtualAntiAlias","GLES %s pass failed; disabling it for this window",antiAliasName(mode));
        return;
    }
    if(state.pass.announced!=mode){
        state.pass.announced=mode;
        __android_log_print(ANDROID_LOG_INFO,"VirtualAntiAlias","GLES %s active %dx%d%s",antiAliasName(mode),width,height,
                            state.copy.blit?" (blitted window)":"");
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
    if(!s.copy.create(width,height,!rotated))return false;
    glGenVertexArrays(1,&s.vao);
    // Half floats keep a running average of many frames from drifting by
    // rounding; without them, 8 bits (sRGB-encoded for an sRGB window).
    ColorFormat format{GL_RGBA16F,GL_RGBA,GL_HALF_FLOAT};
    const auto create=[&]{return s.history[0].create(width,height,format,GL_NEAREST)&&s.history[1].create(width,height,format,GL_NEAREST);};
    if(!create()){
        drainErrors();
        format=ColorFormat{};
        if(s.copy.color.srgb)format.internal=GL_SRGB8_ALPHA8;
        if(!create())return false;
    }
    const std::string fragment=std::string(frameBlendFragmentHeader)+frameBlendFragmentBody;
    s.program=program(fragment.c_str());
    if(!s.program)return false;
    s.weight=glGetUniformLocation(s.program,"blendWeight");
    __android_log_print(ANDROID_LOG_INFO,"VirtualFrameBlend","GLES history %dx%d %s",width,height,
                        format.internal==GL_RGBA16F?"half float":"8-bit");
    return glGetError()==GL_NO_ERROR;
}
}
void drawFrameBlendGles(EGLDisplay display,EGLSurface surface,bool rotated,int64_t intervalNs) {
    const Settings options=settings();
    if(options.frameBlend<=0.f||options.displayHz<=0.f)return;
    EGLint width=0,height=0;
    const EGLContext context=effectContext(display,surface,width,height);
    if(context==EGL_NO_CONTEXT)return;
    std::lock_guard<std::mutex> lock(registry);
    // As far apart as the shutter is long: nothing to merge, so no copy either.
    if(intervalNs>0&&frameBlendWeight(options,intervalNs)>=.99f){
        const auto alone=blendStates.live.find({context,surface});
        if(alone!=blendStates.live.end())alone->second->valid=false;
        return;
    }
    blendStates.collect(context);
    Saved saved;
    auto& pointer=blendStates.find(context,surface,[&](const BlendState& s){return s.copy.width==width&&s.copy.height==height;});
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

    if(!state.copy.take("VirtualFrameBlend")){state.failed=true;return;}
    const int next=1-state.current;
    glUseProgram(state.program);glBindVertexArray(state.vao);glViewport(0,0,width,height);
    glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,state.history[state.current].texture);
    glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,state.copy.texture);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,state.history[next].fbo);
    glUniform1f(state.weight,weight);
    glDrawArrays(GL_TRIANGLES,0,3);
    if(weight<1.f){
        // The blend replaces the frame: drawn from the history at weight 1.
        const WindowTarget window;
        glBindTexture(GL_TEXTURE_2D,state.history[next].texture);
        glUniform1f(state.weight,1.f);
        glDrawArrays(GL_TRIANGLES,0,3);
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
namespace {
std::atomic<bool> anyRedirect{false};
// Covers the whole window with the upscaled state.copy.
bool presentUpscaled(UpscaleState& state,int width,int height) {
    const int inputWidth=state.copy.width,inputHeight=state.copy.height;
    GLuint input=state.copy.texture;
    if(const int mode=antiAliasing();mode!=AntiAliasOff)if(GLuint filtered=antiAliasUpscaleInput(state,mode))input=filtered;
    {
        const WindowTarget window;
        glViewport(0,0,width,height);
        glBindVertexArray(state.vao);
        glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,input);glBindSampler(1,0);
        glUseProgram(state.program);
        glUniform4f(state.viewport,1.f/float(inputWidth),1.f/float(inputHeight),float(inputWidth),float(inputHeight));
        glDrawArrays(GL_TRIANGLES,0,3);
    }
    if(glGetError()!=GL_NO_ERROR){
        state.failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualUpscale","GLES upscale pass failed; using system scaling for this surface");
        return false;
    }
    if(!state.announced){
        state.announced=true;
        __android_log_print(ANDROID_LOG_INFO,"VirtualUpscale","GLES upscaler active mode=%d %dx%d -> %dx%d%s",state.mode,
                            inputWidth,inputHeight,width,height,state.redirect?" (redirect)":"");
    }
    return true;
}
}
unsigned upscaleRedirectGles(EGLDisplay display,EGLSurface surface,int inputWidth,int inputHeight,int mode) {
    if(mode<=UpscaleOff||mode>UpscaleNearest||inputWidth<=0||inputHeight<=0)return 0;
    EGLContext context=eglGetCurrentContext();
    if(context==EGL_NO_CONTEXT||eglGetCurrentSurface(EGL_DRAW)!=surface||!currentContextSupportsGles3(display))return 0;
    std::lock_guard<std::mutex> lock(registry);
    upscaleStates.collect(context);
    auto found=upscaleStates.live.find({context,surface});
    if(found!=upscaleStates.live.end()){
        const UpscaleState& state=*found->second;
        if(state.redirect&&!state.failed&&state.copy.width==inputWidth&&state.copy.height==inputHeight)return state.copy.fbo;
        // Deleting a bound redirect returns that binding to the window.
        found->second->release();
        upscaleStates.live.erase(found);
    }
    drainErrors();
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
        drainErrors();
        return 0;
    }
    anyRedirect=true;
    const GLuint framebuffer=state->copy.fbo;
    upscaleStates.live[{context,surface}]=std::move(state);
    return framebuffer;
}
void releaseUpscaleRedirectGles(EGLSurface surface) {
    if(!anyRedirect.load())return;
    EGLContext context=eglGetCurrentContext();
    if(context==EGL_NO_CONTEXT)return;
    std::lock_guard<std::mutex> lock(registry);
    upscaleStates.collect(context);
    auto found=upscaleStates.live.find({context,surface});
    if(found==upscaleStates.live.end()||!found->second->redirect)return;
    found->second->release();
    upscaleStates.live.erase(found);
}
bool isUpscaleRedirectGles(unsigned framebuffer) {
    if(!framebuffer||!anyRedirect.load())return false;
    EGLContext context=eglGetCurrentContext();
    std::lock_guard<std::mutex> lock(registry);
    for(const auto& entry:upscaleStates.live)
        if(entry.first.first==context&&entry.second->redirect&&entry.second->copy.fbo==framebuffer)return true;
    auto pending=upscaleStates.retired.equal_range(context);
    for(auto it=pending.first;it!=pending.second;++it)if(it->second->redirect&&it->second->copy.fbo==framebuffer)return true;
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
    upscaleStates.collect(context);
    auto found=upscaleStates.live.find({context,surface});
    if(found!=upscaleStates.live.end()&&found->second->redirect){
        // The game rendered this frame into the redirect: it must reach the
        // window whatever its size, or nothing is shown.
        UpscaleState& state=*found->second;
        if(state.failed)return false;
        drainErrors();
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
    // Skip this frame rather than give up on the surface.
    if(gameStateActive())return true;
    drainErrors();
    Saved saved;
    auto& pointer=upscaleStates.find(context,surface,[&](const UpscaleState& s){
        return s.copy.width==inputWidth&&s.copy.height==inputHeight&&s.mode==mode;});
    if(!pointer){
        pointer=std::make_unique<UpscaleState>();
        pointer->mode=mode;
        pointer->failed=!initializeUpscaleState(*pointer,inputWidth,inputHeight,mode,rotated);
        if(pointer->failed)__android_log_print(ANDROID_LOG_WARN,"VirtualUpscale","GLES upscaler setup failed mode=%d input=%dx%d",mode,inputWidth,inputHeight);
    }
    UpscaleState& state=*pointer;
    if(state.failed)return false;
    // The game rasterized into the bottom-left inputWidth x inputHeight region
    // of the full-size back buffer. Copy it out (resolving window MSAA), then
    // cover the whole buffer with the upscaled image.
    if(!state.copy.take("VirtualUpscale")){state.failed=true;return false;}
    return presentUpscaled(state,width,height);
}
void drawGles(EGLDisplay display,EGLSurface surface,int64_t intervalNs) {
    if(!enabled())return;
    EGLint w=0,h=0;
    const EGLContext context=effectContext(display,surface,w,h);
    if(context==EGL_NO_CONTEXT)return;
    std::lock_guard<std::mutex> lock(registry);
    blurStates.collect(context);
    Saved saved;
    const Settings options=settings();
    auto& pointer=blurStates.find(context,surface,[&](const State& s){
        return s.width==w&&s.height==h&&s.options.scale==options.scale&&s.options.memoryMb==options.memoryMb;});
    if(!pointer){
        pointer=std::make_unique<State>(w,h,options);pointer->failed=!initialize(*pointer);
        if(pointer->failed)__android_log_print(ANDROID_LOG_WARN,"VirtualMotionBlur","OpenGL motion blur unavailable for this window %dx%d (history 1/%d, %d MB)",w,h,options.scale,options.memoryMb);
    }
    State& s=*pointer;if(s.failed)return;
    s.options=options;
    uint64_t now=nowNs(),delta=intervalNs>0?uint64_t(intervalNs):now-s.last;
    bool valid=s.history&&s.version==generation.load()&&delta>0&&delta<=uint64_t(options.timeoutMs)*1000000;
    s.last=now;s.version=generation.load();
    // Retain the raw image; a processed output never becomes the next history frame.
    const bool scaled=options.scale>1;
    WindowCopy& window=s.copies[scaled?0:s.write];
    if(!window.take("VirtualMotionBlur")){s.failed=true;return;}
    if(scaled){
        glBindFramebuffer(GL_READ_FRAMEBUFFER,window.fbo);glBindFramebuffer(GL_DRAW_FRAMEBUFFER,s.scaled[s.write].fbo);
        glBlitFramebuffer(0,0,w,h,0,0,s.historyWidth,s.historyHeight,GL_COLOR_BUFFER_BIT,GL_LINEAR);
    }
    if(valid){
        const auto frame=[&](unsigned i)->const Image&{return scaled?s.scaled[i]:s.copies[i];};
        const GLuint textures[]={frame(1-s.write).texture,frame(s.write).texture,s.flow.texture,s.guide.texture,frame(s.write).texture};
        for(int i=0;i<5;++i){glActiveTexture(GL_TEXTURE0+i);glBindTexture(GL_TEXTURE_2D,textures[i]);}
        glBindVertexArray(s.vao);
        float strength=options.strength*std::clamp(options.exposureMs*1000000.f/float(delta),0.1f,2.f);
        use(s,0,s.guide.fbo,1,1,strength);
        use(s,1,s.flow.fbo,s.flow.width,s.flow.height,strength);
        glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,window.texture);
        {
            const WindowTarget target;
            use(s,2,0,w,h,strength);
        }
        if(!s.announced&&options.log){s.announced=true;__android_log_print(ANDROID_LOG_INFO,"VirtualMotionBlur","OpenGL active %dx%d strength=%.2f exposure=%.2f history=%dx%d",w,h,options.strength,options.exposureMs,s.historyWidth,s.historyHeight);}
    }
    if(const GLenum error=glGetError();error!=GL_NO_ERROR){
        s.failed=true;
        __android_log_print(ANDROID_LOG_WARN,"VirtualMotionBlur","OpenGL motion blur failed (0x%x); disabling it for this window",error);
        return;
    }
    s.write=1-s.write;s.history=true;
}

void releaseSurface(EGLDisplay,EGLSurface surface){
    std::lock_guard<std::mutex> lock(registry);
    blurStates.releaseSurface(surface);colorStates.releaseSurface(surface);upscaleStates.releaseSurface(surface);
    antiAliasStates.releaseSurface(surface);blendStates.releaseSurface(surface);
}
void releaseContext(EGLContext context){
    std::lock_guard<std::mutex> lock(registry);
    blurStates.releaseContext(context);colorStates.releaseContext(context);upscaleStates.releaseContext(context);
    antiAliasStates.releaseContext(context);blendStates.releaseContext(context);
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
