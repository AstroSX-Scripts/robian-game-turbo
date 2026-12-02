// Pixel/fence regression across unrelated producer and worker share groups.
#include "../../main/cpp/MotionBlur/Gles.cpp"
#include <cassert>
#include <cstdio>
using namespace virtual_blur;
int main(){
 setbuf(stdout,nullptr);auto d=eglGetDisplay(EGL_DEFAULT_DISPLAY);assert(eglInitialize(d,nullptr,nullptr));
 EGLConfig cfg;EGLint n;EGLint attrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,0x40,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};assert(eglChooseConfig(d,attrs,&cfg,1,&n)&&n);
 EGLint size[]={EGL_WIDTH,256,EGL_HEIGHT,128,EGL_NONE},version[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
 auto surface=eglCreatePbufferSurface(d,cfg,size);auto producer=eglCreateContext(d,cfg,EGL_NO_CONTEXT,version);auto worker=eglCreateContext(d,cfg,EGL_NO_CONTEXT,version);assert(producer!=EGL_NO_CONTEXT&&worker!=EGL_NO_CONTEXT);
 auto native=eglCreateContext(d,cfg,worker,version);assert(native!=EGL_NO_CONTEXT);assert(loadSurfaceControlApi());
 auto createImage=(PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");auto destroyImage=(PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");auto client=(PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC)eglGetProcAddress("eglGetNativeClientBufferANDROID");auto bindImage=(PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");auto fence=(PFNEGLCREATESYNCKHRPROC)eglGetProcAddress("eglCreateSyncKHR");auto poll=(PFNEGLCLIENTWAITSYNCKHRPROC)eglGetProcAddress("eglClientWaitSyncKHR");auto destroy=(PFNEGLDESTROYSYNCKHRPROC)eglGetProcAddress("eglDestroySyncKHR");assert(createImage&&destroyImage&&client&&bindImage&&fence&&poll&&destroy);
 AHardwareBuffer_Desc desc{};desc.width=256;desc.height=128;desc.layers=1;desc.format=AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;desc.usage=AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT|AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
 AHardwareBuffer* buffer=nullptr;assert(surfaceControlApi.allocateBuffer(&desc,&buffer)==0);auto image=createImage(d,EGL_NO_CONTEXT,EGL_NATIVE_BUFFER_ANDROID,client(buffer),nullptr);assert(image!=EGL_NO_IMAGE_KHR);
 assert(eglMakeCurrent(d,surface,surface,producer));GLuint ids[64];glGenTextures(64,ids);auto source=ids[63];glBindTexture(GL_TEXTURE_2D,source);bindImage(GL_TEXTURE_2D,image);
 assert(eglMakeCurrent(d,surface,surface,worker));assert(!glIsTexture(source));GLuint imported;glGenTextures(1,&imported);glBindTexture(GL_TEXTURE_2D,imported);bindImage(GL_TEXTURE_2D,image);GLuint fbo;glGenFramebuffers(1,&fbo);glBindFramebuffer(GL_FRAMEBUFFER,fbo);glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,imported,0);assert(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
 auto ready=[&](EGLSyncKHR sync){for(int i=0;i<1000;++i){auto status=poll(d,sync,0,0);if(status==EGL_CONDITION_SATISFIED_KHR)return;assert(status==EGL_TIMEOUT_EXPIRED_KHR);std::this_thread::sleep_for(std::chrono::milliseconds(1));}assert(false);};
 for(int i=0;i<32;++i){
  assert(eglMakeCurrent(d,surface,surface,producer));glBindFramebuffer(GL_FRAMEBUFFER,0);glClearColor(float(i%2),0.25f,0.5f,1);glClear(GL_COLOR_BUFFER_BIT);assert(copyFrameGenBackBuffer(source,256,128,true)==GL_NO_ERROR);auto capture=fence(d,EGL_SYNC_FENCE_KHR,nullptr);assert(capture!=EGL_NO_SYNC_KHR);glFlush();
  assert(eglMakeCurrent(d,surface,surface,worker));ready(capture);destroy(d,capture);glBindFramebuffer(GL_FRAMEBUFFER,fbo);unsigned char pixel[4];glReadPixels(100,50,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel);assert(pixel[0]==(i%2?255:0)&&pixel[1]>=63&&pixel[1]<=64&&pixel[2]>=127&&pixel[2]<=128);auto read=fence(d,EGL_SYNC_FENCE_KHR,nullptr);glFlush();
  assert(eglMakeCurrent(d,surface,surface,native));assert(glIsTexture(imported));auto nativeRead=fence(d,EGL_SYNC_FENCE_KHR,nullptr);glFlush();
  assert(eglMakeCurrent(d,surface,surface,producer));ready(read);ready(nativeRead);destroy(d,read);destroy(d,nativeRead);
 }
 // Retire the producer import while its context remains alive. The worker
 // sibling must keep the AHB pixels intact, and a dead owner cannot be reused.
 auto owner=captureOwner(producer);
 {std::lock_guard<std::mutex> lock(owner->mutex);owner->retired.push_back(source);pendingCaptureImports.fetch_add(1);}
 drainDirectCaptureImports();assert(!glIsTexture(source));assert(pendingCaptureImports.load()==0);
 releaseContext(producer);assert(!owner->live);assert(captureOwner(producer)!=owner);
 assert(eglMakeCurrent(d,surface,surface,worker));glBindFramebuffer(GL_FRAMEBUFFER,fbo);unsigned char retained[4];glReadPixels(100,50,1,1,GL_RGBA,GL_UNSIGNED_BYTE,retained);assert(retained[0]==255);assert(glIsTexture(imported));
 assert(eglMakeCurrent(d,surface,surface,producer));
 assert(glGetError()==GL_NO_ERROR);glDeleteTextures(64,ids);destroyImage(d,image);surfaceControlApi.releaseBuffer(buffer);puts("isolated capture: 32 producer/worker/native fence and pixel epochs PASS");
}
