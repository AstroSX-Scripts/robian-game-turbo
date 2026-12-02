#pragma once
namespace virtual_blur {
inline constexpr char frameGenMotionFragment[]=R"FG(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
uniform sampler2D previousFrame,currentFrame,coarseSeed;
uniform vec2 fgExtent;
uniform int fgReverse,fgFine,fgMode,fgTemporalValid;
in vec2 uv;
out vec4 color;

float difference(vec3 a, vec3 b) {
    return dot(abs(a-b),vec3(0.25,0.5,0.25));
}
bool inside(vec2 p) {
    return all(greaterThanEqual(p,vec2(0))) && all(lessThanEqual(p,vec2(1)));
}
vec2 decode(vec4 v) { return (v.xy*255.0-128.0)*0.5; }

 // Estimate one coherent translation from a sparse set of coarse field votes.
 // Score all candidates by consensus, rather than averaging foreground outliers.
vec4 globalMotion(sampler2D field) {
    vec4 votes[25];
    for(int i=0;i<25;++i) votes[i]=textureLod(field,(vec2(i%5,i/5)+0.5)/5.0,0.0);
    float bestScore=0.0;vec2 best=vec2(0);
    for(int i=0;i<25;++i) {
        vec2 v=decode(votes[i]);
        float score=0.0;
        for(int j=0;j<25;++j) {
            float dist=length(v-decode(votes[j]));
            score+=votes[j].z*(1.0-smoothstep(2.0,5.0,dist));
        }
        if(score>bestScore){bestScore=score;best=v;}
    }
    vec2 sum=vec2(0);float total=0.0;
    for(int j=0;j<25;++j) {
        float weight=votes[j].z*(1.0-smoothstep(2.0,5.0,length(best-decode(votes[j]))));
        sum+=weight*decode(votes[j]);total+=weight;
    }
    if(total>0.001)best=sum/total;
    return vec4((round(best*2.0)+128.0)/255.0,clamp(bestScore/25.0,0.0,1.0),0.0);
}

const vec2 taps[9]=vec2[](vec2(0),vec2(-1,0),vec2(1,0),vec2(0,-1),vec2(0,1),
                        vec2(-1,-1),vec2(1,-1),vec2(-1,1),vec2(1,1));
float patchCost(sampler2D target,vec2 p,vec2 offset,vec2 invExtent,float radius,vec3 refs[9]) {
    if (!inside(p+offset*invExtent)) return 1.0;
    float error=0.0;
    for(int i=0;i<9;++i) {
        vec2 at=clamp(p+(taps[i]*radius+offset)*invExtent,0.5*invExtent,1.0-0.5*invExtent);
        error+=difference(refs[i],textureLod(target,at,0.0).rgb);
    }
    return error/9.0;
}
void consider(sampler2D target,vec2 p,vec2 candidate,vec2 invExtent,float radius,
              vec3 refs[9],inout vec2 best,inout float cost,inout float score) {
    candidate=clamp(candidate,vec2(-63),vec2(63));
    float error=patchCost(target,p,candidate,invExtent,radius,refs);
    float rank=error+0.00008*length(candidate);
    if(rank<score) { best=candidate;cost=error;score=rank; }
}
vec4 estimate(sampler2D source,sampler2D target,sampler2D seed,vec2 p,vec2 extent,bool fine,int mode,bool temporal) {
    vec2 invExtent=1.0/extent;
    float radius=fine?(mode==1?3.0:2.0):8.0;
    vec3 refs[9];
    for(int i=0;i<9;++i)
        refs[i]=textureLod(source,clamp(p+taps[i]*radius*invExtent,0.5*invExtent,1.0-0.5*invExtent),0.0).rgb;
    vec2 best=vec2(0);
    float zero=patchCost(target,p,best,invExtent,radius,refs),cost=zero,score=zero;
    if(zero<0.004) return vec4(vec2(128.0/255.0),1.0,zero);
    if(fine || (temporal && (mode==4||mode==5))) {
        // Select a coarse parent using the actual fine patch cost instead of
        // blindly interpolating across motion boundaries.
        ivec2 size=textureSize(seed,0);
        ivec2 cell=ivec2(floor(p*vec2(size)-0.5));
        for(int y=0;y<2;++y) for(int x=0;x<2;++x) {
            vec4 v=texelFetch(seed,clamp(cell+ivec2(x,y),ivec2(0),size-1),0);
            consider(target,p,decode(v),invExtent,radius,refs,best,cost,score);
        }
    }
    // Coarse grid searches the large motion range; fine grid refines locally.
    int levels=fine?(mode==1?4:5):6;
    for(int level=0;level<6;++level) {
        if(level>=levels || cost<0.002) break;
        float stepSize=exp2(float((fine?3:5)-level));
        vec2 center=best;
        for(int i=1;i<9;++i)
            consider(target,p,center+taps[i]*stepSize,invExtent,radius,refs,best,cost,score);
    }
    if(fine && mode>=2){
        // Extra subpixel refinement, including alternatives at larger offsets.
        vec2 center=best;
        for(int i=1;i<9;++i) consider(target,p,center+taps[i]*2.0,invExtent,radius,refs,best,cost,score);
        center=best;
        for(int i=1;i<9;++i) consider(target,p,center+taps[i]*0.5,invExtent,radius,refs,best,cost,score);
    }
    float variation=0.0;
    for(int i=1;i<9;++i) variation=max(variation,difference(refs[0],refs[i]));
    float improvement=max(0.0,zero-cost)/max(zero,0.008);
    float confidence=(1.0-smoothstep(0.035,0.15,cost))*
        smoothstep(0.04,0.45,improvement)*mix(0.35,1.0,smoothstep(0.008,0.065,variation));
    // Vectors remain in half-resolution motion-image pixels on both grids.
    return vec4((round(best*2.0)+128.0)/255.0,confidence,clamp(cost,0.0,1.0));
}
float midpointCost(sampler2D a,sampler2D b,vec2 p,vec2 v,vec2 invExtent,float radius) {
    vec2 shift=0.5*v*invExtent;
    if(!inside(p-shift)||!inside(p+shift))return 1.0;
    float error=0.0;
    for(int i=0;i<9;++i){
        vec2 at=p+taps[i]*radius*invExtent;
        error+=difference(textureLod(a,clamp(at-shift,0.0,1.0),0.0).rgb,
                          textureLod(b,clamp(at+shift,0.0,1.0),0.0).rgb);
    }
    return error/9.0;
}
vec4 midpoint(sampler2D a,sampler2D b,sampler2D seed,vec2 p,vec2 extent,bool fine){
    vec2 inv=1.0/extent,best=vec2(0);
    float radius=fine?3.0:8.0;
    float zero=midpointCost(a,b,p,best,inv,radius),cost=zero,score=zero;
    if(fine){
        vec2 v=decode(textureLod(seed,p,0.0));
        float e=midpointCost(a,b,p,v,inv,radius);
        if(e<score){best=v;cost=e;score=e;}
    }
    for(int level=0;level<6;++level){
        float stepSize=exp2(float((fine?3:5)-level));
        vec2 center=best;
        for(int i=1;i<9;++i){
            vec2 v=clamp(center+taps[i]*stepSize,vec2(-63),vec2(63));
            float e=midpointCost(a,b,p,v,inv,radius),rank=e+0.00012*length(v);
            if(rank<score){score=rank;cost=e;best=v;}
        }
    }
    float q=(1.0-smoothstep(0.025,0.14,cost))*smoothstep(0.04,0.35,(zero-cost)/max(zero,0.008));
    return vec4((round(best*2.0)+128.0)/255.0,q,clamp(cost,0.0,1.0));
}


void main() {
    if(fgFine==2){color=globalMotion(coarseSeed);return;}
    if(fgMode==3){
        if(fgReverse==0)color=midpoint(previousFrame,currentFrame,coarseSeed,uv,fgExtent,fgFine!=0);
        else color=midpoint(currentFrame,previousFrame,coarseSeed,uv,fgExtent,fgFine!=0);
    }else if(fgReverse==0)color=estimate(previousFrame,currentFrame,coarseSeed,uv,fgExtent,fgFine!=0,fgMode,fgTemporalValid!=0);
    else color=estimate(currentFrame,previousFrame,coarseSeed,uv,fgExtent,fgFine!=0,fgMode,fgTemporalValid!=0);
}
)FG";
inline constexpr char frameGenResolveFragment[]=R"FG(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
uniform sampler2D previousFrame,currentFrame,forwardFlow,backwardFlow,globalFlow;
uniform vec2 fgExtent;
uniform float fgPhase;
uniform int fgMode;
in vec2 uv;
out vec4 color;

float difference(vec3 a,vec3 b) { return dot(abs(a-b),vec3(0.25,0.5,0.25)); }
bool inside(vec2 p) { return all(greaterThanEqual(p,vec2(0))) && all(lessThanEqual(p,vec2(1))); }
vec2 decode(vec4 v) { return (v.xy*255.0-128.0)*0.5; }
vec4 sampleOld(vec2 p) { return textureLod(previousFrame,p,0.0); }
vec4 sampleNew(vec2 p) { return textureLod(currentFrame,p,0.0); }

// Evaluate a single coherent displacement for both endpoints. Independent
// endpoint warps can bend geometry when the two block matches disagree.
float evaluate(vec2 uv,float t,vec2 extent,vec2 displacement,out vec2 a,out vec2 b) {
    a=uv-t*displacement/extent;
    b=uv+(1.0-t)*displacement/extent;
    if(!inside(a)||!inside(b)) return 0.0;
    vec4 f=textureLod(forwardFlow,a,0.0),r=textureLod(backwardFlow,b,0.0);
    float residual=length(decode(f)-displacement)+length(decode(r)+displacement);
    float tolerance=2.5+0.18*length(displacement);
    float agreement=1.0-smoothstep(tolerance,tolerance*2.5,residual);
    float error=difference(sampleOld(a).rgb,sampleNew(b).rgb);
    vec2 px=1.0/extent;
    // A small local patch rejects false matches at repetitive edges.
    error=(2.0*error+difference(sampleOld(a+vec2(px.x,0)).rgb,sampleNew(b+vec2(px.x,0)).rgb)
         +difference(sampleOld(a+vec2(0,px.y)).rgb,sampleNew(b+vec2(0,px.y)).rgb))*0.25;
    float photometric=1.0-smoothstep(0.025,0.14,error);
    float confidence=sqrt(max(0.0,f.z*r.z));
    float matching=1.0-smoothstep(0.045,0.17,max(f.w,r.w));
    return agreement*photometric*matching*confidence;
}
// Experimental extrapolation from two observed frames. Never use a future
// real frame, and reject positions with weak forward/backward correspondence.
vec4 predict(vec2 uv,float t,vec2 extent) {
    vec4 nativeColor=textureLod(currentFrame,uv,0.0);
    vec4 b=textureLod(backwardFlow,uv,0.0);
    vec2 pos=uv+t*decode(b)/extent;
    if(!inside(pos))return nativeColor;
    b=textureLod(backwardFlow,pos,0.0);
    pos=uv+t*decode(b)/extent;
    vec2 oldPos=pos+decode(b)/extent;
    if(!inside(pos)||!inside(oldPos))return nativeColor;
    vec4 f=textureLod(forwardFlow,oldPos,0.0);
    float error=difference(sampleOld(oldPos).rgb,sampleNew(pos).rgb);
    float consistency=length(decode(f)+decode(b));
    float q=sqrt(max(0.0,f.z*b.z))*(1.0-smoothstep(0.03,0.13,error))*
        (1.0-smoothstep(2.0,7.0+0.12*length(decode(b)),consistency));
    return mix(nativeColor,textureLod(currentFrame,pos,0.0),smoothstep(0.12,0.45,q));
}
vec4 midpointResolve(vec2 uv,float t,vec2 extent){
    vec4 a0=textureLod(previousFrame,uv,0.0),b0=textureLod(currentFrame,uv,0.0);
    vec4 fallback=mix(a0,b0,t);
    vec2 center=uv;
    vec4 f=textureLod(forwardFlow,center,0.0),b=textureLod(backwardFlow,center,0.0);
    vec2 v=(decode(f)-decode(b))*0.5;
    center=uv-(t-0.5)*v/extent;
    if(!inside(center))return fallback;
    f=textureLod(forwardFlow,center,0.0);b=textureLod(backwardFlow,center,0.0);
    v=(decode(f)-decode(b))*0.5;
    vec2 a=uv-t*v/extent,c=uv+(1.0-t)*v/extent;
    if(!inside(a)||!inside(c))return fallback;
    float q=sqrt(max(0.0,f.z*b.z))*(1.0-smoothstep(2.0,8.0,length(decode(f)+decode(b))))*
        (1.0-smoothstep(0.025,0.14,difference(sampleOld(a).rgb,sampleNew(c).rgb)));
    return mix(fallback,mix(textureLod(previousFrame,a,0.0),textureLod(currentFrame,c,0.0),t),smoothstep(0.10,0.40,q));
}

 // Image-only animation approximation. Fit a local affine displacement from
 // nearby flow samples, and test it in both endpoint images.
vec2 affineVector(vec2 uv,vec2 extent) {
    ivec2 sz=textureSize(forwardFlow,0);
    vec2 cell=1.0/vec2(sz);
    vec2 center=(floor(uv*vec2(sz))+0.5)*cell;
    vec2 v=decode(textureLod(forwardFlow,center,0.0));
    vec2 dx=(decode(textureLod(forwardFlow,center+vec2(cell.x,0),0.0))-
             decode(textureLod(forwardFlow,center-vec2(cell.x,0),0.0)))*0.5;
    vec2 dy=(decode(textureLod(forwardFlow,center+vec2(0,cell.y),0.0))-
             decode(textureLod(forwardFlow,center-vec2(0,cell.y),0.0)))*0.5;
    vec2 offset=(uv-center)/cell;
    return clamp(v+dx*offset.x+dy*offset.y,vec2(-63),vec2(63));
}
float fadeError(vec2 a,vec2 b,vec2 extent) {
    // Compare local contrast rather than absolute brightness: a fading
    // composited menu can retain edge shape while its RGB values change.
    vec3 ca=sampleOld(a).rgb,cb=sampleNew(b).rgb;
    vec2 px=2.0/extent;
    vec3 ax=sampleOld(a+vec2(px.x,0)).rgb-ca,bx=sampleNew(b+vec2(px.x,0)).rgb-cb;
    vec3 ay=sampleOld(a+vec2(0,px.y)).rgb-ca,by=sampleNew(b+vec2(0,px.y)).rgb-cb;
    float na=length(ax)+length(ay),nb=length(bx)+length(by);
    if(max(na,nb)<0.018)return 0.12;
    float gain=clamp(nb/max(na,0.001),0.2,5.0);
    return (difference(ax*gain,bx)+difference(ay*gain,by))*0.5;
}
float coherentQuality(vec2 uv,float t,vec2 extent,vec2 v,bool fade,out vec2 a,out vec2 b) {
    a=uv-t*v/extent;b=uv+(1.0-t)*v/extent;
    if(!inside(a)||!inside(b))return 0.0;
    vec4 f=textureLod(forwardFlow,a,0.0),r=textureLod(backwardFlow,b,0.0);
    float residual=length(decode(f)-v)+length(decode(r)+v);
    float consistency=1.0-smoothstep(3.0,12.0+0.25*length(v),residual);
    float error=difference(sampleOld(a).rgb,sampleNew(b).rgb);
    float photo=1.0-smoothstep(0.025,0.16,error);
    if(fade)photo=max(photo,0.85*(1.0-smoothstep(0.012,0.09,fadeError(a,b,extent))));
    return photo*consistency*sqrt(max(0.0,f.z*r.z));
}
vec4 specialized(vec2 uv,float t,vec2 extent,int mode) {
    vec4 oldColor=sampleOld(uv),newColor=sampleNew(uv);
    vec4 nativeColor=t<0.5?oldColor:newColor;
    vec4 crossfade=mix(oldColor,newColor,t);
    vec4 global=texelFetch(globalFlow,ivec2(0),0);
    vec2 camera=decode(global),local=affineVector(uv,extent);
    bool fade=mode==7||mode==8||mode==9||mode==10;
    vec2 a,b,ca,cb,la,lb;
    float qLocal=coherentQuality(uv,t,extent,local,fade,la,lb);
    float qCamera=coherentQuality(uv,t,extent,camera,false,ca,cb);
    // Camera motion may be supported by global consensus even when individual
    // fine blocks are weak. Still require actual aligned color agreement.
    if(inside(ca)&&inside(cb)){
        float e=difference(sampleOld(ca).rgb,sampleNew(cb).rgb);
        float globalQ=smoothstep(0.30,0.65,global.z)*(1.0-smoothstep(0.025,0.12,e));
        qCamera=max(qCamera,globalQ);
    }
    bool useCamera=mode==6?qCamera>0.12:(mode!=7&&qCamera>qLocal);
    float q=useCamera?qCamera:qLocal;
    a=useCamera?ca:la;b=useCamera?cb:lb;
    float change=difference(oldColor.rgb,newColor.rgb);
    // True flat fades are visible at intermediate RGB even if the flow fails.
    // For non-UI modes keep the real endpoint in uncertain geometry.
    float fadeWeight=mode==7?1.0:(fade?0.65*(1.0-smoothstep(0.02,0.10,fadeError(uv,uv,extent))):0.0);
    vec4 fallback=mix(nativeColor,crossfade,fadeWeight);
    if(change<0.004 && length(local)<0.75 && mode!=10)return newColor;
    float motionWeight=smoothstep(0.10,0.48,q);
    vec4 result=fallback;
    if(q>0.10 && inside(a)&&inside(b))
        result=mix(fallback,mix(sampleOld(a),sampleNew(b),t),motionWeight);
    if(mode==10){
        // Debug frames are intentionally unmistakable. Native endpoints are
        // never tinted; red is fallback, blue fade, green accepted warp.
        vec3 mask=mix(vec3(1,0.04,0.04),vec3(0.05,0.35,1),fadeWeight);
        mask=mix(mask,vec3(0.04,1,0.12),motionWeight);
        result=vec4(mix(result.rgb,mask,0.55),1.0);
        if(uv.x<0.09 && uv.y<0.025)result=vec4(1,0.9,0,1);
    }
    return result;
}

vec4 synthesize(vec2 uv,float t,vec2 extent,int mode) {
    if(mode>=6)return specialized(uv,t,extent,mode);
    if(mode==5)return predict(uv,t,extent);
    if(mode==3)return midpointResolve(uv,t,extent);
    vec4 oldColor=textureLod(previousFrame,uv,0.0);
    vec4 newColor=textureLod(currentFrame,uv,0.0);
    vec4 fallback=mix(oldColor,newColor,t);
    vec4 f=textureLod(forwardFlow,uv,0.0),b=textureLod(backwardFlow,uv,0.0);
    if(difference(sampleOld(uv).rgb,sampleNew(uv).rgb)<0.008 &&
       max(length(decode(f)),length(decode(b)))<1.0) return newColor;
    // Test both endpoint hypotheses. At occlusion boundaries one may be
    // better than the average, but it must still be supported by both fields.
    vec2 a1,b1,a2,b2;
    float q1=evaluate(uv,t,extent,decode(f),a1,b1);
    float q2=evaluate(uv,t,extent,-decode(b),a2,b2);
    bool first=q1>=q2;
    float q=max(q1,q2);
    // Dense quality modes test nearby cell hypotheses using local image
    // agreement, instead of blindly interpolating vectors across edges.
    if(q<0.42){
        vec2 cell=1.0/vec2(textureSize(forwardFlow,0));
        // Probe both directions around a weak match. Moving flat-color
        // regions often have their reliable correspondence at an edge.
        for(int ring=1;ring<=2;++ring){
            float radius=ring==1?1.0:3.0;
            for(int i=0;i<4;++i){
                vec2 at=clamp(uv+radius*(i<2?vec2(i==0?-cell.x:cell.x,0):vec2(0,i==2?-cell.y:cell.y)),0.0,1.0);
                vec2 a,bpos;
                vec2 vf=decode(textureLod(forwardFlow,at,0.0));
                vec2 vb=-decode(textureLod(backwardFlow,at,0.0));
                if(length(vf)>0.5){
                    float candidate=evaluate(uv,t,extent,vf,a,bpos);
                    if(candidate>q){q=candidate;a1=a;b1=bpos;first=true;}
                }
                if(length(vb)>0.5){
                    float candidate=evaluate(uv,t,extent,vb,a,bpos);
                    if(candidate>q){q=candidate;a1=a;b1=bpos;first=true;}
                }
            }
            if(q>=0.42)break;
        }
    }
    if(q<0.12) return fallback;
    vec2 a=first?a1:a2,bpos=first?b1:b2;
    vec4 warped=mix(textureLod(previousFrame,a,0.0),textureLod(currentFrame,bpos,0.0),t);
    // Avoid an abrupt per-pixel switch between warped and real regions.
    return mix(fallback,warped,smoothstep(0.12,0.42,q));
}

void main(){color=synthesize(uv,fgPhase,fgExtent,fgMode);}
)FG";
}
