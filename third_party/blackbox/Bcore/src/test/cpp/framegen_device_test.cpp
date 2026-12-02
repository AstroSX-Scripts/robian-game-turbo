// Standalone Android EGL regression, no Activity or game session required.
// Build with NDK clang++, -lEGL -lGLESv3 -landroid -ldl, and run through adb shell.
#include "../../main/cpp/MotionBlur/FrameGenerationShaders.h"
#include "../../main/cpp/MotionBlur/FrameGenerationReadback.h"
#include "../../main/cpp/MotionBlur/FrameGenerationDisplayClock.h"
#include <chrono>
#include <thread>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <vector>
#include <string>
using namespace virtual_blur;
GLuint compile(GLenum kind,const char* source){
    GLuint s=glCreateShader(kind);glShaderSource(s,1,&source,nullptr);glCompileShader(s);
    GLint ok=0;glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
    if(!ok){char log[8192]{};glGetShaderInfoLog(s,sizeof(log),nullptr,log);puts(log);}assert(ok);return s;
}
GLuint program(const char* source,const char* define=""){
    std::string text=source;text.insert(text.find('\n')+1,define);source=text.c_str();
    auto p=glCreateProgram();
    auto v=compile(GL_VERTEX_SHADER,"#version 300 es\nprecision highp float;out vec2 uv;void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);uv=p;gl_Position=vec4(p*2.-1.,0,1);}");
    auto f=compile(GL_FRAGMENT_SHADER,source);glAttachShader(p,v);glAttachShader(p,f);glLinkProgram(p);
    GLint ok=0;glGetProgramiv(p,GL_LINK_STATUS,&ok);if(!ok){char log[8192]{};glGetProgramInfoLog(p,sizeof(log),nullptr,log);puts(log);}assert(ok);glDeleteShader(v);glDeleteShader(f);return p;
}
std::vector<unsigned char> frame(int x){
    std::vector<unsigned char> v(256*128*4,0);
    for(int y=0;y<128;++y)for(int i=0;i<256;++i){
        auto p=(y*256+i)*4;v[p+3]=255;
        if(y>=40&&y<80&&i>=x&&i<x+40)v[p]=v[p+1]=v[p+2]=255;
    }return v;
}
GLuint textures[5];
void upload(int unit,int w,int h,const void* bytes){
    glActiveTexture(GL_TEXTURE0+unit);glBindTexture(GL_TEXTURE_2D,textures[unit]);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,bytes);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
}
void draw(GLuint p,int w,int h,float phase,int temporal){
    glUseProgram(p);
    const char* names[]={"currentIsolated","previousFrame","currentFrame","forwardFlow","backwardFlow","globalFlow","previousIsolated"};
    int units[]={3,0,1,2,3,4,4};
    for(int i=0;i<7;++i)glUniform1i(glGetUniformLocation(p,names[i]),units[i]);
    glUniform1i(glGetUniformLocation(p,"fgMode"),1);glUniform1i(glGetUniformLocation(p,"fgTemporalValid"),temporal);
    glUniform2f(glGetUniformLocation(p,"fgExtent"),128,64);glUniform1f(glGetUniformLocation(p,"fgPhase"),phase);
    glViewport(0,0,w,h);glDrawArrays(GL_TRIANGLES,0,3);assert(glGetError()==GL_NO_ERROR);
}
int main(){
    setbuf(stdout,nullptr);
    auto d=eglGetDisplay(EGL_DEFAULT_DISPLAY);assert(eglInitialize(d,nullptr,nullptr));
    EGLint attrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
    EGLConfig cfg;EGLint n;assert(eglChooseConfig(d,attrs,&cfg,1,&n)&&n);
    EGLint size[]={EGL_WIDTH,256,EGL_HEIGHT,128,EGL_NONE},ver[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
    auto surf=eglCreatePbufferSurface(d,cfg,size);auto ctx=eglCreateContext(d,cfg,EGL_NO_CONTEXT,ver);
    assert(eglMakeCurrent(d,surf,surf,ctx));printf("GPU: %s\nGL: %s\n",glGetString(GL_RENDERER),glGetString(GL_VERSION));
    puts("compile isolated");auto isolated=program(frameGenIsolatedFragment,"#define FG_MEASURE_PASS\n");
    auto recovery=program(frameGenIsolatedFragment,"#define FG_RECOVERY_PASS\n");puts("compile resolve");auto resolve=program(frameGenResolveFragment);
    // Also compile both mandatory and compatibility paths on the actual driver.
    auto motion=program(frameGenMotionFragment),compat=program(frameGenCompatResolveFragment);
    glGenTextures(5,textures);std::array<unsigned char,16> metadata{};
    unsigned char empty[]={128,128,0,0};upload(2,1,1,empty);upload(3,1,1,empty);upload(4,4,1,metadata.data());
    for(int x:{0,1,167,168,169}){
        upload(0,256,128,frame(x).data());upload(1,256,128,frame(x+48).data());
        draw(isolated,4,1,0,0);glReadPixels(0,0,4,1,GL_RGBA,GL_UNSIGNED_BYTE,metadata.data());
        assert(metadata[4]||metadata[5]||metadata[6]||metadata[7]);upload(4,4,1,metadata.data());
        for(int i=1;i<16;++i){
            draw(resolve,256,128,float(i)/16,0);auto expected=frame(x+3*i),pixels=expected;
            glReadPixels(0,0,256,128,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
            int maxError=0;for(size_t j=0;j<pixels.size();++j)maxError=std::max(maxError,std::abs(int(pixels[j])-expected[j]));
            if(maxError>2)printf("FAIL x=%d phase=%d/16 error=%d\n",x,i,maxError);assert(maxError<=2);
        }
    }
    upload(0,256,128,frame(40).data());upload(1,256,128,frame(88).data());
    std::array<unsigned char,16> rejected{};upload(3,4,1,rejected.data());
    draw(recovery,4,1,0,1);glReadPixels(0,0,4,1,GL_RGBA,GL_UNSIGNED_BYTE,metadata.data());
    assert(metadata[10]==255&&metadata[11]==1);
    upload(4,4,1,metadata.data());
    for(int i=1;i<16;++i){
        draw(resolve,256,128,float(i)/16,1);auto expected=frame(40+3*i),pixels=expected;
        glReadPixels(0,0,256,128,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        for(size_t j=0;j<pixels.size();++j)assert(std::abs(int(pixels[j])-expected[j])<=2);
    }
    // Exercise the same bounded, non-waiting fence state used by diagnostics.
    std::array<MotionReadback,3> readbacks{};
    for(auto& readback:readbacks){
        assert(readback.available());glGenBuffers(1,&readback.pbo);
        glBindBuffer(GL_PIXEL_PACK_BUFFER,readback.pbo);glBufferData(GL_PIXEL_PACK_BUFFER,4,nullptr,GL_STREAM_READ);
        glReadPixels(0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);assert(readback.arm());assert(!readback.available());
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
    for(auto& readback:readbacks){
        bool ready=false;
        for(unsigned i=0;i<1000&&!ready;++i){ready=readback.ready();if(!ready)std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        assert(ready&&readback.available());
        glBindBuffer(GL_PIXEL_PACK_BUFFER,readback.pbo);
        auto* data=static_cast<unsigned char*>(glMapBufferRange(GL_PIXEL_PACK_BUFFER,0,4,GL_MAP_READ_BIT));
        assert(data&&data[3]==255);glUnmapBuffer(GL_PIXEL_PACK_BUFFER);readback.release();
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER,0);puts("PASS asynchronous PBO ring: no in-flight slot reuse, zero-timeout polling");
    FrameGenerationDisplayClock clock(8333333);clock.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    printf("Display clock: source=%d refresh=%.3f phase=%llu\n",clock.source(),1e9/clock.period(),(unsigned long long)clock.phase());
    assert(clock.source()>0&&clock.phase()>0);clock.stop();
    glDeleteProgram(recovery);
    puts("PASS device recovery: forced rejected metadata, all 15 phases");
    puts("PASS device boundary images: 5 positions x 15 phases; all five GLES programs compile");
    glDeleteProgram(isolated);glDeleteProgram(resolve);glDeleteProgram(motion);glDeleteProgram(compat);glDeleteTextures(5,textures);
    eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);eglDestroyContext(d,ctx);eglDestroySurface(d,surf);eglTerminate(d);
}
