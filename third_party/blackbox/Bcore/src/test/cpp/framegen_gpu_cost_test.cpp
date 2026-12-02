// Exercise production programs at Minecraft resolution; queries are collected
// asynchronously by the production timer collector. No UI or game needed.
#include "../../main/cpp/MotionBlur/Gles.cpp"
#include <cassert>
#include <cstdio>
using namespace virtual_blur;
int main(){
 setbuf(stdout,nullptr);
 auto d=eglGetDisplay(EGL_DEFAULT_DISPLAY);assert(eglInitialize(d,nullptr,nullptr));
 EGLint attrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,0x40,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_NONE};
 EGLConfig cfg;EGLint n;assert(eglChooseConfig(d,attrs,&cfg,1,&n)&&n);
 EGLint sz[]={EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE},ver[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
 auto surface=eglCreatePbufferSurface(d,cfg,sz);auto ctx=eglCreateContext(d,cfg,EGL_NO_CONTEXT,ver);assert(eglMakeCurrent(d,surface,surface,ctx));
 // Exercise full production flow + recovered metadata handle exchange, not
 // only standalone shader resolve. Compare all fifteen phases to geometry.
 {
  FrameGenState square(ctx,256,128);assert(initializeFrameGen(square));
  GLuint out;glGenTextures(1,&out);assert(allocateFrameGenTexture(out,256,128));
  auto image=[](int at){std::vector<unsigned char> p(256*128*4);for(int y=0;y<128;++y)for(int x=0;x<256;++x){int k=(y*256+x)*4;p[k+3]=255;if(y>=40&&y<80&&x>=at&&x<at+40)p[k]=p[k+1]=p[k+2]=255;}return p;};
  square.write=1;
  for(int x:{0,48,96,144,192,240}){
   for(int i=0;i<2;++i){auto p=image(x+48*i);glBindTexture(GL_TEXTURE_2D,square.frames[i?square.write:1-square.write]);glTexSubImage2D(GL_TEXTURE_2D,0,0,0,256,128,GL_RGBA,GL_UNSIGNED_BYTE,p.data());}
   square.flowReady=false;
   for(int phase=1;phase<16;++phase){drawFrameGen(square,float(phase)/16,false,out);glBindFramebuffer(GL_READ_FRAMEBUFFER,square.fbo);
    auto expected=image(x+3*phase),actual=expected;glReadPixels(0,0,256,128,GL_RGBA,GL_UNSIGNED_BYTE,actual.data());
    for(size_t i=0;i<actual.size();++i)if(std::abs(int(actual[i])-int(expected[i]))>2){printf("square mismatch x=%d phase=%d byte=%zu actual=%u expected=%u\n",x,phase,i,actual[i],expected[i]);abort();}
   }
   square.write=1-square.write;
  }
  square.release();glDeleteTextures(1,&out);puts("production metadata exchange: PASS");
 }
 FrameGenState s(ctx,2376,1080);assert(initializeFrameGen(s));
 GLuint result;glGenTextures(1,&result);assert(allocateFrameGenTexture(result,2376,1080));
 // A deterministic textured scene undergoing a continuous pan with an occluder.
 std::vector<unsigned char> bytes(2376*1080*4);
 FrameGenerationGpuTimers timers(true);
 for(int frame=0;frame<18;++frame){
  for(int y=0;y<1080;++y)for(int x=0;x<2376;++x){int p=(y*2376+x)*4;int u=x+frame*7;
   bytes[p]=(u*13+y*3)%256;bytes[p+1]=(u/17+y/13)%2?200:50;bytes[p+2]=(u*3+y*7)%256;bytes[p+3]=255;
   if(x>900&&x<1150&&y>300&&y<900){bytes[p]=20;bytes[p+1]=40;bytes[p+2]=180;}
  }
  glBindTexture(GL_TEXTURE_2D,s.frames[s.write]);glTexSubImage2D(GL_TEXTURE_2D,0,0,0,2376,1080,GL_RGBA,GL_UNSIGNED_BYTE,bytes.data());
  if(frame)for(int i=1;i<4;++i)drawFrameGen(s,float(i)/4,false,result,false,&timers);
  s.write=1-s.write;s.flowReady=false;glFlush();
  std::this_thread::sleep_for(std::chrono::milliseconds(33));timers.poll();
 }
 // Bounded test-only drain so late query results are reported.
 for(int i=0;i<100;++i){timers.poll();std::this_thread::sleep_for(std::chrono::milliseconds(10));}
 assert(glGetError()==GL_NO_ERROR);timers.release();s.release();puts("production full-resolution pan: PASS");
}
