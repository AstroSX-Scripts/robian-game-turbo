#pragma once
namespace virtual_blur {
inline constexpr char frameGenMotionFragment[]=R"FG(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
uniform sampler2D previousFrame,currentFrame,coarseSeed;
uniform vec2 fgExtent;
uniform int fgReverse,fgFine,fgTemporalValid;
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
vec4 estimate(sampler2D source,sampler2D target,sampler2D seed,vec2 p,vec2 extent,bool fine,bool temporal,float transportSign) {
    vec2 invExtent=1.0/extent;
    float radius=fine?3.0:8.0;
    vec3 refs[9];
    for(int i=0;i<9;++i)
        refs[i]=textureLod(source,clamp(p+taps[i]*radius*invExtent,0.5*invExtent,1.0-0.5*invExtent),0.0).rgb;
    vec2 best=vec2(0);
    float variation=0.0;
    for(int i=1;i<9;++i) variation=max(variation,difference(refs[0],refs[i]));
    // A textureless patch matches every displacement inside its region, so
    // it carries no motion evidence. Report it as unknown, not stationary.
    float structure=smoothstep(0.01,0.06,variation);
    float zero=patchCost(target,p,best,invExtent,radius,refs),cost=zero,score=zero;
    if(zero<0.004)return vec4(vec2(128.0/255.0),structure,zero);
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
    // The coarse grid searches its whole range exhaustively: its sparse
    // patch has a piecewise-constant cost on flat-shaded content, so greedy
    // descent stops on a plateau far from the true shift. On repetitive
    // texture a distant alias may fit marginally better, so it must beat the
    // previous frame's motion clearly.
    if(!fine){
        vec2 prior=best;float priorScore=score;
        score-=0.01;
        for(int y=-15;y<=15;++y)for(int x=-15;x<=15;++x)
            consider(target,p,vec2(x,y)*4.0,invExtent,radius,refs,best,cost,score);
        if(best==prior)score=priorScore;
        vec2 center=best;
        for(int i=1;i<9;++i)consider(target,p,center+taps[i]*2.0,invExtent,radius,refs,best,cost,score);
        center=best;
        for(int i=1;i<9;++i)consider(target,p,center+taps[i],invExtent,radius,refs,best,cost,score);
    }
    int levels=fine?4:0;
    for(int level=0;level<6;++level) {
        if(level>=levels || cost<0.002) break;
        float stepSize=exp2(float((fine?3:5)-level));
        vec2 center=best;
        for(int i=1;i<9;++i)
            consider(target,p,center+taps[i]*stepSize,invExtent,radius,refs,best,cost,score);
    }
    if(fine){
        // Extra subpixel refinement, including alternatives at larger offsets.
        vec2 center=best;
        for(int i=1;i<9;++i) consider(target,p,center+taps[i]*2.0,invExtent,radius,refs,best,cost,score);
        center=best;
        for(int i=1;i<9;++i) consider(target,p,center+taps[i]*0.5,invExtent,radius,refs,best,cost,score);
    }
    float improvement=max(0.0,zero-cost)/max(zero,0.008);
    float confidence=(1.0-smoothstep(0.035,0.15,cost))*
        smoothstep(0.04,0.45,improvement)*structure;
    // Vectors remain in half-resolution motion-image pixels on both grids.
    return vec4((best*2.0+128.0)/255.0,confidence,clamp(cost,0.0,1.0));
}
// Spatial candidate propagation (true-motion search). An independent block
// search cannot resolve textureless or edge-aligned blocks: every shift
// along the ambiguous direction has the same patch cost. Test the vectors
// of neighbouring blocks and a robust local affine prediction (exact for
// rotation, scaling and shear) against this block's own patch, and break
// near-ties toward the motion of the surrounding surface.
vec4 propagate(sampler2D field,sampler2D source,sampler2D target,ivec2 cell,vec2 extent){
    ivec2 size=textureSize(field,0);
    cell=clamp(cell,ivec2(0),size-1);
    vec2 p=(vec2(cell)+0.5)/vec2(size);
    vec2 invExtent=1.0/extent;
    const float radius=3.0;
    vec3 refs[9];
    for(int i=0;i<9;++i)
        refs[i]=textureLod(source,clamp(p+taps[i]*radius*invExtent,0.5*invExtent,1.0-0.5*invExtent),0.0).rgb;
    float variation=0.0;
    for(int i=1;i<9;++i) variation=max(variation,difference(refs[0],refs[i]));
    float structure=smoothstep(0.01,0.06,variation);
    vec4 own=texelFetch(field,cell,0);
    vec2 vs[25];float ws[25];
    float total=0.0;
    vec3 ax=vec3(decode(own).x,0,0),ay=vec3(decode(own).y,0,0);
    for(int y=-2;y<=2;++y)for(int x=-2;x<=2;++x){
        int k=(y+2)*5+x+2;
        ivec2 at=clamp(cell+ivec2(x,y),ivec2(0),size-1);
        vec4 s=texelFetch(field,at,0);
        float shade=difference(refs[0],textureLod(source,(vec2(at)+0.5)/vec2(size),0.0).rgb)/0.08;
        vs[k]=decode(s);
        ws[k]=exp(-0.2*float(x*x+y*y))*s.z*(1.0-smoothstep(0.045,0.17,s.w))/(1.0+shade*shade);
        total+=ws[k];
    }
    // Robust local affine fit v(x)=v0+A*x over the same-surface neighbours.
    vec2 fitted=decode(own);
    if(total>1e-3){
        for(int pass=0;pass<3;++pass){
            mat3 m=mat3(0);vec3 rx=vec3(0),ry=vec3(0);float support=0.0;
            for(int k=0;k<25;++k){
                vec3 basis=vec3(1.0,float(k%5-2),float(k/5-2));
                float w=ws[k];
                if(pass>0){
                    vec2 predicted=vec2(dot(ax,basis),dot(ay,basis));
                    float r=length(vs[k]-predicted)/(1.0+0.08*length(predicted));
                    w/=1.0+r*r*r*r;
                }
                m+=w*outerProduct(basis,basis);rx+=w*vs[k].x*basis;ry+=w*vs[k].y*basis;support+=w;
            }
            if(support<1e-4)break;
            m[1][1]+=0.15*support;m[2][2]+=0.15*support;
            mat3 inv=inverse(m);ax=inv*rx;ay=inv*ry;
        }
        fitted=vec2(ax.x,ay.x);
    }
    vec2 best=decode(own);float bestCost=1e3,bestScore=1e3;
    for(int k=-2;k<25;++k){
        if(k>=0&&(abs(k%5-2)>1||abs(k/5-2)>1)&&k!=2&&k!=10&&k!=14&&k!=22)continue;
        vec2 c=k==-2?decode(own):(k==-1?fitted:vs[k]);
        c=clamp(c,vec2(-128),vec2(128));
        if(!inside(p+c*invExtent))continue;
        float bias=0.0;
        for(int j=0;j<25;++j)bias+=ws[j]*min(length(c-vs[j]),4.0);
        bias/=max(total,1e-3);
        float cost=patchCost(target,p,c,invExtent,radius,refs);
        float score=cost+0.004*bias;
        if(score<bestScore){bestScore=score;bestCost=cost;best=c;}
    }
    // Subpixel polish of the winner on the block's own patch.
    vec2 center=best;
    for(int i=1;i<9;++i){
        vec2 c=center+taps[i]*0.5;
        float bias=0.0;
        for(int j=0;j<25;++j)bias+=ws[j]*min(length(c-vs[j]),4.0);
        bias/=max(total,1e-3);
        float cost=patchCost(target,p,c,invExtent,radius,refs);
        if(cost+0.004*bias<bestScore){bestScore=cost+0.004*bias;bestCost=cost;best=c;}
    }
    // Parabolic sub-pixel fit of the patch cost. Half-pixel quantisation
    // misaligns both endpoint samples and doubles every sharp edge.
    {
        float c0=patchCost(target,p,best,invExtent,radius,refs);
        float xm=patchCost(target,p,best-vec2(0.5,0),invExtent,radius,refs);
        float xp=patchCost(target,p,best+vec2(0.5,0),invExtent,radius,refs);
        float ym=patchCost(target,p,best-vec2(0,0.5),invExtent,radius,refs);
        float yp=patchCost(target,p,best+vec2(0,0.5),invExtent,radius,refs);
        float cx=xm-2.0*c0+xp,cy=ym-2.0*c0+yp;
        vec2 offset=vec2(cx>1e-5?0.25*(xm-xp)/cx:0.0,cy>1e-5?0.25*(ym-yp)/cy:0.0);
        best+=clamp(offset,vec2(-0.25),vec2(0.25));
    }
    float consensus=0.0,coverage=0.0;
    for(int j=0;j<25;++j){
        float d=length(best-vs[j]);
        consensus+=ws[j]*exp(-0.5*d*d);
        coverage+=exp(-0.2*float((j%5-2)*(j%5-2)+(j/5-2)*(j/5-2)));
    }
    consensus=clamp(consensus/coverage*2.0,0.0,1.0);
    float matched=1.0-smoothstep(0.035,0.15,bestCost);
    float confidence=matched*max(structure,0.9*consensus);
    return vec4((best*2.0+128.0)/255.0,confidence,clamp(bestCost,0.0,1.0));
}
void main() {
    if(fgFine==3){
        if(fgReverse==0)color=propagate(coarseSeed,previousFrame,currentFrame,ivec2(gl_FragCoord.xy),fgExtent);
        else color=propagate(coarseSeed,currentFrame,previousFrame,ivec2(gl_FragCoord.xy),fgExtent);
        return;
    }
    if(fgFine==2){
        if(gl_FragCoord.x<1.0)color=globalMotion(coarseSeed);
        else color=vec4(0);
        return;
    }
    if(fgReverse==0)color=estimate(previousFrame,currentFrame,coarseSeed,uv,fgExtent,fgFine!=0,fgTemporalValid!=0,-1.0);
    else color=estimate(currentFrame,previousFrame,coarseSeed,uv,fgExtent,fgFine!=0,fgTemporalValid!=0,1.0);
}
)FG";
inline constexpr char frameGenResolveFragment[]=R"FG(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
uniform sampler2D previousFrame,currentFrame,forwardFlow,backwardFlow,globalFlow;
uniform vec2 fgExtent;
uniform float fgPhase;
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

// Sample a block field at a continuous position. Inside one surface the
// field varies smoothly (rotation and scaling give a linear field), so it is
// interpolated; across a motion boundary only cells moving like the
// reference hypothesis contribute, so two objects are never averaged.
vec2 fieldAt(sampler2D field,vec2 p,vec2 reference){
    ivec2 size=textureSize(field,0);
    vec2 g=p*vec2(size)-0.5;
    ivec2 base=ivec2(floor(g));
    vec2 f=g-vec2(base);
    // Cells of another motion layer get no weight. Where no cell supports
    // the hypothesis, the layer is absent here: keep the hypothesis instead
    // of silently replacing it by the other layer's vector.
    vec2 sum=reference*0.05;float total=0.05;
    for(int y=0;y<2;++y)for(int x=0;x<2;++x){
        vec2 v=decode(texelFetch(field,clamp(base+ivec2(x,y),ivec2(0),size-1),0));
        float d=length(v-reference)/(1.5+0.1*length(reference));
        float w=(x==0?1.0-f.x:f.x)*(y==0?1.0-f.y:f.y)*exp(-d*d);
        sum+=w*v;total+=w;
    }
    return sum/total;
}
// Fields are anchored at their source frame: the pixel reaching uv at time
// t left x0 with x0+t*F(x0)=uv. Solve for the trajectory through uv rather
// than reusing the vector stored at uv (wrong for rotation and scaling).
vec2 projectForward(vec2 uv,float t,vec2 extent,vec2 d){
    for(int i=0;i<2;++i){
        vec2 a=uv-t*d/extent;
        if(!inside(a))break;
        d=fieldAt(forwardFlow,a,d);
    }
    return d;
}
vec2 projectBackward(vec2 uv,float t,vec2 extent,vec2 d){
    for(int i=0;i<2;++i){
        vec2 b=uv+(1.0-t)*d/extent;
        if(!inside(b))break;
        d=-fieldAt(backwardFlow,b,-d);
    }
    return d;
}
// Photometric agreement of the two endpoint samples of one trajectory. The
// centre must agree; of the eight neighbours only the better half is used,
// so a pixel on an object's own silhouette (half of its neighbourhood is a
// different surface) is not rejected, while a repetitive-texture match whose
// whole neighbourhood disagrees still is.
float trajectoryError(vec2 a,vec2 b,vec2 px){
    float centre=difference(sampleOld(a).rgb,sampleNew(b).rgb);
    if(centre>=0.14)return centre;
    float e[4];
    for(int i=0;i<4;++i){
        vec2 o=(i<2?vec2(i==0?-1.0:1.0,0.0):vec2(0.0,i==2?-1.0:1.0))*px;
        e[i]=difference(sampleOld(clamp(a+o,0.0,1.0)).rgb,sampleNew(clamp(b+o,0.0,1.0)).rgb);
    }
    // Mean of the two smallest neighbour errors.
    for(int i=0;i<2;++i)for(int j=i+1;j<4;++j)if(e[j]<e[i]){float s=e[i];e[i]=e[j];e[j]=s;}
    return max(centre,0.5*(e[0]+e[1]));
}
// Does the frame-0 pixel at p move with displacement w (and frame 1 at q)?
float movesOld(vec2 p,vec2 w,vec2 extent){
    vec2 q=p+w/extent;
    if(!inside(q))return 0.0;
    return 1.0-smoothstep(0.03,0.09,difference(sampleOld(p).rgb,sampleNew(q).rgb));
}
float movesNew(vec2 q,vec2 w,vec2 extent){
    vec2 p=q-w/extent;
    if(!inside(p))return 0.0;
    return 1.0-smoothstep(0.03,0.09,difference(sampleOld(p).rgb,sampleNew(q).rgb));
}

float diagnosticFallback=0.0,diagnosticQuality=1.0;
vec4 synthesize(vec2 uv,float t,vec2 extent) {
    vec4 isolated;
    if(isolatedResolve(uv,t,extent,isolated))return isolated;
    vec4 oldColor=textureLod(previousFrame,uv,0.0);
    vec4 newColor=textureLod(currentFrame,uv,0.0);
    if(difference(oldColor.rgb,newColor.rgb)<0.008){
        vec4 f=edgeFlow(forwardFlow,previousFrame,uv),b=edgeFlow(backwardFlow,currentFrame,uv);
        vec4 recovered;
        if(resolveBetweenStationaryEndpoints(uv,t,extent,newColor,recovered))return recovered;
        if(max(length(decode(f)),length(decode(b)))<1.0)return newColor;
    }
    // Two motion layers near this pixel: the best supported vector among
    // the surrounding forward and backward cells, and the best supported
    // vector that moves differently from it (the other side of a boundary).
    ivec2 size=textureSize(forwardFlow,0);
    ivec2 base=ivec2(floor(uv*vec2(size)-0.5));
    vec2 c[8];float cw[8];
    for(int i=0;i<4;++i){
        ivec2 at=clamp(base+ivec2(i&1,i>>1),ivec2(0),size-1);
        vec4 sf=texelFetch(forwardFlow,at,0),sb=texelFetch(backwardFlow,at,0);
        c[i]=decode(sf);cw[i]=sf.z*(1.0-smoothstep(0.045,0.17,sf.w))+0.001;
        c[i+4]=-decode(sb);cw[i+4]=sb.z*(1.0-smoothstep(0.045,0.17,sb.w))+0.001;
    }
    int first=0;
    for(int i=1;i<8;++i)if(cw[i]>cw[first])first=i;
    // The second layer is the best supported vector that differs from the
    // first, not the most different one: occlusion zones produce outliers.
    vec2 layer0=c[first],layer1=layer0;float separation=0.0;
    for(int i=0;i<8;++i){
        float s=cw[i]*smoothstep(1.0,2.0,length(c[i]-layer0));
        if(s>separation){separation=s;layer1=c[i];}
    }
    // Below two motion pixels the occlusion band is narrower than the
    // filtering footprint, and layer membership cannot be decided.
    bool layered=length(layer1-layer0)>2.0;
    vec2 px=1.0/extent;
    vec4 result=t<0.5?oldColor:newColor;
    float q=0.0,occlusionQ=0.0;vec4 occlusion=result;
    vec4 camera=texelFetch(globalFlow,ivec2(0),0);
    vec2 pathA=projectForward(uv,t,extent,layer0);
    vec2 pathB=layered?projectForward(uv,t,extent,layer1):layer1;
    for(int i=0;i<5;++i){
        if(i>=2&&i<4&&!layered)continue;
        // A single motion layer whose first trajectory is photometrically
        // verified needs no further hypotheses.
        if(!layered&&q>0.9)break;
        vec2 d;
        if(i==0)d=pathA;
        else if(i==1)d=projectBackward(uv,t,extent,layer0);
        else if(i==2)d=pathB;
        else if(i==3)d=projectBackward(uv,t,extent,layer1);
        else d=camera.z>0.5?decode(camera):layer0;
        vec2 a=uv-t*d/extent,bp=uv+(1.0-t)*d/extent;
        bool inA=inside(a),inB=inside(bp);
        if(inA&&inB){
            float score=1.0-smoothstep(0.025,0.14,trajectoryError(a,bp,px));
            if(score>q){q=score;result=mix(sampleOld(a),sampleNew(bp),t);}
        }
        if(i==4||!layered)continue;
        // Occlusion: this layer is visible at only one endpoint when the
        // other endpoint's pixel belongs to (moves with) the other layer.
        vec2 other=i<2?pathB:pathA;
        float hiddenNew=inB?movesNew(bp,other,extent):1.0;
        float hiddenOld=inA?movesOld(a,other,extent):1.0;
        // The visible sample must itself be moving along this trajectory
        // according to its own field, or a neighbouring surface (e.g. a
        // static occluder) would be pulled into the revealed area.
        float tolerance=1.5+0.1*length(d);
        if(inA){
            float own=1.0-smoothstep(tolerance,2.5*tolerance,length(decode(textureLod(forwardFlow,a,0.0))-d));
            float s=hiddenNew*(1.0-movesOld(a,other,extent))*own*0.8;
            if(s>occlusionQ){occlusionQ=s;occlusion=sampleOld(a);}
        }
        if(inB){
            float own=1.0-smoothstep(tolerance,2.5*tolerance,length(decode(textureLod(backwardFlow,bp,0.0))+d));
            float s=hiddenOld*(1.0-movesNew(bp,other,extent))*own*0.8;
            if(s>occlusionQ){occlusionQ=s;occlusion=sampleNew(bp);}
        }
    }
    if(q<0.5&&occlusionQ>q){q=occlusionQ;result=occlusion;}
    diagnosticQuality=q;
    if(q<0.1){diagnosticFallback=1.0;return t<0.5?oldColor:newColor;}
    return result;
}

void main(){color=synthesize(uv,abs(fgPhase),fgExtent);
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

vec4 synthesize(vec2 uv,float t,vec2 extent) {
    vec4 oldColor=textureLod(previousFrame,uv,0.0);
    vec4 newColor=textureLod(currentFrame,uv,0.0);
    vec4 fallback=t<0.5?oldColor:newColor;
    vec4 f=edgeFlow(forwardFlow,previousFrame,uv),b=edgeFlow(backwardFlow,currentFrame,uv);
    if(difference(oldColor.rgb,newColor.rgb)<0.008){
        vec4 recovered;
        if(resolveBetweenStationaryEndpoints(uv,t,extent,newColor,recovered))return recovered;
        if(max(length(decode(f)),length(decode(b)))<1.0)return newColor;
    }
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
    if(q<0.12)return fallback;
    vec2 a=first?a1:a2,bpos=first?b1:b2;
    vec4 warped=mix(textureLod(previousFrame,a,0.0),textureLod(currentFrame,bpos,0.0),t);
    return mix(fallback,warped,smoothstep(0.12,0.42,q));
}

void main(){color=synthesize(uv,fgPhase,fgExtent);}
)FG";
}
