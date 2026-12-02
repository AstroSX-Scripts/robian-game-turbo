// Device A/B regression using recorded source pixels. Alternates order,
// excludes upload and readback from elapsed queries, and compares every byte.
// Synchronous readback is restricted to this offline test executable.
#include "../../main/cpp/MotionBlur/Gles.cpp"
#include <cstdio>
#include <cassert>
#include <fstream>
using namespace virtual_blur;
// Supply 18 RGBA frames at 2376x1080 and the frozen GLSL fixture.
std::string exhaustive(const char* source,const char* signature,const char* path){
 std::ifstream file(path);assert(file.good());std::string ref((std::istreambuf_iterator<char>(file)),{}),current(source);
 auto span=[&](const std::string& text){auto start=text.find(signature);assert(start!=std::string::npos);auto end=text.find('{',start)+1;int depth=1;while(depth){assert(end<text.size());depth+=(text[end]=='{')-(text[end]=='}');++end;}return std::make_pair(start,end);};
 auto a=span(current),b=span(ref);return current.replace(a.first,a.second-a.first,ref.substr(b.first,b.second-b.first));
}
int main(int argc,char** argv){assert(argc==4);const bool flow=std::string(argv[2])=="flow";setbuf(stdout,nullptr);
auto d=eglGetDisplay(EGL_DEFAULT_DISPLAY);assert(eglInitialize(d,0,0));EGLConfig cfg;EGLint n;
EGLint attrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,0x40,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_NONE};assert(eglChooseConfig(d,attrs,&cfg,1,&n)&&n);
EGLint sz[]={EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE},ver[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};auto surface=eglCreatePbufferSurface(d,cfg,sz);auto ctx=eglCreateContext(d,cfg,EGL_NO_CONTEXT,ver);assert(eglMakeCurrent(d,surface,surface,ctx));
FrameGenState s(ctx,2376,1080);assert(initializeFrameGen(s));auto resolver=s.programs[2],modern=s.programs[flow?1:2];auto source=exhaustive(flow?frameGenMotionFragment:frameGenResolveFragment,flow?"void consider(":"float evaluate(",argv[3]);auto old=program(source.c_str());assert(old);glUseProgram(old);const char* samplers[]={"previousFrame","currentFrame",flow?"coarseSeed":"forwardFlow","backwardFlow","globalFlow"};for(int unit=0;unit<5;++unit)glUniform1i(glGetUniformLocation(old,samplers[unit]),unit);
GLuint out;glGenTextures(1,&out);assert(allocateFrameGenTexture(out,2376,1080));
auto begin=(PFNGLBEGINQUERYEXTPROC)eglGetProcAddress("glBeginQueryEXT");auto end=(PFNGLENDQUERYEXTPROC)eglGetProcAddress("glEndQueryEXT");auto gen=(PFNGLGENQUERIESEXTPROC)eglGetProcAddress("glGenQueriesEXT");auto get=(PFNGLGETQUERYOBJECTUI64VEXTPROC)eglGetProcAddress("glGetQueryObjectui64vEXT");auto available=(PFNGLGETQUERYOBJECTUIVEXTPROC)eglGetProcAddress("glGetQueryObjectuivEXT");assert(begin&&end&&gen&&get&&available);GLuint query[2];gen(2,query);double totals[2]{};unsigned counts[2]{};unsigned maxError=0;
std::ifstream input(argv[1],std::ios::binary);assert(input.good());std::vector<unsigned char> bytes(2376*1080*4),images[2];images[0].resize(flow?s.flowWidth*s.flowHeight*4:bytes.size());images[1].resize(bytes.size());
for(int frame=0;frame<18;++frame){input.read((char*)bytes.data(),bytes.size());assert(input.gcount()==bytes.size());glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,s.frames[s.write]);glTexSubImage2D(GL_TEXTURE_2D,0,0,0,2376,1080,GL_RGBA,GL_UNSIGNED_BYTE,bytes.data());
if(frame){s.programs[2]=resolver;drawFrameGen(s,0.5f,false,out); // estimate once before either timed resolve
for(int phase=1;phase<(flow?2:4);++phase){for(int order=0;order<2;++order){int version=(frame+phase+order)%2;auto p=version?modern:old;
if(flow){glUseProgram(p);glBindVertexArray(s.vao);glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,s.frames[1-s.write]);glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,s.frames[s.write]);glActiveTexture(GL_TEXTURE2);glBindTexture(GL_TEXTURE_2D,s.coarse[0]);glUniform1i(glGetUniformLocation(p,"fgMode"),1);glUniform1i(glGetUniformLocation(p,"fgFine"),1);glUniform1i(glGetUniformLocation(p,"fgReverse"),0);glUniform1i(glGetUniformLocation(p,"fgTemporalValid"),0);glUniform2f(glGetUniformLocation(p,"fgExtent"),1188,540);glBindFramebuffer(GL_FRAMEBUFFER,s.fbo);glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.flow[version],0);glViewport(0,0,s.flowWidth,s.flowHeight);}
else s.programs[2]=p;
begin(GL_TIME_ELAPSED_EXT,query[version]);if(flow)glDrawArrays(GL_TRIANGLES,0,3);else drawFrameGen(s,float(phase)/4,false,out);end(GL_TIME_ELAPSED_EXT);glBindFramebuffer(GL_READ_FRAMEBUFFER,s.fbo);glReadPixels(0,0,flow?s.flowWidth:2376,flow?s.flowHeight:1080,GL_RGBA,GL_UNSIGNED_BYTE,images[version].data());
GLuint ready=0;available(query[version],GL_QUERY_RESULT_AVAILABLE_EXT,&ready);GLint disjoint=0;glGetIntegerv(GL_GPU_DISJOINT_EXT,&disjoint);if(ready&&!disjoint&&frame>2){GLuint64 elapsed=0;get(query[version],GL_QUERY_RESULT_EXT,&elapsed);totals[version]+=elapsed/1e6;++counts[version];}}
for(size_t i=0;i<images[0].size();++i)maxError=std::max(maxError,unsigned(std::abs(int(images[0][i])-int(images[1][i]))));}}
s.write=1-s.write;s.flowReady=false;}
printf("stage=%s referenceAvgMs=%.3f optimizedAvgMs=%.3f referenceSamples=%u optimizedSamples=%u maxPixelDifference=%u\n",flow?"fineFlow":"resolve",totals[0]/counts[0],totals[1]/counts[1],counts[0],counts[1],maxError);assert(maxError<=2);assert(glGetError()==GL_NO_ERROR);
}