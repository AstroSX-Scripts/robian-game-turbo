#pragma once
#include <android/log.h>
#include <cstdint>
namespace virtual_blur {
inline void reportMotion(const char* api,const uint8_t* metadata,const uint8_t* samples,unsigned count){
    auto displacement=[](const uint8_t* p,int axis){
        if(!(p[0]||p[1]||p[2]||p[3]))return 0.f;
        int code=int(p[axis])*256+p[axis+2];
        if(axis==0)code%=32768;
        return float(code-(axis==0?16384:32768))/8.f;
    };
    bool accepted=metadata[4]||metadata[5]||metadata[6]||metadata[7];
    unsigned fallback=0;double confidence=0;
    for(unsigned i=0;i<count;++i){fallback+=samples[4*i]>127;confidence+=samples[4*i+1]/255.0;}
    __android_log_print(ANDROID_LOG_INFO,"VirtualFrameGenRecovery",
        "api=%s isolatedAccepted=%d rejectReason=%u isolatedConfidence=%.3f previousDisplacement=(%.3f,%.3f) currentDisplacement=(%.3f,%.3f) units=halfResolutionPixels recovery=%d recoveryAge=%u midpointEndpointFallback=%u/%u midpointFlowConfidence=%.3f",
        api,accepted,metadata[8],metadata[9]/255.0,
        displacement(metadata+12,0),displacement(metadata+12,1),
        displacement(metadata+4,0),displacement(metadata+4,1),metadata[10]>127,metadata[11],fallback,count,count?confidence/count:-1.0);
}
}
