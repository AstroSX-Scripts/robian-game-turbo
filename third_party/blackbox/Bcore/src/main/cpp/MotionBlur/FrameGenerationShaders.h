#pragma once
namespace virtual_blur {
inline constexpr char frameGenMotionFragment[]=R"FG(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
uniform sampler2D previousFrame,currentFrame,coarseSeed;
uniform vec2 fgExtent;
uniform int fgReverse,fgFine;
in vec2 uv;
out vec4 color;

float difference(vec3 a, vec3 b) {
    return dot(abs(a-b),vec3(0.25,0.5,0.25));
}
bool inside(vec2 p) {
    return all(greaterThanEqual(p,vec2(0))) && all(lessThanEqual(p,vec2(1)));
}
vec2 decode(vec4 v) { return (v.xy*255.0-128.0)*0.5; }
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
vec4 estimate(sampler2D source,sampler2D target,sampler2D seed,vec2 p,vec2 extent,bool fine) {
    vec2 invExtent=1.0/extent;
    float radius=fine?2.0:8.0;
    vec3 refs[9];
    for(int i=0;i<9;++i)
        refs[i]=textureLod(source,clamp(p+taps[i]*radius*invExtent,0.5*invExtent,1.0-0.5*invExtent),0.0).rgb;
    vec2 best=vec2(0);
    float zero=patchCost(target,p,best,invExtent,radius,refs),cost=zero,score=zero;
    if(zero<0.004) return vec4(vec2(128.0/255.0),1.0,zero);
    if(fine) {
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
    int levels=fine?5:6;
    for(int level=0;level<6;++level) {
        if(level>=levels || cost<0.002) break;
        float stepSize=exp2(float((fine?3:5)-level));
        vec2 center=best;
        for(int i=1;i<9;++i)
            consider(target,p,center+taps[i]*stepSize,invExtent,radius,refs,best,cost,score);
    }
    float variation=0.0;
    for(int i=1;i<9;++i) variation=max(variation,difference(refs[0],refs[i]));
    float improvement=max(0.0,zero-cost)/max(zero,0.008);
    float confidence=(1.0-smoothstep(0.035,0.15,cost))*
        smoothstep(0.04,0.45,improvement)*mix(0.35,1.0,smoothstep(0.008,0.065,variation));
    // Vectors remain in half-resolution motion-image pixels on both grids.
    return vec4((round(best*2.0)+128.0)/255.0,confidence,clamp(cost,0.0,1.0));
}

void main() {
    if(fgReverse==0) color=estimate(previousFrame,currentFrame,coarseSeed,uv,fgExtent,fgFine!=0);
    else color=estimate(currentFrame,previousFrame,coarseSeed,uv,fgExtent,fgFine!=0);
}
)FG";
inline constexpr char frameGenResolveFragment[]=R"FG(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
uniform sampler2D previousFrame,currentFrame,forwardFlow,backwardFlow;
uniform vec2 fgExtent;
uniform float fgPhase;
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
vec4 synthesize(vec2 uv,float t,vec2 extent) {
    vec4 oldColor=textureLod(previousFrame,uv,0.0);
    vec4 newColor=textureLod(currentFrame,uv,0.0);
    vec4 fallback=t<0.5?oldColor:newColor;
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
    if(q<0.12) return fallback;
    vec2 a=first?a1:a2,bpos=first?b1:b2;
    vec4 warped=mix(textureLod(previousFrame,a,0.0),textureLod(currentFrame,bpos,0.0),t);
    // Avoid an abrupt per-pixel switch between warped and real regions.
    return mix(fallback,warped,smoothstep(0.12,0.42,q));
}

void main(){color=synthesize(uv,fgPhase,fgExtent);}
)FG";
}
