// Frozen exhaustive candidate validation from eb6e6ae, for output equivalence.
void consider(sampler2D target,vec2 p,vec2 candidate,vec2 invExtent,float radius,
              vec3 refs[9],inout vec2 best,inout float cost,inout float score) {
    candidate=clamp(candidate,vec2(-63),vec2(63));
    float error=patchCost(target,p,candidate,invExtent,radius,refs);
    float rank=error+0.00008*length(candidate);
    if(rank<score) { best=candidate;cost=error;score=rank; }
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
    float confidence=sqrt(max(0.0,f.z*r.z));
    float matching=1.0-smoothstep(0.045,0.17,max(f.w,r.w));
    return agreement*photometric*matching*confidence;
}
