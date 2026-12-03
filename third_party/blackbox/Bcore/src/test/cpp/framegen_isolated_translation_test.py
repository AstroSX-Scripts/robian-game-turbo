#!/usr/bin/env python3
"""Run the real isolated-translation GLES shaders on a surfaceless Mesa EGL context.

Requires Python 3, NumPy, libEGL and either libGLESv2 or libGL.
This tests image content, not Android presentation or Vulkan driver timing.
"""
import ctypes as C
import os
from pathlib import Path
import re
import numpy as np

os.environ.setdefault("EGL_PLATFORM", "surfaceless")
E = C.CDLL("libEGL.so.1")
try:
    G = C.CDLL("libGLESv2.so.2")
except OSError:
    G = C.CDLL("libGL.so.1")
I, U, P, F = C.c_int, C.c_uint, C.c_void_p, C.c_float

def fn(lib, name, ret, *args):
    f = getattr(lib, name)
    f.restype, f.argtypes = ret, args
    return f

def gl(name, ret, *args):
    return fn(G, "gl" + name, ret, *args)

display = fn(E, "eglGetDisplay", P, P)(None)
major, minor = I(), I()
assert fn(E, "eglInitialize", U, P, C.POINTER(I), C.POINTER(I))(
    display, C.byref(major), C.byref(minor))
assert fn(E, "eglBindAPI", U, U)(0x30A0)
attrs = (I * 13)(0x3033, 1, 0x3040, 0x40, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3038)
config, count = P(), I()
assert fn(E, "eglChooseConfig", U, P, C.POINTER(I), C.POINTER(P), I, C.POINTER(I))(
    display, attrs, C.byref(config), 1, C.byref(count)) and count.value
surface = fn(E, "eglCreatePbufferSurface", P, P, P, C.POINTER(I))(
    display, config, (I * 5)(0x3057, 256, 0x3056, 128, 0x3038))
context = fn(E, "eglCreateContext", P, P, P, P, C.POINTER(I))(
    display, config, None, (I * 3)(0x3098, 3, 0x3038))
assert context and surface
assert fn(E, "eglMakeCurrent", U, P, P, P, P)(display, surface, surface, context)

def shader(kind, source):
    handle = gl("CreateShader", U, U)(kind)
    text = C.c_char_p(source.encode())
    gl("ShaderSource", None, U, I, C.POINTER(C.c_char_p), C.POINTER(I))(handle, 1, C.byref(text), None)
    gl("CompileShader", None, U)(handle)
    ok = I()
    gl("GetShaderiv", None, U, U, C.POINTER(I))(handle, 0x8B81, C.byref(ok))
    if not ok.value:
        log = C.create_string_buffer(8192)
        gl("GetShaderInfoLog", None, U, I, C.POINTER(I), C.c_char_p)(handle, 8192, None, log)
        raise RuntimeError(log.value.decode())
    return handle

vertex = shader(0x8B31, """#version 300 es
out vec2 uv;
void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);uv=p;gl_Position=vec4(p*2.0-1.0,0,1);}
""")

def program(source):
    handle = gl("CreateProgram", U)()
    attach = gl("AttachShader", None, U, U)
    attach(handle, vertex)
    attach(handle, shader(0x8B30, source))
    gl("LinkProgram", None, U)(handle)
    ok = I()
    gl("GetProgramiv", None, U, U, C.POINTER(I))(handle, 0x8B82, C.byref(ok))
    if not ok.value:
        log = C.create_string_buffer(8192)
        gl("GetProgramInfoLog", None, U, I, C.POINTER(I), C.c_char_p)(handle, 8192, None, log)
        raise RuntimeError(log.value.decode())
    return handle

header = Path(__file__).resolve().parents[2] / "main/cpp/MotionBlur/FrameGenerationShaders.h"
sources = re.findall(r'R"FG\((.*?)\)FG"', header.read_text(), re.S)
assert len(sources) == 4
motion, resolve, isolated, compat = map(program, sources)

textures = {}
def texture(unit, data):
    if unit not in textures:
        name = U()
        gl("GenTextures", None, I, C.POINTER(U))(1, C.byref(name))
        textures[unit] = name
    gl("ActiveTexture", None, U)(0x84C0 + unit)
    gl("BindTexture", None, U, U)(0x0DE1, textures[unit])
    param = gl("TexParameteri", None, U, U, I)
    for key, value in ((0x2801, 0x2601), (0x2800, 0x2601), (0x2802, 0x812F), (0x2803, 0x812F)):
        param(0x0DE1, key, value)
    gl("TexImage2D", None, U, I, I, I, I, I, U, U, P)(
        0x0DE1, 0, 0x8058, data.shape[1], data.shape[0], 0, 0x1908, 0x1401, data.ctypes.data)

def render(p, width, height, phase=0, temporal=0, fine=2, reverse=0, mode=1):
    gl("UseProgram", None, U)(p)
    location = gl("GetUniformLocation", I, U, C.c_char_p)
    ui = gl("Uniform1i", None, I, I)
    for key, unit in ((b"previousFrame", 0), (b"currentFrame", 1), (b"coarseSeed", 2),
                      (b"forwardFlow", 2), (b"backwardFlow", 3), (b"globalFlow", 4),
                      (b"fgFine", fine), (b"fgMode", mode), (b"fgReverse", reverse),
                      (b"previousIsolated", 4), (b"fgTemporalValid", temporal)):
        ui(location(p, key), unit)
    gl("Uniform2f", None, I, F, F)(location(p, b"fgExtent"), 128, 64)
    gl("Uniform1f", None, I, F)(location(p, b"fgPhase"), phase)
    gl("Viewport", None, I, I, I, I)(0, 0, width, height)
    gl("DrawArrays", None, U, I, I)(4, 0, 3)
    pixels = np.zeros((height, width, 4), np.uint8)
    gl("ReadPixels", None, I, I, I, I, U, U, P)(0, 0, width, height, 0x1908, 0x1401, pixels.ctypes.data)
    assert gl("GetError", U)() == 0
    return pixels

def frame(x, y, width=40, height=40):
    pixels = np.zeros((128, 256, 4), np.uint8)
    pixels[:, :, 3] = 255
    pixels[max(0,y):min(128,y+height), max(0,x):min(256,x+width), :3] = 255
    return pixels

texture(2, np.full((8, 16, 4), (128, 128, 0, 0), np.uint8))
texture(3, np.full((8, 16, 4), (128, 128, 0, 0), np.uint8))
texture(4, np.zeros((1, 4, 4), np.uint8))
for dx, dy in ((-96, 0), (96, 0), (24, 16), (-24, -16)):
    x, y = (106 if dx < 0 else 30), (55 if dy < 0 else 30)
    texture(0, frame(x, y))
    texture(1, frame(x+dx, y+dy))
    metadata = render(isolated, 4, 1)
    assert np.any(metadata[0, 1]), (dx, dy, "translation rejected")
    texture(4, metadata)
    for i in range(1, 8):
        pixels = render(resolve, 256, 128, i / 8)
        expected = frame(x+dx*i//8, y+dy*i//8)
        error = np.abs(pixels.astype(int) - expected.astype(int)).max()
        assert error <= 2, (dx, dy, i, error)
    print(f"PASS {dx:+d},{dy:+d}: all seven intermediate images")
texture(0, frame(30, 30))
texture(1, frame(60, 30, 60, 40))
assert not np.any(render(isolated, 4, 1)[0, 1])
print("PASS changing silhouette rejected")
two_old = frame(20, 40)
two_old[40:80, 80:95, :3] = 255
two_new = frame(36, 40)
two_new[40:80, 97:112, :3] = 255
texture(0, two_old)
texture(1, two_new)
assert not np.any(render(isolated, 4, 1)[0, 1]), "independent shapes used one rigid displacement"
print("PASS independently moving flat shapes reject isolated displacement")
# A foreground remains rigid even when only part of it is visible.
for x, y, dx, dy in ((8, 40, -16, 0), (-8, 40, 16, 0),
                      (208, 40, 16, 0), (224, 40, -16, 0),
                      (80, 8, 0, -16), (80, -8, 0, 16),
                      (80, 80, 0, 16), (80, 96, 0, -16),
                      (8, 8, -16, -16), (-8, -8, 16, 16)):
    texture(0, frame(x, y))
    texture(1, frame(x+dx, y+dy))
    metadata = render(isolated, 4, 1)
    assert np.any(metadata[0, 1]), (x, y, dx, dy, "clipped translation rejected")
    texture(4, metadata)
    for i in range(1, 8):
        pixels = render(resolve, 256, 128, i / 8)
        expected = frame(x+dx*i//8, y+dy*i//8)
        error = np.abs(pixels.astype(int) - expected.astype(int)).max()
        assert error <= 2, (x, y, dx, dy, i, error)
    print(f"PASS clipped translation {x},{y} {dx:+d},{dy:+d}")
# A discontinuous opposite-edge reappearance is not a known rigid motion.
texture(0, frame(-24, 40))
texture(1, frame(240, 40))
assert not np.any(render(isolated, 4, 1)[0, 1])
print("PASS discontinuous jump rejected")

# The first visible frame is already inside the screen. Reuse a known
# positive 48-pixel displacement from an earlier, valid pair.
texture(0, frame(40, 40))
texture(1, frame(88, 40))
prior = render(isolated, 4, 1)
assert np.any(prior[0, 1])
texture(4, prior)
texture(0, frame(-40, 40))
texture(1, frame(8, 40))
metadata = render(isolated, 4, 1, temporal=1)
assert metadata[0, 1, 0] >= 128, "expected temporal entry flag"
texture(4, metadata)
for i in range(1, 8):
    pixels = render(resolve, 256, 128, i / 8)
    expected = frame(-40+48*i//8, 40)
    assert np.abs(pixels.astype(int)-expected.astype(int)).max() <= 2, i
print("PASS temporal entry from empty endpoint")

# At 5 FPS x16 each of the fifteen images must advance 3 pixels for a
# 48-pixel source displacement. Exact screen contact used to reject valid
# vectors and hold the old endpoint for phases 1..7, then jump at phase 8.
for x in (0, 1, 167, 168, 169):
    texture(0, frame(x, 40))
    texture(1, frame(x+48, 40))
    metadata = render(isolated, 4, 1)
    assert np.any(metadata[0, 1]), (x, "exact screen contact rejected")
    texture(4, metadata)
    for i in range(1, 16):
        pixels = render(resolve, 256, 128, i/16)
        assert np.abs(pixels.astype(int)-frame(x+3*i,40).astype(int)).max() <= 2, (x,i)
print("PASS 5 FPS x16: all 15 phases at exact screen boundaries")

# Inject detector failure while running the actual production consistency
# checks, encoding and resolver. This must recover only from image evidence.
failed_detector = program(sources[2].replace(
    "vec4 measureIsolated(sampler2D a,sampler2D b,vec2 extent){",
    "vec4 measureIsolated(sampler2D a,sampler2D b,vec2 extent){return vec4(0);"))
texture(0, frame(20,40)); texture(1, frame(68,40))
prior = render(isolated,4,1)
for age in (1,2):
    texture(4,prior)
    texture(0,frame(20+age*48,40));texture(1,frame(68+age*48,40))
    prior=render(failed_detector,4,1,temporal=1)
    assert np.any(prior[0,1]) and prior[0,2,2]==255 and prior[0,2,3]==age
    texture(4,prior)
    for i in range(1,16):
        actual=render(resolve,256,128,i/16)
        assert np.abs(actual.astype(int)-frame(20+age*48+3*i,40).astype(int)).max()<=2
texture(0,frame(164,40));texture(1,frame(212,40))
assert not np.any(render(failed_detector,4,1,temporal=1)[0,1])
print("PASS intermittent failure recovery, fifteen phases, bounded history age")

texture(0,frame(40,40));texture(1,frame(88,40))
prior=render(isolated,4,1);texture(4,prior)
for dx in (-48,24,72):
    texture(0,frame(88,40));texture(1,frame(88+dx,40))
    assert not np.any(render(failed_detector,4,1,temporal=1)[0,1]), dx
    measured=render(isolated,4,1,temporal=1)
    assert np.any(measured[0,1]) and measured[0,2,2]==0
    texture(4,measured)
    for i in range(1,16):
        # Fractional pixels are covered by the earlier diagonal tests;
        # integer phases here allow a strict no-ghosting image comparison.
        if dx*i%16: continue
        actual=render(resolve,256,128,i/16)
        assert np.abs(actual.astype(int)-frame(88+dx*i//16,40).astype(int)).max()<=2
    texture(4,prior)
print("PASS abrupt reversal and acceleration reject stale vectors and use fresh motion")
texture(0,frame(40,40))
changed=frame(88,40);changed[8:24,180:200,:3]=255
texture(1,changed)
assert not np.any(render(failed_detector,4,1,temporal=1)[0,1])
texture(1,np.full((128,256,4),255,np.uint8))
assert not np.any(render(failed_detector,4,1,temporal=1)[0,1])
print("PASS unrelated object appearance and scene cut reject recovery")

# Both APIs share the recovery/measurement body exactly.
vk=(header.parent/'shaders/framegen_isolated.comp').read_text()
gles_source=sources[2]
a=gles_source[gles_source.index('vec4 diagnostics='):gles_source.index('\n\nvoid main()')]
b=vk[vk.index('vec4 diagnostics='):vk.index('\nvoid main()')]
assert a.strip()==b.replace('params.flowScale.x>0.5','fgTemporalValid!=0').replace('imageLoad(forwardOut,ivec2(1,0))','texelFetch(currentIsolated,ivec2(1,0),0)').replace('imageLoad(forwardOut,ivec2(2,0))','texelFetch(currentIsolated,ivec2(2,0),0)').replace('imageLoad(forwardOut,ivec2(3,0))','texelFetch(currentIsolated,ivec2(3,0),0)').strip()
print("PASS Vulkan/GLES recovery source parity")

# Textured scenes exercise local recovery independently of the flat-background
# fast path. A known historical candidate must pass the current patch cost.
rng=np.random.default_rng(7)
textured=rng.integers(0,256,(128,256,4),dtype=np.uint8)
textured[:,:,3]=255
shifted=np.zeros_like(textured);shifted[:,:,3]=255
shifted[:,48:]=textured[:,:-48]
texture(0,textured);texture(1,shifted)
texture(2,np.full((8,16,4),(176,128,255,0),np.uint8))
field=render(motion,16,8,temporal=1,fine=0)
assert tuple(field[4,5,:2])==(176,128) and field[4,5,2]>200, field[4,5]
# Stale positive motion must lose to the negative translation in current data.
texture(0,shifted);texture(1,textured)
reversed_field=render(motion,16,8,temporal=1,fine=0)
assert not (tuple(reversed_field[4,5,:2])==(176,128) and reversed_field[4,5,2]>128)
print("PASS local temporal recovery on textured scene and stale-direction rejection")

# A rotating textured camera background behind an opaque static occluder.
# The analytical fields test resolve consistency and disocclusion handling;
# they do not claim image-only estimation recovers arbitrary 3D depth.
yy,xx=np.mgrid[:128,:256].astype(float)
xx+=0.5;yy+=0.5
cx,cy=128.0,64.0
def rotate(x,y,angle):
    return (cx+np.cos(angle)*(x-cx)-np.sin(angle)*(y-cy),
            cy+np.sin(angle)*(x-cx)+np.cos(angle)*(y-cy))
def scene(x,y):
    out=np.empty((128,256,4),np.uint8)
    out[:,:,0]=np.clip(125+60*np.sin(x/9)+25*np.cos(y/7),0,255)
    out[:,:,1]=np.clip(125+55*np.sin(y/11)+30*np.cos((x+y)/13),0,255)
    out[:,:,2]=np.clip(90+45*np.sin((x-y)/12),0,255)
    out[:,:,3]=255
    return out
def encode_flow(dx,dy):
    out=np.zeros((128,256,4),np.uint8)
    out[:,:,0]=np.clip(np.rint(128+dx),1,255)
    out[:,:,1]=np.clip(np.rint(128+dy),1,255)
    out[:,:,2]=255
    return out
angle=0.08
bx,by=rotate(xx,yy,-angle)
fx,fy=rotate(xx,yy,angle)
a=scene(xx,yy);b=scene(bx,by)
f=encode_flow(fx-xx,fy-yy);back=encode_flow(bx-xx,by-yy)
mask=(xx>=104)&(xx<152)&(yy>=44)&(yy<84)
a[mask]=b[mask]=(10,20,255,255)
f[mask]=back[mask]=(128,128,255,0)
texture(0,a);texture(1,b);texture(2,f);texture(3,back)
texture(4,np.zeros((1,4,4),np.uint8))
for i in range(1,16):
    t=i/16
    actual=render(resolve,256,128,t)
    ex,ey=rotate(xx,yy,-angle*t);expected=scene(ex,ey);expected[mask]=(10,20,255,255)
    region=(xx>20)&(xx<236)&(yy>20)&(yy<108)&~mask
    error=np.abs(actual[:,:,:3].astype(int)-expected[:,:,:3].astype(int))[region].mean()
    assert error<9,(i,error)
    blue=(actual[:,:,2]>230)&(actual[:,:,1]<40)&(actual[:,:,0]<40)
    assert np.array_equal(blue,mask),(i,'occluder duplicated or stretched')
print('PASS camera rotation with opaque occlusion: all 15 phases, no duplicated/stretched occluder')

# A reverse field is anchored at the newer frame. Test historical transport
# while fault-injecting a fresh coarse-search failure, as for recovery above.
seed_only=program(sources[0].replace("int levels=fine?(mode==1?4:5):6;", "int levels=0;"))
seed=np.full((8,16,4),(96,128,255,0),np.uint8)
seed[:,3]=(80,128,255,0)
texture(0,textured);texture(1,shifted);texture(2,seed)
recovered=render(seed_only,16,8,temporal=1,fine=0,reverse=1)
assert tuple(recovered[4,5,:2])==(80,128) and recovered[4,5,2]>200,recovered[4,5]
print('PASS reverse temporal transport after a fresh estimation failure')

# Compare pruning to the frozen exhaustive implementation. Source fields and
# images include valid rotation, occlusion, zero confidence and poor matches.
reference = Path(__file__).with_name("framegen_reference.glsl").read_text()
def function_span(text, signature):
    start = text.index(signature)
    cursor = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[cursor] == "{") - (text[cursor] == "}")
        cursor += 1
    return start, cursor

def reference_program(source, signature):
    start, end = function_span(source, signature)
    rs, re = function_span(reference, signature)
    return program(source[:start] + reference[rs:re] + source[end:])

exhaustive_flow = reference_program(sources[0], "void consider(")
exhaustive_resolve = reference_program(sources[1], "float evaluate(")
texture(0, a); texture(1, b)
seed = np.full((8,16,4), (134,126,255,0), np.uint8)
seed[::2,::2] = (128,128,0,255)
texture(2, seed)
for mode in (1,2,4):
    for fine in (0,1):
        for reverse in (0,1):
            for temporal in (0,1):
                current = render(motion,32,16,mode=mode,fine=fine,reverse=reverse,temporal=temporal)
                expected = render(exhaustive_flow,32,16,mode=mode,fine=fine,reverse=reverse,temporal=temporal)
                assert np.array_equal(current,expected), (mode,fine,reverse,temporal,"pruning changed flow")
f[::4,::4,2]=0
back[1::4,1::4,3]=255
texture(2,f); texture(3,back);texture(4,np.zeros((1,4,4),np.uint8))
for mode in (1,2,4):
    for phase in range(1,16):
        current=render(resolve,256,128,phase/16,mode=mode)
        expected=render(exhaustive_resolve,256,128,phase/16,mode=mode)
        assert np.abs(current.astype(int)-expected.astype(int)).max()<=1,(mode,phase,"pruning changed resolve")
print("PASS exhaustive-reference equivalence: flow modes/history/directions and all 15 rotating/occluded resolve phases")

# Two independently moving objects cross gaps that are background in both
# endpoints. The single-object shortcut cannot represent this scene.
# Analytical flow isolates resolve behavior from the estimator.
yy, xx = np.mgrid[:128, :256]
background = np.empty((128, 256, 4), np.uint8)
background[:, :, :3] = (28 + (yy % 8))[:, :, None]
background[:, :, 3] = 255
objects = ((56, 24, 32, (245, 60, 35, 255)), (160, 80, -32, (30, 245, 80, 255)))

def layered_scene(t):
    pixels = background.copy()
    mask = np.zeros((128, 256), bool)
    for x, y, dx, color in objects:
        at = x + int(dx * t)
        pixels[y:y + 24, at:at + 24, :] = color
        mask[y:y + 24, at:at + 24] = True
    return pixels, mask

a, old_objects = layered_scene(0)
b, new_objects = layered_scene(1)
f = np.full((128, 256, 4), (128, 128, 255, 0), np.uint8)
r = f.copy()
for x, y, dx, _ in objects:
    f[y:y + 24, x:x + 24, 0] = 128 + dx
    r[y:y + 24, x + dx:x + dx + 24, 0] = 128 - dx
texture(0, a); texture(1, b)
texture(2, np.ascontiguousarray(f[4::8, 4::8]))
texture(3, np.ascontiguousarray(r[4::8, 4::8]))
texture(4, np.zeros((1, 4, 4), np.uint8))
for pipeline in (resolve, compat):
    tested_gaps = 0
    for phase in range(1, 16):
        t = phase / 16
        expected, moving_objects = layered_scene(t)
        # Ignore silhouette borders where the known flow changes abruptly.
        interior = moving_objects & np.roll(moving_objects, 6, 0) & np.roll(moving_objects, -6, 0)
        interior &= np.roll(moving_objects, 6, 1) & np.roll(moving_objects, -6, 1)
        gap = interior & ~old_objects & ~new_objects
        if not np.any(gap):
            continue
        tested_gaps += 1
        actual = render(pipeline, 256, 128, t)
        error = np.abs(actual.astype(int) - expected.astype(int))
        assert error[gap].max() <= 2, (phase, error[gap].max(), 'intermediate object missing')
        assert np.array_equal(actual[52:72], background[52:72]), (phase, 'unrelated static background changed')
    assert tested_gaps >= 7
print("PASS two independent objects in endpoint-background gaps, in advanced and compatibility resolve")


# The Vulkan compute and GLES fragment shaders use the same recovery rule.
signature = "bool resolveBetweenStationaryEndpoints("
start, end = function_span(sources[1], signature)
helper = sources[1][start:end]
for source in (sources[3], *(header.parent.joinpath("shaders", name).read_text()
                             for name in ("framegen.comp", "framegen_compat.comp"))):
    start, end = function_span(source, signature)
    assert source[start:end] == helper
print("PASS endpoint-gap recovery logic stays in sync across all four shaders")

# End-to-end: the real motion shaders infer vectors from two RGB endpoints.
# A separately rendered analytical image at each phase is the reference;
# no reference vectors are supplied to the estimator or the resolver.
def motion_scene(t, start, end, angle, scale, half_size):
    yy, xx = np.mgrid[:128, :256].astype(float)
    x = xx + 0.5 - (start[0] + (end[0] - start[0]) * t)
    y = yy + 0.5 - (start[1] + (end[1] - start[1]) * t)
    theta, zoom = angle * t, 1.0 + (scale - 1.0) * t
    u = (np.cos(theta) * x + np.sin(theta) * y) / zoom
    v = (-np.sin(theta) * x + np.cos(theta) * y) / zoom
    mask = (abs(u) < half_size[0]) & (abs(v) < half_size[1])
    shade = 27 * (np.sin(u / 2.8) + np.cos((v + u) / 3.7))
    pixels = np.full((128, 256, 4), (11, 16, 22, 255), np.uint8)
    pixels[mask, :3] = np.rint((240, 125, 63) + shade[mask, None]).clip(0, 255)
    return pixels, mask

def render_motion_flow(prog, mode, fine_dims):
    fields = []
    for reverse in (0, 1):
        texture(2, np.full((2, 4, 4), (128, 128, 0, 0), np.uint8))
        texture(2, render(prog, 4, 2, fine=0, reverse=reverse, mode=mode))
        fields.append(render(prog, *fine_dims, fine=1, reverse=reverse, mode=mode))
    return fields

def no_endpoint_refinement(source):
    start, stop = function_span(source, "vec2 refineEndpoint(")
    return source[:start] + source[start:source.index("{", start) + 1] + "return v;}" + source[stop:]

guard = "if(fine && cost>0.010 && variation>0.025)"
assert guard in sources[0]
translation_motion = program(sources[0].replace(guard, "if(false)"))
translation_resolve = program(no_endpoint_refinement(sources[1]))
motion_cases = (
    ("straight", (62, 40), (94, 40), 0.0, 1.0, (17, 15)),
    ("rotate and grow", (111, 62), (119, 57), 0.44, 1.24, (27, 18)),
    ("rotate and shrink", (101, 60), (96, 66), -0.49, 0.76, (28, 20)),
    ("rotation only", (110, 54), (110, 54), -0.30, 1.0, (26, 19)),
    ("scale only", (117, 61), (117, 61), 0.0, 1.32, (23, 15)),
)
for mode, dims in ((1, (16, 8)), (1, (32, 16)), (2, (32, 16))):
    for label, *scene in motion_cases:
        a, am = motion_scene(0, *scene)
        b, bm = motion_scene(1, *scene)
        texture(0, a); texture(1, b)
        deltas = []
        for flow_prog, resolve_prog in ((translation_motion, translation_resolve), (motion, resolve)):
            forward, backward = render_motion_flow(flow_prog, mode, dims)
            texture(2, forward); texture(3, backward)
            texture(4, np.zeros((1, 4, 4), np.uint8))
            errors = []
            for i in range(1, 16):
                expected, mask = motion_scene(i / 16, *scene)
                motion_area = am | bm | mask
                actual = render(resolve_prog, 256, 128, i / 16, mode=mode)
                errors.append(np.abs(actual.astype(int) - expected.astype(int))[motion_area, :3].mean())
            deltas.append(np.mean(errors))
        before, after = deltas
        assert after <= before + 0.2, (mode, dims, label, before, after)
        if label in ("rotation only", "scale only"):
            assert after < 0.85 * before, (mode, dims, label, before, after)
        print(f"PASS inferred motion {mode}/{dims[0]} {label}: RGB error {before:.2f} -> {after:.2f}")

vk_flow = (header.parent / "shaders/framegen_flow.comp").read_text()
for signature in ("void considerShape(", "vec4 estimate("):
    gs, ge = function_span(sources[0], signature)
    vs, ve = function_span(vk_flow, signature)
    assert sources[0][gs:ge] == vk_flow[vs:ve]
print("PASS rotation/scale estimator source parity between Vulkan and GLES")
for gles, vulkan in ((sources[1], "framegen.comp"), (sources[3], "framegen_compat.comp")):
    vk_resolve = (header.parent / "shaders" / vulkan).read_text()
    gs, ge = function_span(gles, "vec4 edgeFlow(")
    vs, ve = function_span(vk_resolve, "vec4 edgeFlow(")
    assert gles[gs:ge] == vk_resolve[vs:ve]
print("PASS edge-aware resolve source parity between Vulkan and GLES")

# Compare inferred flow against independently rendered intermediate frames.
# Full-frame PSNR/SSIM and silhouette disagreement are reported together so a
# large stationary background cannot conceal a missing moving object.
def image_metrics(actual, expected, background_color):
    rgb = actual[:, :, :3].astype(np.float64)
    truth = expected[:, :, :3].astype(np.float64)
    mse = np.mean((rgb - truth) ** 2)

    # SSIM over non-overlapping 8x8 luma windows.
    luma = rgb @ np.array([0.2126, 0.7152, 0.0722])
    reference = truth @ np.array([0.2126, 0.7152, 0.0722])
    x = luma.reshape(16, 8, 32, 8).transpose(0, 2, 1, 3)
    y = reference.reshape(16, 8, 32, 8).transpose(0, 2, 1, 3)
    mx, my = x.mean((2, 3)), y.mean((2, 3))
    vx, vy = ((x - mx[:, :, None, None]) ** 2).mean((2, 3)), ((y - my[:, :, None, None]) ** 2).mean((2, 3))
    covariance = ((x - mx[:, :, None, None]) * (y - my[:, :, None, None])).mean((2, 3))
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2
    ssim = np.mean(((2 * mx * my + c1) * (2 * covariance + c2)) /
                   ((mx ** 2 + my ** 2 + c1) * (vx + vy + c2)))

    foreground = np.max(np.abs(rgb - background_color), axis=2) > 35
    expected_foreground = np.max(np.abs(truth - background_color), axis=2) > 35
    boundary_error = np.count_nonzero(foreground ^ expected_foreground)
    return mse, ssim, boundary_error

def boxes(positions, colors, background_color=(8, 12, 18)):
    pixels = np.empty((128, 256, 4), np.uint8)
    pixels[:, :, :3] = background_color
    pixels[:, :, 3] = 255
    for (x, y), color in zip(positions, colors):
        left, top = int(round(x)), int(round(y))
        pixels[top:top + 28, left:left + 28, :3] = color
    return pixels

old_zero = "if(zero<0.004){"
legacy_motion = program(sources[0].replace(old_zero,
    "if(zero<0.004) return vec4(vec2(128.0/255.0),1.0,zero); if(false){", 1))
colors = ((240, 58, 35), (35, 215, 95))
paths = (
    ("straight", ((45, 35), (155, 77)), ((57, 35), (143, 77))),
    ("independent", ((45, 35), (155, 77)), ((57, 43), (143, 69))),
    ("crossing", ((85, 43), (125, 43)), ((97, 43), (113, 43))),
    ("reverse", ((57, 43), (143, 69)), ((45, 35), (155, 77))),
    ("accelerate", ((45, 35), (155, 77)), ((63, 47), (149, 73))),
    ("decelerate", ((63, 47), (149, 73)), ((69, 51), (147, 71))),
)
trajectory_rng = np.random.default_rng(47)
random_paths = []
positions = np.array(((45, 35), (155, 77)), dtype=int)
for pair in range(8):
    velocity = trajectory_rng.integers(-12, 13, size=(2, 2))
    following = positions + velocity
    random_paths.append((f"random-{pair}", tuple(map(tuple, positions)),
                         tuple(map(tuple, following))))
    positions = following
for label, start, end in (*paths, *random_paths):
    texture(0, boxes(start, colors))
    texture(1, boxes(end, colors))
    measurements = []
    for estimator, dimensions in ((legacy_motion, (32, 16)), (motion, (32, 16))):
        forward, backward = render_motion_flow(estimator, 1, dimensions)
        texture(2, forward)
        texture(3, backward)
        texture(4, np.zeros((1, 4, 4), np.uint8))
        frames = []
        for phase in (0.25, 0.5, 0.75):
            positions = tuple((ax + (bx - ax) * phase, ay + (by - ay) * phase)
                              for (ax, ay), (bx, by) in zip(start, end))
            actual = render(resolve, 256, 128, phase, mode=1)
            frames.append(image_metrics(actual, boxes(positions, colors), np.array((8, 12, 18))))
        measurements.append(np.mean(frames, axis=0))
    old, new = measurements
    old_psnr = 10 * np.log10(255 ** 2 / max(old[0], 1e-12))
    new_psnr = 10 * np.log10(255 ** 2 / max(new[0], 1e-12))
    print(f"QUALITY {label}: PSNR {old_psnr:.2f}->{new_psnr:.2f} dB, "
          f"SSIM {old[1]:.4f}->{new[1]:.4f}, boundary {old[2]:.1f}->{new[2]:.1f} pixels")
    assert new_psnr >= old_psnr - 0.1, (label, old, new)

for label, *scene in motion_cases:
    old, _ = motion_scene(0, *scene)
    new, _ = motion_scene(1, *scene)
    texture(0, old)
    texture(1, new)
    forward, backward = render_motion_flow(motion, 1, (32, 16))
    texture(2, forward)
    texture(3, backward)
    texture(4, np.zeros((1, 4, 4), np.uint8))
    scores = []
    for phase in (0.25, 0.5, 0.75):
        expected, _ = motion_scene(phase, *scene)
        actual = render(resolve, 256, 128, phase, mode=1)
        scores.append(image_metrics(actual, expected, np.array((11, 16, 22))))
    mse, ssim, boundary = np.mean(scores, axis=0)
    print(f"QUALITY {label}: PSNR {10 * np.log10(255 ** 2 / max(mse, 1e-12)):.2f} dB, "
          f"SSIM {ssim:.4f}, boundary {boundary:.1f} pixels")

camera_rng = np.random.default_rng(9)
camera_background = camera_rng.integers(25, 180, size=(128, 256, 3), dtype=np.uint8)
def camera_and_hud(t):
    pixels = np.empty((128, 256, 4), np.uint8)
    shift = int(round(t * 12))
    pixels[:, :, :3] = np.roll(camera_background, shift, axis=1)
    pixels[:, :, 3] = 255
    pixels[8:28, 12:70, :3] = (220, 40, 220)
    return pixels

texture(0, camera_and_hud(0))
texture(1, camera_and_hud(1))
forward, backward = render_motion_flow(motion, 1, (32, 16))
texture(2, forward)
texture(3, backward)
texture(4, np.zeros((1, 4, 4), np.uint8))
for phase in (0.25, 0.5, 0.75):
    expected = camera_and_hud(phase)
    actual = render(resolve, 256, 128, phase, mode=1)
    mse = np.mean((actual[:, :, :3].astype(float) - expected[:, :, :3].astype(float)) ** 2)
    hud_error = np.mean(np.abs(actual[10:26, 14:68, :3].astype(float) -
                               expected[10:26, 14:68, :3].astype(float)))
    print(f"QUALITY camera/HUD phase={phase:.2f}: PSNR "
          f"{10 * np.log10(255 ** 2 / max(mse, 1e-12)):.2f} dB, HUD error {hud_error:.2f}")
    assert hud_error < 1.0
