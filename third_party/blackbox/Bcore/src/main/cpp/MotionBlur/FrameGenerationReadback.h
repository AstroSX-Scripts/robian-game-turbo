#pragma once
#include <GLES3/gl3.h>
namespace virtual_blur {
struct MotionReadback {
    GLuint pbo=0;GLsync fence=nullptr;unsigned samples=0;bool broken=false;
    bool available()const{return !fence&&!broken;}
    bool arm(){
        fence=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
        if(!fence)broken=true;
        glFlush();return !broken;
    }
    bool ready(){
        if(!fence)return false;
        const GLenum status=glClientWaitSync(fence,0,0); // Never wait for the GPU.
        if(status==GL_TIMEOUT_EXPIRED)return false;
        glDeleteSync(fence);fence=nullptr;
        if(status!=GL_ALREADY_SIGNALED&&status!=GL_CONDITION_SATISFIED){broken=true;return false;}
        return true;
    }
    void release(){if(fence)glDeleteSync(fence);if(pbo)glDeleteBuffers(1,&pbo);fence=nullptr;pbo=0;}
};
}
