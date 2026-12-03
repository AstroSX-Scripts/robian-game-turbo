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
    return vec4((round(clamp(best,vec2(-63),vec2(63))*2.0)+128.0)/255.0,clamp(bestScore/25.0,0.0,1.0),0.0);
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
    candidate=clamp(candidate,vec2(-128),vec2(128));
    // Each difference is nonnegative. Once a partial sum cannot beat the
    // current score, remaining samples cannot make this candidate win.
    if(!inside(p+candidate*invExtent))return;
    float penalty=0.00008*length(candidate),sum=0.0;
    for(int i=0;i<9;++i){
        vec2 at=clamp(p+(taps[i]*radius+candidate)*invExtent,0.5*invExtent,1.0-0.5*invExtent);
        sum+=difference(refs[i],textureLod(target,at,0.0).rgb);
        if(sum/9.0+penalty>=score)return;
    }
    float error=sum/9.0;
    float rank=error+penalty;
    if(rank<score) { best=candidate;cost=error;score=rank; }
}
// Try a local similarity transform without changing the encoded flow format.
void considerShape(sampler2D target,vec2 p,vec2 shift,vec2 transform,vec2 invExtent,
                   float radius,vec3 refs[9],float centerError,inout vec2 best,inout vec2 shape,
                   inout float cost,inout float score) {
    shift=clamp(shift,vec2(-128),vec2(128));
    vec2 center=p+shift*invExtent;
    if(!inside(center))return;
    float penalty=0.00008*length(shift)+0.006+0.008*length(transform-vec2(1,0));
    float sum=centerError>=0.0?centerError:difference(refs[0],textureLod(target,center,0.0).rgb);
    if(sum/9.0+penalty>=score)return;
    for(int i=1;i<9;++i){
        vec2 o=taps[i]*radius;
        o=vec2(transform.x*o.x-transform.y*o.y,transform.y*o.x+transform.x*o.y);
        vec2 at=center+o*invExtent;
        if(!inside(at))return;
        sum+=difference(refs[i],textureLod(target,at,0.0).rgb);
        if(sum/9.0+penalty>=score)return;
    }
    float error=sum/9.0;
    best=shift;shape=transform;cost=error;score=error+penalty;
}
// Identical interior samples cannot establish that a compact flat region is
// stationary. Match its four visible boundaries before accepting zero flow.
bool regionBounds(sampler2D image,vec2 p,vec2 invExtent,vec3 center,out vec4 bounds){
    bounds=vec4(0);
    for(int side=0;side<4;++side){
        vec2 direction=side==0?vec2(-1,0):side==1?vec2(1,0):side==2?vec2(0,-1):vec2(0,1);
        bool found=false;
        for(int distance=1;distance<=48;++distance){
            vec2 at=p+direction*float(distance)*invExtent;
            if(!inside(at))return false;
            if(difference(center,textureLod(image,at,0.0).rgb)>0.06){
                bounds[side]=float(distance);found=true;break;
            }
        }
        if(!found)return false;
    }
    return true;
}
bool flatRegionMotion(sampler2D source,sampler2D target,vec2 p,vec2 invExtent,
                      vec3 center,out vec2 displacement){
    vec3 corner0=textureLod(source,vec2(0.01),0.0).rgb;
    if(difference(center,corner0)<0.02 &&
       difference(center,textureLod(source,vec2(0.99,0.01),0.0).rgb)<0.02 &&
       difference(center,textureLod(source,vec2(0.01,0.99),0.0).rgb)<0.02 &&
       difference(center,textureLod(source,vec2(0.99),0.0).rgb)<0.02)return false;
    vec4 a,b;
    if(!regionBounds(source,p,invExtent,center,a)||
       !regionBounds(target,p,invExtent,center,b))return false;
    vec2 fromLeft=vec2(a.x-b.x,a.z-b.z);
    vec2 fromRight=vec2(b.y-a.y,b.w-a.w);
    if(any(greaterThan(abs(fromLeft-fromRight),vec2(2.0))))return false;
    displacement=(fromLeft+fromRight)*0.5;
    return length(displacement)>=2.0;
}
vec4 estimate(sampler2D source,sampler2D target,sampler2D seed,vec2 p,vec2 extent,bool fine,int mode,bool temporal,float transportSign) {
    vec2 invExtent=1.0/extent;
    float radius=fine?(mode==1?3.0:2.0):8.0;
    vec3 refs[9];
    for(int i=0;i<9;++i)
        refs[i]=textureLod(source,clamp(p+taps[i]*radius*invExtent,0.5*invExtent,1.0-0.5*invExtent),0.0).rgb;
    vec2 best=vec2(0);
    float zero=patchCost(target,p,best,invExtent,radius,refs),cost=zero,score=zero;
    if(zero<0.004){
        vec2 displacement;
        if(fine&&flatRegionMotion(source,target,p,invExtent,refs[0],displacement))
            return vec4((displacement*2.0+128.0)/255.0,0.95,zero);
        return vec4(vec2(128.0/255.0),1.0,zero);
    }
    if(fine || temporal) {
        // Select a coarse parent using the actual fine patch cost instead of
        // blindly interpolating across motion boundaries.
        ivec2 size=textureSize(seed,0);
        ivec2 cell=ivec2(floor(p*vec2(size)-0.5));
        for(int y=0;y<2;++y) for(int x=0;x<2;++x) {
            vec4 v=texelFetch(seed,clamp(cell+ivec2(x,y),ivec2(0),size-1),0);
            if(fine || v.z>=0.5){
                consider(target,p,decode(v),invExtent,radius,refs,best,cost,score);
                if(!fine){
                    // Transport forward history to its new source position.
                    vec2 at=p+transportSign*decode(v)*invExtent;
                    if(inside(at)){
                        vec4 advected=textureLod(seed,at,0.0);
                        if(advected.z>=0.5)consider(target,p,decode(advected),invExtent,radius,refs,best,cost,score);
                    }
                }
            }
        }
    }
    // Evaluate distant hypotheses independently. Greedy hill climbing from
    // zero cannot cross a high-error interval after a sudden large jump.
    if(!fine){
        for(int i=1;i<9;++i){
            consider(target,p,taps[i]*64.0,invExtent,radius,refs,best,cost,score);
            consider(target,p,taps[i]*96.0,invExtent,radius,refs,best,cost,score);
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
    if(fine && mode>=1){
        // Extra subpixel refinement, including alternatives at larger offsets.
        vec2 center=best;
        for(int i=1;i<9;++i) consider(target,p,center+taps[i]*2.0,invExtent,radius,refs,best,cost,score);
        center=best;
        for(int i=1;i<9;++i) consider(target,p,center+taps[i]*0.5,invExtent,radius,refs,best,cost,score);
    }
    float variation=0.0;
    for(int i=1;i<9;++i) variation=max(variation,difference(refs[0],refs[i]));
    // Only revisit textured blocks whose translation remains ambiguous.
    if(fine && cost>0.010 && variation>0.025){
        float sr=6.0;
        for(int i=0;i<9;++i)refs[i]=textureLod(source,clamp(p+taps[i]*sr*invExtent,0.5*invExtent,1.0-0.5*invExtent),0.0).rgb;
        vec2 oldBest=best,shape=vec2(1,0);
        float scoreOld=score,costOld=cost;
        // Score the center once per displacement, not once per transform.
        // Keep small-motion seeds even when a greedy match wandered.
        for(int k=0;k<10;++k){
            vec2 shift=k==0?oldBest:taps[k-1]*2.5;
            vec2 center=p+clamp(shift,vec2(-128),vec2(128))*invExtent;
            if(!inside(center))continue;
            float centerError=difference(refs[0],textureLod(target,center,0.0).rgb);
            if(centerError/9.0+0.006>=score)continue;
            for(int i=0;i<5;++i){
                float angle=float(i-2)*0.32;
                vec2 rot=vec2(cos(angle),sin(angle));
                for(int j=0;j<3;++j){
                    if(i==2&&j==1)continue;
                    float scale=j==0?0.74:(j==1?1.0:1.35);
                    considerShape(target,p,shift,rot*scale,invExtent,sr,refs,centerError,
                                  best,shape,cost,score);
                }
            }
        }
        if(shape!=vec2(1,0)){
            for(int i=0;i<3;++i){
                vec2 center=best,tr=shape;
                for(int j=1;j<9;++j)
                    considerShape(target,p,center+taps[j]*exp2(float(1-i)),tr,invExtent,sr,
                                  refs,-1.0,best,shape,cost,score);
            }
        }
        float onSamePatch=patchCost(target,p,oldBest,invExtent,sr,refs);
        if(shape!=vec2(1,0)&&cost+0.008>=onSamePatch){best=oldBest;cost=costOld;score=scoreOld;}
    }
    float improvement=max(0.0,zero-cost)/max(zero,0.008);
    float confidence=(1.0-smoothstep(0.035,0.15,cost))*
        smoothstep(0.04,0.45,improvement)*mix(0.35,1.0,smoothstep(0.008,0.065,variation));
    // Vectors remain in half-resolution motion-image pixels on both grids.
    return vec4((best*2.0+128.0)/255.0,confidence,clamp(cost,0.0,1.0));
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
            vec2 v=clamp(center+taps[i]*stepSize,vec2(-128),vec2(128));
            float e=midpointCost(a,b,p,v,inv,radius),rank=e+0.00012*length(v);
            if(rank<score){score=rank;cost=e;best=v;}
        }
    }
    float q=(1.0-smoothstep(0.025,0.14,cost))*smoothstep(0.04,0.35,(zero-cost)/max(zero,0.008));
    return vec4((best*2.0+128.0)/255.0,q,clamp(cost,0.0,1.0));
}


void main() {
    if(fgFine==2){
        if(gl_FragCoord.x<1.0)color=globalMotion(coarseSeed);
        else color=vec4(0);
        return;
    }
    if(fgMode==3){
        if(fgReverse==0)color=midpoint(previousFrame,currentFrame,coarseSeed,uv,fgExtent,fgFine!=0);
        else color=midpoint(currentFrame,previousFrame,coarseSeed,uv,fgExtent,fgFine!=0);
    }else if(fgReverse==0)color=estimate(previousFrame,currentFrame,coarseSeed,uv,fgExtent,fgFine!=0,fgMode,fgTemporalValid!=0,-1.0);
    else color=estimate(currentFrame,previousFrame,coarseSeed,uv,fgExtent,fgFine!=0,fgMode,fgTemporalValid!=0,1.0);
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

// Select a motion cell on the same visible surface as the endpoint pixel.
// Interpolating encoded vectors across a silhouette mixes independent objects.
vec4 edgeFlow(sampler2D field,sampler2D image,vec2 p){
    ivec2 size=textureSize(field,0);
    ivec2 base=ivec2(floor(p*vec2(size)-0.5));
    vec3 color=textureLod(image,p,0.0).rgb;
    vec4 best=vec4(128.0/255.0,128.0/255.0,0.0,1.0);
    float bestScore=-1e6;
    for(int y=0;y<2;++y)for(int x=0;x<2;++x){
        ivec2 cell=clamp(base+ivec2(x,y),ivec2(0),size-1);
        vec2 center=(vec2(cell)+0.5)/vec2(size);
        vec4 candidate=texelFetch(field,cell,0);
        float score=candidate.z-5.0*difference(color,textureLod(image,center,0.0).rgb)
            -0.15*length((center-p)*vec2(size));
        if(score>bestScore){bestScore=score;best=candidate;}
    }
    return best;
}

// Resolve a verified rigid foreground translation in the destination
// coordinate system. Sample both aligned endpoints, never their old positions.
bool isolatedResolve(vec2 uv,float t,vec2 extent,out vec4 result){
    vec4 encoded=texelFetch(globalFlow,ivec2(1,0),0);
    vec4 bytes=round(encoded*255.0);
    vec2 code=bytes.xy*256.0+bytes.zw;
    bool separate=code.x>=32768.0;
    code.x=mod(code.x,32768.0);
    if(any(lessThan(code,vec2(1))))return false;
    vec2 d=(code-vec2(16384.0,32768.0))/8.0/extent;
    vec2 a=uv-t*d,b=uv+(1.0-t)*d;
    bool validA=inside(a),validB=inside(b);
    if(separate){
        // The edge hypothesis was accepted only on a stable flat background.
        // Recover background from the majority of eight endpoint corners.
        // Sample the two corners on the edge perpendicular to motion,
        // then choose the color supported by the opposite endpoint.
        vec4 c0=sampleOld(vec2(0.01)),c1=sampleOld(vec2(0.99,0.01));
        vec4 c2=sampleOld(vec2(0.01,0.99)),c3=sampleOld(vec2(0.99));
        vec4 bg=c0;
        if(difference(c0.rgb,c1.rgb)>0.02&&difference(c0.rgb,c2.rgb)>0.02)
            bg=difference(c1.rgb,c3.rgb)<0.02?c1:c2;
        vec4 ca=validA?sampleOld(a):bg,cb=validB?sampleNew(b):bg;
        float da=difference(ca.rgb,bg.rgb),db=difference(cb.rgb,bg.rgb);
        result=da>db?ca:cb;
        return true;
    }
    // Outside a real frame is unknown, not a background-colored pixel.
    // Use the visible aligned endpoint alone for newly revealed/clipped areas.
    if(!validA){result=validB?sampleNew(b):sampleNew(uv);return true;}
    if(!validB){result=sampleOld(a);return true;}
    vec4 ca=sampleOld(a),cb=sampleNew(b);
    result=difference(ca.rgb,cb.rgb)>0.12?(t<0.5?ca:cb):mix(ca,cb,t);
    return true;
}

// Evaluate a single coherent displacement for both endpoints. Independent
// endpoint warps can bend geometry when the two block matches disagree.
float evaluate(vec2 uv,float t,vec2 extent,vec2 displacement,out vec2 a,out vec2 b) {
    a=uv-t*displacement/extent;
    b=uv+(1.0-t)*displacement/extent;
    if(!inside(a)||!inside(b)) return 0.0;
    vec4 f=textureLod(forwardFlow,a,0.0),r=textureLod(backwardFlow,b,0.0);
    float residual=length(decode(f)-displacement)+length(decode(r)+displacement);
    float tolerance=min(6.0,2.5+0.08*length(displacement));
    float agreement=1.0-smoothstep(tolerance,tolerance*2.5,residual);
    float confidence=sqrt(max(0.0,f.z*r.z));
    float matching=1.0-smoothstep(0.045,0.17,max(f.w,r.w));
    // A zero multiplicative factor already proves zero final weight. Keep
    // accepted candidates' full symmetric patch validation unchanged.
    if(agreement==0.0||confidence==0.0||matching==0.0)return 0.0;
    float error=difference(sampleOld(a).rgb,sampleNew(b).rgb);
    // Patch error is combined with max(centerError,...). A rejected center
    // cannot become valid after the remaining eighteen texture samples.
    if(error>=0.14)return 0.0;
    vec2 px=1.0/extent;
    // Symmetric edge support rejects a repetitive-texture match that agrees
    // at the center but crosses an occluder or a different moving surface.
    float centerError=error,patchError=0.0;
    for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x){
        vec2 offset=vec2(x,y)*px;
        if(!inside(a+offset)||!inside(b+offset))return 0.0;
        patchError+=difference(sampleOld(a+offset).rgb,sampleNew(b+offset).rgb);
    }
    error=max(centerError,patchError/9.0);
    float photometric=1.0-smoothstep(0.025,0.14,error);
    return agreement*photometric*matching*confidence;
}
// Equal endpoint colors do not mean the output pixel is stationary: a moving
// object may cross background that is visible at both source times. Accept a
// nearby trajectory only when both warped endpoints verify that object.
bool resolveBetweenStationaryEndpoints(vec2 uv,float t,vec2 extent,vec4 nativeColor,out vec4 result) {
    ivec2 size=textureSize(forwardFlow,0);
    ivec2 cell=clamp(ivec2(uv*vec2(size)),ivec2(0),size-1);
    float best=0.55;
    for(int ring=1;ring<=3;ring+=2){
        for(int i=0;i<4;++i){
            ivec2 offset=i<2?ivec2(i==0?-ring:ring,0):ivec2(0,i==2?-ring:ring);
            ivec2 at=cell+offset;
            if(any(lessThan(at,ivec2(0)))||any(greaterThanEqual(at,size)))continue;
            for(int direction=0;direction<2;++direction){
                vec4 hint=direction==0?texelFetch(forwardFlow,at,0):texelFetch(backwardFlow,at,0);
                vec2 v=(direction==0?1.0:-1.0)*decode(hint);
                if(hint.z<0.55||length(v)<4.0)continue;
                vec2 a,b;
                float q=evaluate(uv,t,extent,v,a,b);
                if(q<=best)continue;
                vec4 ca=sampleOld(a),cb=sampleNew(b);
                if(min(difference(ca.rgb,nativeColor.rgb),difference(cb.rgb,nativeColor.rgb))<0.065)continue;
                best=q;
                result=mix(ca,cb,t);
            }
        }
        if(best>=0.85)break;
    }
    return best>0.55;
}

// Field samples are anchored to their own frame. Refine a destination
// hypothesis by sampling that field at its projected endpoint.
vec2 refineEndpoint(sampler2D flow,vec2 uv,float phase,vec2 extent,vec2 v){
    vec2 initial=v;
    for(int i=0;i<3;++i){
        vec2 p=uv-phase*v/extent;
        if(!inside(p))return initial;
        vec4 s=textureLod(flow,p,0.0);
        if(s.z<0.3)return initial;
        v=mix(v,decode(s),0.7);
    }
    return v;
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
    vec4 fallback=t<0.5?a0:b0;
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
    return q>=0.18?mix(textureLod(previousFrame,a,0.0),textureLod(currentFrame,c,0.0),t):fallback;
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
float diagnosticFallback=0.0,diagnosticQuality=1.0;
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
    diagnosticQuality=q;
    diagnosticFallback=q<=0.10?1.0:0.0;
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
    vec4 isolated;
    if(mode>=1&&mode<=4&&isolatedResolve(uv,t,extent,isolated))return isolated;
    if(mode>=6)return specialized(uv,t,extent,mode);
    if(mode==5)return predict(uv,t,extent);
    if(mode==3)return midpointResolve(uv,t,extent);
    vec4 oldColor=textureLod(previousFrame,uv,0.0);
    vec4 newColor=textureLod(currentFrame,uv,0.0);
    vec4 fallback=t<0.5?oldColor:newColor;
    vec4 f=edgeFlow(forwardFlow,previousFrame,uv),b=edgeFlow(backwardFlow,currentFrame,uv);
    if(difference(oldColor.rgb,newColor.rgb)<0.008){
        vec4 recovered;
        if(resolveBetweenStationaryEndpoints(uv,t,extent,newColor,recovered))return recovered;
        if(max(length(decode(f)),length(decode(b)))<1.0)return newColor;
    }
    // Test both endpoint hypotheses. At occlusion boundaries one may be
    // better than the average, but it must still be supported by both fields.
    vec2 a1,b1,a2,b2;
    float q1=evaluate(uv,t,extent,decode(f),a1,b1);
    float q2=evaluate(uv,t,extent,-decode(b),a2,b2);
    bool first=q1>=q2;
    float q=max(q1,q2);
    if(q<0.42){
        vec2 a,bpos;
        vec2 vf=refineEndpoint(forwardFlow,uv,t,extent,decode(f));
        vec2 vr=-refineEndpoint(backwardFlow,uv,1.0-t,extent,decode(b));
        float cq=evaluate(uv,t,extent,vf,a,bpos);
        if(cq>q){q=cq;a1=a;b1=bpos;first=true;}
        cq=evaluate(uv,t,extent,vr,a,bpos);
        if(cq>q){q=cq;a1=a;b1=bpos;first=true;}
    }
    vec4 camera=texelFetch(globalFlow,ivec2(0),0);
    if(q<0.42&&camera.z>0.5&&length(decode(camera))>0.5){
        vec2 a,bpos;float candidate=evaluate(uv,t,extent,decode(camera),a,bpos);
        if(candidate>q){q=candidate;a1=a;b1=bpos;first=true;}
    }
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
    diagnosticQuality=q;
    if(q<0.18){diagnosticFallback=1.0;return fallback;}
    vec2 a=first?a1:a2,bpos=first?b1:b2;
    vec4 warped=mix(textureLod(previousFrame,a,0.0),textureLod(currentFrame,bpos,0.0),t);
    return warped;
}

void main(){color=synthesize(uv,abs(fgPhase),fgExtent,fgMode);
    if(fgPhase<0.0)color=vec4(diagnosticFallback,diagnosticQuality,0,1);
}
)FG";
inline constexpr char frameGenIsolatedFragment[]=R"FG(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
uniform sampler2D previousFrame,currentFrame,previousIsolated,currentIsolated;
uniform int fgTemporalValid;
uniform vec2 fgExtent;
in vec2 uv;
out vec4 color;
float difference(vec3 a,vec3 b){return dot(abs(a-b),vec3(0.25,0.5,0.25));}
bool inside(vec2 p){return all(greaterThanEqual(p,vec2(0)))&&all(lessThanEqual(p,vec2(1)));}
// Rigid foreground translation with partial visibility at screen edges.
// Estimate displacement from edges visible in both real frames, then check
// the overlapping image region. Clipping is not a silhouette change.
bool foreground(sampler2D image,vec2 p,vec3 bg){
    return difference(textureLod(image,p,0.0).rgb,bg)>0.075;
}
vec4 diagnostics=vec4(0);
vec4 priorDiagnostic=vec4(0);
vec3 isolatedBackground(sampler2D a,sampler2D b){
    // A foreground entering at one corner must not become the background.
    vec3 samples[8];
    for(int i=0;i<8;++i){
        vec2 p=vec2(i%2,(i/2)%2)*0.98+0.01;
        samples[i]=i<4?textureLod(a,p,0.0).rgb:textureLod(b,p,0.0).rgb;
    }
    int best=0;int support=-1;
    for(int i=0;i<8;++i){
        int count=0;
        for(int j=0;j<8;++j)if(difference(samples[i],samples[j])<0.02)++count;
        if(count>support){support=count;best=i;}
    }
    return samples[best];
}
bool isolatedBounds(sampler2D image,vec3 bg,out vec2 lo,out vec2 hi,out bool empty){
    empty=false;
    lo=vec2(1);hi=vec2(0);int hits=0;
    const float grid=64.0;
    for(int y=0;y<64;++y)for(int x=0;x<64;++x){
        vec2 p=(vec2(x,y)+0.5)/grid;
        if(foreground(image,p,bg)){lo=min(lo,p);hi=max(hi,p);++hits;}
    }
    // A narrow visible sliver can still provide one reliable moving edge.
    if(hits<3){empty=hits==0;return false;}
    vec2 center=(lo+hi)*0.5;
    if(!foreground(image,center,bg))return false;
    // A union of separate shapes is not one rigid foreground. Reject any
    // sampled row or column with two distinct foreground intervals.
    for(int axis=0;axis<2;++axis)for(int line=0;line<9;++line){
        bool previous=false;int intervals=0;
        for(int step=0;step<64;++step){
            vec2 p=mix(lo,hi,axis==0?vec2(float(step)/63.0,float(line)/8.0):
                                             vec2(float(line)/8.0,float(step)/63.0));
            bool current=foreground(image,p,bg);
            if(current&&!previous)++intervals;
            previous=current;
        }
        if(intervals>1)return false;
    }
    vec2 refinedLo=lo,refinedHi=hi;
    for(int axis=0;axis<2;++axis){
        vec2 p=center;p[axis]=lo[axis];
        if(!foreground(image,p,bg))return false;
        float outside=max(0.0,lo[axis]-1.0/grid),inner=lo[axis];
        p[axis]=outside;
        if(foreground(image,p,bg)){
            if(outside>0.0)return false;
            refinedLo[axis]=0.0;
        }else{
            for(int k=0;k<10;++k){
                p[axis]=(outside+inner)*0.5;
                if(foreground(image,p,bg))inner=p[axis];else outside=p[axis];
            }
            refinedLo[axis]=(outside+inner)*0.5;
        }
        p=center;p[axis]=hi[axis];
        if(!foreground(image,p,bg))return false;
        outside=min(1.0,hi[axis]+1.0/grid);inner=hi[axis];
        p[axis]=outside;
        if(foreground(image,p,bg)){
            if(outside<1.0)return false;
            refinedHi[axis]=1.0;
        }else{
            for(int k=0;k<10;++k){
                p[axis]=(outside+inner)*0.5;
                if(foreground(image,p,bg))inner=p[axis];else outside=p[axis];
            }
            refinedHi[axis]=(outside+inner)*0.5;
        }
    }
    lo=refinedLo;hi=refinedHi;
    return true;
}
// Keep a flag in the high bit of the horizontal code. Normal motion
// retains 1/8-pixel accuracy; the flag denotes independent entry/exit warps.
vec4 packIsolated(vec2 d,vec2 extent,bool separate){
    vec2 code=clamp(round(d*extent*8.0)+vec2(16384.0,32768.0),vec2(1),vec2(32767,65535));
    if(separate)code.x+=32768.0;
    return vec4(floor(code/256.0),mod(code,256.0))/255.0;
}
bool previousDisplacement(vec2 extent,out vec2 d){
    d=vec2(0);
    if(!(fgTemporalValid!=0))return false;
    if(texelFetch(previousIsolated,ivec2(2,0),0).w*255.0>=2.0)return false;
    vec4 bytes=round(texelFetch(previousIsolated,ivec2(1,0),0)*255.0);
    vec2 code=bytes.xy*256.0+bytes.zw;
    code.x=mod(code.x,32768.0);
    if(any(lessThan(code,vec2(1))))return false;
    d=(code-vec2(16384.0,32768.0))/8.0/extent;
    return length(d*extent)>=0.25&&all(lessThanEqual(abs(d),vec2(0.45)));
}
// Require edge proximity consistent with the last measured displacement.
// Never infer an entry merely because a new object appeared in the middle.
bool temporalEdge(vec2 d,vec2 alo,vec2 ahi,vec2 blo,vec2 bhi,bool hasA,bool hasB,vec2 extent){
    int axis=abs(d.x)>=abs(d.y)?0:1;
    int other=1-axis;
    float v=d[axis],eps=2.0/extent[axis];
    if(abs(v)<eps||abs(d[other])>abs(v)*0.35)return false;
    float exitGap=v>0.0?1.0-ahi[axis]:alo[axis];
    float entryGap=v>0.0?blo[axis]:1.0-bhi[axis];
    if(hasA&&exitGap>abs(v)+eps)return false;
    if(hasB&&entryGap>abs(v)+eps)return false;
    if(!hasA&&!hasB)return false;
    if(hasA&&hasB){
        float tolerance=max(2.0/extent[other],0.035*(ahi[other]-alo[other]));
        if(abs(blo[other]-alo[other]-d[other])>tolerance||
           abs(bhi[other]-ahi[other]-d[other])>tolerance)return false;
        // Both pieces must fit in one source interval of travel.
        if(exitGap+entryGap>abs(v)+eps)return false;
    }
    return true;
}
vec4 measureIsolated(sampler2D a,sampler2D b,vec2 extent){
    vec3 bg=isolatedBackground(a,b);
    // Allow a foreground to cover edge samples, but require a clear
    // majority of the perimeter to remain the same stable background.
    int stable=0;
    for(int i=0;i<8;++i){
        vec2 p=i<4?vec2(i%2,i/2)*0.98+0.01:
            (i<6?vec2(0.5,float(i-4)*0.98+0.01):vec2(float(i-6)*0.98+0.01,0.5));
        if(difference(textureLod(a,p,0.0).rgb,bg)<0.02&&
           difference(textureLod(b,p,0.0).rgb,bg)<0.02)++stable;
    }
    if(stable<5){diagnostics.x=1.0/255.0;return vec4(0);}
    vec2 alo,ahi,blo,bhi;
    bool emptyA,emptyB;
    bool hasA=isolatedBounds(a,bg,alo,ahi,emptyA);
    bool hasB=isolatedBounds(b,bg,blo,bhi,emptyB);
    vec2 prior;
    bool havePrior=previousDisplacement(extent,prior);
    if(!hasA||!hasB){
        // Only a genuinely empty sampled image can be reconstructed from
        // the other endpoint; ambiguous/complex silhouettes remain rejected.
        if((!hasA&&!emptyA)||(!hasB&&!emptyB)||!havePrior){diagnostics.x=2.0/255.0;return vec4(0);}
        return temporalEdge(prior,alo,ahi,blo,bhi,hasA,hasB,extent)?
            packIsolated(prior,extent,true):vec4(0);
    }
    // A validated prior can also explain a discontinuous opposite-edge
    // reappearance. Check foreground color before using independent warps.
    if(havePrior&&temporalEdge(prior,alo,ahi,blo,bhi,true,true,extent)){
        vec3 ca=textureLod(a,(alo+ahi)*0.5,0.0).rgb;
        vec3 cb=textureLod(b,(blo+bhi)*0.5,0.0).rgb;
        if(difference(ca,cb)<0.06)return packIsolated(prior,extent,true);
    }
    vec2 d=vec2(0);
    for(int axis=0;axis<2;++axis){
        bool lower=alo[axis]>0.0&&blo[axis]>0.0;
        bool upper=ahi[axis]<1.0&&bhi[axis]<1.0;
        if(!lower&&!upper){diagnostics.x=3.0/255.0;return vec4(0);}
        float dl=blo[axis]-alo[axis],dh=bhi[axis]-ahi[axis];
        float tolerance=max(1.5,(ahi[axis]-alo[axis])*extent[axis]*0.035);
        if(lower&&upper&&abs(dl-dh)*extent[axis]>tolerance){diagnostics.x=4.0/255.0;return vec4(0);}
        d[axis]=lower?(upper?(dl+dh)*0.5:dl):dh;
        // Verify that the shifted visible bounds agree after clipping.
        // This rejects most changes in silhouette and opposite-edge jumps.
        if(abs(clamp(alo[axis]+d[axis],0.0,1.0)-blo[axis])*extent[axis]>tolerance&&alo[axis]>0.0){diagnostics.x=5.0/255.0;return vec4(0);}
        if(abs(clamp(ahi[axis]+d[axis],0.0,1.0)-bhi[axis])*extent[axis]>tolerance&&ahi[axis]<1.0){diagnostics.x=6.0/255.0;return vec4(0);}
        if(abs(clamp(blo[axis]-d[axis],0.0,1.0)-alo[axis])*extent[axis]>tolerance&&blo[axis]>0.0){diagnostics.x=7.0/255.0;return vec4(0);}
        if(abs(clamp(bhi[axis]-d[axis],0.0,1.0)-ahi[axis])*extent[axis]>tolerance&&bhi[axis]<1.0){diagnostics.x=8.0/255.0;return vec4(0);}
    }
    if(length(d*extent)<0.25||any(greaterThan(abs(d),vec2(0.45)))){diagnostics.x=9.0/255.0;return vec4(0);}
    // Compare only pixels whose corresponding point exists in both images.
    // Include a small background margin to validate edges, not just color.
    vec2 inset=0.5/vec2(textureSize(a,0));
    vec2 lo=max(min(alo,blo-d),max(inset,inset-d));
    vec2 hi=min(max(ahi,bhi-d),min(1.0-inset,1.0-inset-d));
    if(any(lessThanEqual(hi,lo))){diagnostics.x=10.0/255.0;return vec4(0);}
    vec2 margin=(hi-lo)*0.1;
    lo=max(lo-margin,max(inset,inset-d));
    hi=min(hi+margin,min(1.0-inset,1.0-inset-d));
    float err=0.0;int mismatches=0;int visible=0;
    for(int y=0;y<13;++y)for(int x=0;x<13;++x){
        vec2 p=mix(lo,hi,vec2(x,y)/12.0);
        vec3 ca=textureLod(a,p,0.0).rgb,cb=textureLod(b,p+d,0.0).rgb;
        float e=difference(ca,cb);err+=e;
        if(e>0.12)++mismatches;
        if(difference(ca,bg)>0.075&&difference(cb,bg)>0.075)++visible;
    }
    if(visible<9||err/169.0>0.025||mismatches>8){diagnostics.x=11.0/255.0;return vec4(0);}
    return packIsolated(d,extent,false);
}

// Recovery never trusts historical confidence alone. Check both directions
// over the current images, including foreground-to-background edges. A flat
// patch or an unrelated new object cannot validate a historical vector.
bool recoverTranslation(sampler2D a,sampler2D b,vec2 d,vec3 bg){
    int evidence=0, mismatch=0;
    // Runtime bound avoids pathological loop expansion in mobile GLSL linkers.
    int grid=clamp(textureSize(a,0).x,16,64);
    for(int y=0;y<grid;++y)for(int x=0;x<grid;++x){
        vec2 p=(vec2(x,y)+0.5)/float(grid);
        vec3 ca=textureLod(a,p,0.0).rgb,cb=textureLod(b,p,0.0).rgb;
        if(difference(ca,bg)>0.075){
            if(!inside(p+d))continue;
            // One mismatch already makes mismatch==0 impossible. Reject now;
            // continuing the full 64x64 scan cannot recover this vector.
            if(difference(ca,textureLod(b,p+d,0.0).rgb)>0.06){diagnostics.y=0.0;return false;}
            else ++evidence;
        }
        if(difference(cb,bg)>0.075){
            if(!inside(p-d))continue;
            if(difference(cb,textureLod(a,p-d,0.0).rgb)>0.06){diagnostics.y=0.0;return false;}
            else ++evidence;
        }
    }
    diagnostics.y=float(evidence)/max(1.0,float(evidence+mismatch));
    return evidence>=12&&mismatch==0;
}
vec4 isolatedMotion(sampler2D a,sampler2D b,vec2 extent){
#ifdef FG_RECOVERY_PASS
    vec4 measured=texelFetch(currentIsolated,ivec2(1,0),0);
    diagnostics=texelFetch(currentIsolated,ivec2(2,0),0);priorDiagnostic=texelFetch(currentIsolated,ivec2(3,0),0);
    if(any(greaterThan(measured,vec4(0))))return measured;
#else
    vec4 measured=measureIsolated(a,b,extent);
#endif
    vec2 prior;
    bool valid=previousDisplacement(extent,prior);
    if(valid)priorDiagnostic=texelFetch(previousIsolated,ivec2(1,0),0);
    if(any(greaterThan(measured,vec4(0)))){
        diagnostics.y=1.0;
        // Independent entry/exit reconstruction consumes the same bounded
        // recovery budget as a failed detector, rather than renewing it.
        if(measured.x>=128.0/255.0){
            diagnostics.z=1.0;diagnostics.w=(texelFetch(previousIsolated,ivec2(2,0),0).w*255.0+1.0)/255.0;
        }
        return measured;
    }
#ifndef FG_MEASURE_PASS
    if(diagnostics.x!=1.0/255.0&&valid&&recoverTranslation(a,b,prior,isolatedBackground(a,b))){
        diagnostics.z=1.0;
        diagnostics.w=(texelFetch(previousIsolated,ivec2(2,0),0).w*255.0+1.0)/255.0;
        return packIsolated(prior,extent,false);
    }
#endif
    return vec4(0);
}


void main(){
#ifdef FG_RECOVERY_PASS
    if(gl_FragCoord.x<1.0){color=texelFetch(currentIsolated,ivec2(0),0);return;}
#endif
    vec4 motion=isolatedMotion(previousFrame,currentFrame,fgExtent);
    color=gl_FragCoord.x<2.0?motion:(gl_FragCoord.x<3.0?diagnostics:priorDiagnostic);}
)FG";
inline constexpr char frameGenCompatResolveFragment[]=R"FG(#version 300 es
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
// Select a motion cell on the same visible surface as the endpoint pixel.
// Interpolating encoded vectors across a silhouette mixes independent objects.
vec4 edgeFlow(sampler2D field,sampler2D image,vec2 p){
    ivec2 size=textureSize(field,0);
    ivec2 base=ivec2(floor(p*vec2(size)-0.5));
    vec3 color=textureLod(image,p,0.0).rgb;
    vec4 best=vec4(128.0/255.0,128.0/255.0,0.0,1.0);
    float bestScore=-1e6;
    for(int y=0;y<2;++y)for(int x=0;x<2;++x){
        ivec2 cell=clamp(base+ivec2(x,y),ivec2(0),size-1);
        vec2 center=(vec2(cell)+0.5)/vec2(size);
        vec4 candidate=texelFetch(field,cell,0);
        float score=candidate.z-5.0*difference(color,textureLod(image,center,0.0).rgb)
            -0.15*length((center-p)*vec2(size));
        if(score>bestScore){bestScore=score;best=candidate;}
    }
    return best;
}

float evaluate(vec2 uv,float t,vec2 extent,vec2 displacement,out vec2 a,out vec2 b) {
    a=uv-t*displacement/extent;
    b=uv+(1.0-t)*displacement/extent;
    if(!inside(a)||!inside(b)) return 0.0;
    vec4 f=textureLod(forwardFlow,a,0.0),r=textureLod(backwardFlow,b,0.0);
    float residual=length(decode(f)-displacement)+length(decode(r)+displacement);
    float tolerance=min(6.0,2.5+0.08*length(displacement));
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
// Equal endpoint colors do not mean the output pixel is stationary: a moving
// object may cross background that is visible at both source times. Accept a
// nearby trajectory only when both warped endpoints verify that object.
bool resolveBetweenStationaryEndpoints(vec2 uv,float t,vec2 extent,vec4 nativeColor,out vec4 result) {
    ivec2 size=textureSize(forwardFlow,0);
    ivec2 cell=clamp(ivec2(uv*vec2(size)),ivec2(0),size-1);
    float best=0.55;
    for(int ring=1;ring<=3;ring+=2){
        for(int i=0;i<4;++i){
            ivec2 offset=i<2?ivec2(i==0?-ring:ring,0):ivec2(0,i==2?-ring:ring);
            ivec2 at=cell+offset;
            if(any(lessThan(at,ivec2(0)))||any(greaterThanEqual(at,size)))continue;
            for(int direction=0;direction<2;++direction){
                vec4 hint=direction==0?texelFetch(forwardFlow,at,0):texelFetch(backwardFlow,at,0);
                vec2 v=(direction==0?1.0:-1.0)*decode(hint);
                if(hint.z<0.55||length(v)<4.0)continue;
                vec2 a,b;
                float q=evaluate(uv,t,extent,v,a,b);
                if(q<=best)continue;
                vec4 ca=sampleOld(a),cb=sampleNew(b);
                if(min(difference(ca.rgb,nativeColor.rgb),difference(cb.rgb,nativeColor.rgb))<0.065)continue;
                best=q;
                result=mix(ca,cb,t);
            }
        }
        if(best>=0.85)break;
    }
    return best>0.55;
}

// Field samples are anchored to their own frame. Refine a destination
// hypothesis by sampling that field at its projected endpoint.
vec2 refineEndpoint(sampler2D flow,vec2 uv,float phase,vec2 extent,vec2 v){
    vec2 initial=v;
    for(int i=0;i<3;++i){
        vec2 p=uv-phase*v/extent;
        if(!inside(p))return initial;
        vec4 s=textureLod(flow,p,0.0);
        if(s.z<0.3)return initial;
        v=mix(v,decode(s),0.7);
    }
    return v;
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
    vec4 fallback=t<0.5?a0:b0;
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
    vec4 fallback=t<0.5?oldColor:newColor;
    vec4 f=edgeFlow(forwardFlow,previousFrame,uv),b=edgeFlow(backwardFlow,currentFrame,uv);
    if(difference(oldColor.rgb,newColor.rgb)<0.008){
        vec4 recovered;
        if(resolveBetweenStationaryEndpoints(uv,t,extent,newColor,recovered))return recovered;
        if(max(length(decode(f)),length(decode(b)))<1.0)return newColor;
    }
    // Test both endpoint hypotheses. At occlusion boundaries one may be
    // better than the average, but it must still be supported by both fields.
    vec2 a1,b1,a2,b2;
    float q1=evaluate(uv,t,extent,decode(f),a1,b1);
    float q2=evaluate(uv,t,extent,-decode(b),a2,b2);
    bool first=q1>=q2;
    float q=max(q1,q2);
    if(q<0.42){
        vec2 a,bpos;
        vec2 vf=refineEndpoint(forwardFlow,uv,t,extent,decode(f));
        vec2 vr=-refineEndpoint(backwardFlow,uv,1.0-t,extent,decode(b));
        float cq=evaluate(uv,t,extent,vf,a,bpos);
        if(cq>q){q=cq;a1=a;b1=bpos;first=true;}
        cq=evaluate(uv,t,extent,vr,a,bpos);
        if(cq>q){q=cq;a1=a;b1=bpos;first=true;}
    }
    // Dense quality modes test nearby cell hypotheses using local image
    // agreement, instead of blindly interpolating vectors across edges.
    if(mode>=2){
        vec2 cell=1.0/vec2(textureSize(forwardFlow,0));
        for(int i=0;i<4;++i){
            vec2 at=clamp(uv+(i<2?vec2(i==0?-cell.x:cell.x,0):vec2(0,i==2?-cell.y:cell.y)),0.0,1.0);
            vec2 a,bpos;
            float candidate=evaluate(uv,t,extent,decode(textureLod(forwardFlow,at,0.0)),a,bpos);
            if(candidate>q){q=candidate;a1=a;b1=bpos;first=true;}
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
