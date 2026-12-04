#!/usr/bin/env python3
"""End-to-end frame-generation quality on linear and nonlinear motion.

Runs the production GLES shaders on a surfaceless Mesa EGL context in the
same pass order as Gles.cpp drawFrameGen(): coarse search, fine search,
three spatial-propagation passes, global/isolated metadata with ping-pong
history, then the resolve, with RGBA16F motion fields. No vectors are
supplied: motion is inferred from the rendered source frames only. Every
generated phase is compared with an independently rendered (4x supersampled)
image of the scene at that exact time.

Two measures per scene, over the region touched by moving objects:
  * motion PSNR;
  * gross errors: pixels outside the colour range of their 3x3 reference
    neighbourhood by more than 40/255. Sub-pixel edge placement and
    antialiasing are tolerated; torn, duplicated or misplaced parts are not.

Requires Python 3, NumPy, libEGL and libGLESv2 (Mesa llvmpipe is sufficient).
usage: framegen_motion_quality_test.py [scene ...]
"""
import ctypes as C, os, re, sys, math
from pathlib import Path
import numpy as np

os.environ.setdefault("EGL_PLATFORM", "surfaceless")
E = C.CDLL("libEGL.so.1")
G = C.CDLL("libGLESv2.so.2")
I, U, P, F = C.c_int, C.c_uint, C.c_void_p, C.c_float
def fn(lib, name, ret, *args):
    f = getattr(lib, name); f.restype, f.argtypes = ret, args; return f
def gl(name, ret, *args): return fn(G, "gl" + name, ret, *args)

W, H = 320, 180
display = fn(E, "eglGetDisplay", P, P)(None)
assert fn(E, "eglInitialize", U, P, P, P)(display, None, None)
assert fn(E, "eglBindAPI", U, U)(0x30A0)
config, count = P(), I()
attrs = (I * 13)(0x3033, 1, 0x3040, 0x40, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3038)
assert fn(E, "eglChooseConfig", U, P, C.POINTER(I), C.POINTER(P), I, C.POINTER(I))(display, attrs, C.byref(config), 1, C.byref(count))
surface = fn(E, "eglCreatePbufferSurface", P, P, P, C.POINTER(I))(display, config, (I * 5)(0x3057, 16, 0x3056, 16, 0x3038))
context = fn(E, "eglCreateContext", P, P, P, P, C.POINTER(I))(display, config, None, (I * 3)(0x3098, 3, 0x3038))
assert fn(E, "eglMakeCurrent", U, P, P, P, P)(display, surface, surface, context)

def shader(kind, source):
    h = gl("CreateShader", U, U)(kind)
    t = C.c_char_p(source.encode())
    gl("ShaderSource", None, U, I, C.POINTER(C.c_char_p), C.POINTER(I))(h, 1, C.byref(t), None)
    gl("CompileShader", None, U)(h)
    ok = I(); gl("GetShaderiv", None, U, U, C.POINTER(I))(h, 0x8B81, C.byref(ok))
    if not ok.value:
        log = C.create_string_buffer(8192)
        gl("GetShaderInfoLog", None, U, I, P, C.c_char_p)(h, 8192, None, log)
        raise RuntimeError(log.value.decode())
    return h
VERT = shader(0x8B31, "#version 300 es\nout vec2 uv;void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);uv=p;gl_Position=vec4(p*2.0-1.0,0,1);}")
def program(src):
    h = gl("CreateProgram", U)()
    gl("AttachShader", None, U, U)(h, VERT); gl("AttachShader", None, U, U)(h, shader(0x8B30, src))
    gl("LinkProgram", None, U)(h)
    ok = I(); gl("GetProgramiv", None, U, U, C.POINTER(I))(h, 0x8B82, C.byref(ok))
    if not ok.value:
        log = C.create_string_buffer(8192)
        gl("GetProgramInfoLog", None, U, I, P, C.c_char_p)(h, 8192, None, log)
        raise RuntimeError(log.value.decode())
    return h

header = (Path(__file__).resolve().parents[2] / "main/cpp/MotionBlur/FrameGenerationShaders.h").read_text()
srcs = dict(re.findall(r'inline constexpr char (\w+)\[\]\s*=\s*R"FG\((.*?)\)FG"', header, re.S))
def define(src, d): i = src.index("\n") + 1; return src[:i] + f"#define {d}\n" + src[i:]
PROPAGATION_PASSES = 3  # Gles.cpp frameGenPropagationPasses
P_MOTION = program(srcs["frameGenMotionFragment"])
P_RESOLVE = program(srcs["frameGenResolveFragment"])
P_MEASURE = program(define(srcs["frameGenIsolatedFragment"], "FG_MEASURE_PASS"))
P_RECOVER = program(define(srcs["frameGenIsolatedFragment"], "FG_RECOVERY_PASS"))
def tex(w, h, fmt="rgba8"):
    n = U(); gl("GenTextures", None, I, C.POINTER(U))(1, C.byref(n))
    gl("BindTexture", None, U, U)(0x0DE1, n)
    if fmt == "rgba8":
        gl("TexImage2D", None, U, I, I, I, I, I, U, U, P)(0x0DE1, 0, 0x8058, w, h, 0, 0x1908, 0x1401, None)
    else:
        gl("TexImage2D", None, U, I, I, I, I, I, U, U, P)(0x0DE1, 0, 0x881A, w, h, 0, 0x1908, 0x140B, None)
    p = gl("TexParameteri", None, U, U, I)
    for k, v in ((0x2801, 0x2601), (0x2800, 0x2601), (0x2802, 0x812F), (0x2803, 0x812F)): p(0x0DE1, k, v)
    return n.value
def upload(t, data):
    gl("BindTexture", None, U, U)(0x0DE1, t)
    gl("TexSubImage2D", None, U, I, I, I, I, I, U, U, P)(0x0DE1, 0, 0, 0, data.shape[1], data.shape[0], 0x1908, 0x1401, np.ascontiguousarray(data).ctypes.data)
fbo = U(); gl("GenFramebuffers", None, I, C.POINTER(U))(1, C.byref(fbo))
vao = U(); gl("GenVertexArrays", None, I, C.POINTER(U))(1, C.byref(vao)); gl("BindVertexArray", None, U)(vao)
def bind(unit, t):
    gl("ActiveTexture", None, U)(0x84C0 + unit); gl("BindTexture", None, U, U)(0x0DE1, t)
def target(t):
    gl("BindFramebuffer", None, U, U)(0x8D40, fbo)
    gl("FramebufferTexture2D", None, U, U, U, U, I)(0x8D40, 0x8CE0, 0x0DE1, t, 0)
loc = gl("GetUniformLocation", I, U, C.c_char_p)
def use(p, **u):
    gl("UseProgram", None, U)(p)
    for k, v in u.items():
        l = loc(p, k.encode())
        if l < 0: continue
        if isinstance(v, tuple): gl("Uniform2f", None, I, F, F)(l, *v)
        elif isinstance(v, float): gl("Uniform1f", None, I, F)(l, v)
        else: gl("Uniform1i", None, I, I)(l, v)
def draw(x, y, w, h):
    gl("Viewport", None, I, I, I, I)(x, y, w, h); gl("DrawArrays", None, U, I, I)(4, 0, 3)
def read(w, h):
    out = np.zeros((h, w, 4), np.uint8)
    gl("ReadPixels", None, I, I, I, I, U, U, P)(0, 0, w, h, 0x1908, 0x1401, out.ctypes.data)
    return out

SAMPLERS = dict(previousFrame=0, currentFrame=1)
class Pipeline:
    def __init__(s):
        s.fw, s.fh = (W + 7) // 8, (H + 7) // 8
        s.cw, s.ch = (W + 63) // 64, (H + 63) // 64
        s.ext = (float((W + 1) // 2), float((H + 1) // 2))
        s.frames = [tex(W, H), tex(W, H)]
        s.flow = [tex(s.fw, s.fh, "f16"), tex(s.fw, s.fh, "f16")]
        s.raw = [tex(s.fw, s.fh, "f16"), tex(s.fw, s.fh, "f16")]
        s.coarse = [tex(s.cw, s.ch, "f16"), tex(s.cw, s.ch, "f16")]
        s.glob = [tex(4, 1), tex(4, 1)]
        s.recovery = tex(4, 1)
        s.out = tex(W, H)
        s.write = 0; s.count = 0; s.temporal = False
        for t in s.flow + s.coarse + s.raw:
            target(t); gl("ClearColor", None, F, F, F, F)(128 / 255, 128 / 255, 0, 0); gl("Clear", None, U)(0x4000)
        for t in s.glob + [s.recovery]:
            target(t); gl("ClearColor", None, F, F, F, F)(0, 0, 0, 0); gl("Clear", None, U)(0x4000)
    def push(s, img):
        s.write = 1 - s.write
        upload(s.frames[s.write], img)
        s.count += 1
        if s.count >= 2: s.flowpass()
    def flowpass(s):
        bind(0, s.frames[1 - s.write]); bind(1, s.frames[s.write])
        use(P_MOTION, coarseSeed=2, fgTemporalValid=int(s.temporal), fgExtent=s.ext, **SAMPLERS)
        for stage in range(3):
            use(P_MOTION, fgFine=stage)
            vw, vh = (4, 1) if stage == 2 else ((s.fw, s.fh) if stage else (s.cw, s.ch))
            for i in range(1 if stage == 2 else 2):
                bind(2, s.coarse[i] if stage else s.flow[i])
                target(s.glob[s.write] if stage == 2 else (s.raw[i] if stage else s.coarse[i]))
                use(P_MOTION, fgReverse=i)
                draw(0, 0, vw, vh)
            if stage == 1:
                # Spatial propagation, ending in the published flow textures.
                use(P_MOTION, fgFine=3)
                for it in range(PROPAGATION_PASSES):
                    src_, dst_ = (s.raw, s.flow) if it % 2 == 0 else (s.flow, s.raw)
                    for i in range(2):
                        bind(2, src_[i]); target(dst_[i]); use(P_MOTION, fgReverse=i); draw(0, 0, s.fw, s.fh)
                use(P_MOTION, fgFine=stage)
        target(s.glob[s.write])
        bind(4, s.glob[1 - s.write])
        use(P_MEASURE, previousIsolated=4, fgTemporalValid=int(s.temporal), fgExtent=s.ext, **SAMPLERS)
        draw(1, 0, 3, 1)
        target(s.recovery)
        bind(3, s.glob[s.write])
        use(P_RECOVER, currentIsolated=3, previousIsolated=4, fgTemporalValid=int(s.temporal), fgExtent=s.ext, **SAMPLERS)
        draw(0, 0, 4, 1)
        s.glob[s.write], s.recovery = s.recovery, s.glob[s.write]
        s.temporal = True
    def resolve(s, phase):
        bind(0, s.frames[1 - s.write]); bind(1, s.frames[s.write])
        bind(2, s.flow[0]); bind(3, s.flow[1]); bind(4, s.glob[s.write])
        target(s.out)
        use(P_RESOLVE, forwardFlow=2, backwardFlow=3, globalFlow=4, fgExtent=s.ext, fgPhase=float(phase), **SAMPLERS)
        draw(0, 0, W, H)
        return read(W, H)

# ---------------------------------------------------------------- scenes
SS = 4
yy, xx = np.mgrid[:H * SS, :W * SS].astype(np.float32)
xx = (xx + 0.5) / SS; yy = (yy + 0.5) / SS
BG = np.array((14, 20, 28), np.float32)
rng0 = np.random.default_rng(3)
NOISE = rng0.random((H, W, 3)).astype(np.float32)

def bg_textured(ox, oy):
    X, Y = xx - ox, yy - oy
    r = 110 + 50 * np.sin(X / 7.0) * np.cos(Y / 9.0) + 30 * np.sin((X + 2 * Y) / 5.3)
    g = 100 + 45 * np.cos(X / 11.0 + 1) + 35 * np.sin(Y / 6.1)
    b = 90 + 40 * np.sin((X - Y) / 8.7)
    return np.stack([r, g, b], -1)

def obj_layer(cx, cy, ang, scale, shape, textured, color):
    X, Y = xx - cx, yy - cy
    c, s = math.cos(ang), math.sin(ang)
    u = (c * X + s * Y) / scale; v = (-s * X + c * Y) / scale
    if shape == "square": m = (np.abs(u) < 18) & (np.abs(v) < 18)
    elif shape == "rect": m = (np.abs(u) < 26) & (np.abs(v) < 12)
    elif shape == "arrow":  # asymmetric: body + head
        m = ((np.abs(v) < 7) & (u > -24) & (u < 6)) | ((u >= 6) & (u < 24) & (np.abs(v) < (24 - u) * 0.9))
    elif shape == "tri": m = (v > -14) & (v < 14 - 0) & (np.abs(u) < (14 - v) * 0.75)
    elif shape == "disc": m = u * u + v * v < 15 * 15
    elif shape == "small": m = (np.abs(u) < 11) & (np.abs(v) < 11)
    if textured:
        col = np.stack([color[0] + 35 * np.sin(u / 3.1) + 20 * np.cos(v / 2.3),
                        color[1] + 35 * np.cos((u + v) / 3.7),
                        color[2] + 30 * np.sin((u - v) / 4.1)], -1)
    else:
        col = np.broadcast_to(np.array(color, np.float32), X.shape + (3,))
    return m, col

def compose(t, scene):
    bg = scene["bg"](t)
    img = bg.copy() if bg is not None else np.broadcast_to(BG, xx.shape + (3,)).copy()
    mask_all = np.zeros(xx.shape, bool)
    for o in scene["objects"]:
        cx, cy, ang, sc = o["path"](t)
        m, col = obj_layer(cx, cy, ang, sc, o["shape"], o["tex"], o["color"])
        img[m] = col[m]; mask_all |= m
    img = img.reshape(H, SS, W, SS, 3).mean((1, 3))
    mask = mask_all.reshape(H, SS, W, SS).mean((1, 3)) > 0.5
    out = np.empty((H, W, 4), np.uint8); out[..., :3] = np.clip(np.rint(img), 0, 255); out[..., 3] = 255
    return out, mask

def flatbg(t): return None
def panbg(speed):
    f = lambda t: bg_textured(speed * t, 0.3 * speed * t)
    f.velocity = (speed, 0.3 * speed)
    return f

def circle(cx, cy, r, w, a0=0.0, heading=False, spin=0.0):
    def p(t):
        a = a0 + w * t
        ang = (a + math.pi / 2 if w > 0 else a - math.pi / 2) if heading else spin * t
        return cx + r * math.cos(a), cy + r * math.sin(a), ang, 1.0
    return p
def line(x0, y0, vx, vy, spin=0.0, a0=0.0, grow=0.0):
    return lambda t: (x0 + vx * t, y0 + vy * t, a0 + spin * t, 1.0 + grow * t)
def accel(x0, y0, v0, a, spin=0.0):
    return lambda t: (x0 + v0 * t + 0.5 * a * t * t, y0 + 4 * math.sin(t * 0.6), spin * t, 1.0)
def irregular(seed):
    r = np.random.default_rng(seed)
    n = 40
    vx = np.cumsum(r.normal(0, 3.0, n)) * 0.5; vy = np.cumsum(r.normal(0, 3.0, n)) * 0.5
    vx = np.clip(vx + 4, -9, 9); vy = np.clip(vy, -7, 7)
    w = np.clip(np.cumsum(r.normal(0, 0.08, n)), -0.25, 0.25)
    px = np.concatenate([[110], 110 + np.cumsum(vx)]); py = np.concatenate([[90], 90 + np.cumsum(vy)])
    pa = np.concatenate([[0], np.cumsum(w)])
    def p(t):
        k = int(min(math.floor(t), n - 1)); f = t - k
        # smooth (Catmull-Rom-ish via cosine blend) between keyframes
        s = f
        return (px[k] + (px[k + 1] - px[k]) * s, py[k] + (py[k + 1] - py[k]) * s, pa[k] + (pa[k + 1] - pa[k]) * s, 1.0)
    return p

def hud(base):
    def f(t):
        img = base(t)
        img[(yy >= 10) & (yy < 30) & (xx >= 12) & (xx < 90)] = (220, 40, 220)
        return img
    f.velocity = getattr(base, "velocity", (0.0, 0.0))
    return f

SCENES = {
    "linear-flat":      dict(bg=flatbg, objects=[dict(path=line(60, 90, 9, 2), shape="square", tex=False, color=(235, 120, 50))]),
    "linear-textured":  dict(bg=flatbg, objects=[dict(path=line(60, 90, 9, 2), shape="square", tex=True, color=(200, 130, 70))]),
    "curve-flat":       dict(bg=flatbg, objects=[dict(path=circle(160, 90, 55, 0.22), shape="square", tex=False, color=(235, 120, 50))]),
    "curve-heading":    dict(bg=flatbg, objects=[dict(path=circle(160, 90, 55, 0.22, heading=True), shape="arrow", tex=False, color=(80, 220, 120))]),
    "curve-heading-tex":dict(bg=flatbg, objects=[dict(path=circle(160, 90, 55, 0.22, heading=True), shape="rect", tex=True, color=(200, 130, 70))]),
    "rotate-flat":      dict(bg=flatbg, objects=[dict(path=line(160, 90, 0, 0, spin=0.2), shape="square", tex=False, color=(235, 120, 50))]),
    "rotate-tri":       dict(bg=flatbg, objects=[dict(path=line(160, 90, 0, 0, spin=0.25), shape="tri", tex=False, color=(90, 160, 240))]),
    "rotate-textured":  dict(bg=flatbg, objects=[dict(path=line(160, 90, 0, 0, spin=0.2), shape="rect", tex=True, color=(200, 130, 70))]),
    "spin-translate":   dict(bg=flatbg, objects=[dict(path=line(70, 80, 8, 1.5, spin=0.18), shape="rect", tex=True, color=(200, 130, 70))]),
    "spin-translate-flat": dict(bg=flatbg, objects=[dict(path=line(70, 80, 8, 1.5, spin=0.18), shape="arrow", tex=False, color=(80, 220, 120))]),
    "accelerate":       dict(bg=flatbg, objects=[dict(path=accel(40, 90, 2, 1.1, spin=0.05), shape="arrow", tex=False, color=(80, 220, 120))]),
    "irregular":        dict(bg=flatbg, objects=[dict(path=irregular(5), shape="arrow", tex=False, color=(240, 200, 60))]),
    "irregular-tex":    dict(bg=flatbg, objects=[dict(path=irregular(11), shape="rect", tex=True, color=(200, 130, 70))]),
    "two-objects":      dict(bg=flatbg, objects=[dict(path=circle(110, 90, 40, 0.25, heading=True), shape="arrow", tex=False, color=(80, 220, 120)),
                                                  dict(path=line(230, 60, -5, 3, spin=-0.2), shape="square", tex=False, color=(235, 120, 50))]),
    "pan-rotating-obj": dict(bg=panbg(4), objects=[dict(path=line(160, 90, 3, 0, spin=0.2), shape="rect", tex=False, color=(240, 240, 240))]),
    "pan-linear-obj":   dict(bg=panbg(4), objects=[dict(path=line(80, 90, 9, 0), shape="square", tex=False, color=(240, 240, 240))]),
    "many-flat":        dict(bg=flatbg, objects=[
        dict(path=line(40, 40, 6, 3), shape="square", tex=False, color=(240, 80, 80)),
        dict(path=line(90, 60, -4, 5), shape="small", tex=False, color=(110, 230, 120)),
        dict(path=line(150, 40, 3, -2), shape="tri", tex=False, color=(250, 195, 60)),
        dict(path=line(220, 60, -7, 2), shape="disc", tex=False, color=(255, 110, 180)),
        dict(path=line(250, 130, -5, -4), shape="small", tex=False, color=(190, 120, 250)),
        dict(path=line(60, 140, 8, -1), shape="disc", tex=False, color=(70, 140, 250)),
        dict(path=line(140, 120, 2, 6), shape="tri", tex=False, color=(90, 240, 200)),
        dict(path=line(200, 150, -3, -5), shape="square", tex=False, color=(250, 130, 50)),
        dict(path=line(110, 100, 7, 4), shape="small", tex=False, color=(130, 170, 250)),
    ]),
    "many-flat-fast":   dict(bg=flatbg, objects=[
        dict(path=line(-44, 4, 28, 12), shape="square", tex=False, color=(240, 80, 80)),
        dict(path=line(322, 18, -24, 14), shape="small", tex=False, color=(110, 230, 120)),
        dict(path=line(96, -18, 18, 16), shape="tri", tex=False, color=(250, 195, 60)),
        dict(path=line(350, 170, -30, -10), shape="disc", tex=False, color=(255, 110, 180)),
        dict(path=line(-36, 176, 32, -12), shape="disc", tex=False, color=(70, 140, 250)),
        dict(path=line(176, 222, -12, -24), shape="square", tex=False, color=(250, 130, 50)),
    ], frames=5),
    "pan-hud-rotating": dict(bg=hud(panbg(5)), objects=[dict(path=circle(180, 100, 30, 0.2, heading=True), shape="arrow", tex=False, color=(80, 220, 120))]),
}



def metrics(actual, expected, mask_region, fg_true):
    a = actual[..., :3].astype(np.float64); e = expected[..., :3].astype(np.float64)
    d = (a - e) ** 2
    mse_r = d[mask_region].mean() if mask_region.any() else 0.0
    mse_all = d.mean()
    # foreground classification: closer to expected-object color than background
    # A pixel is structurally wrong only if it lies outside the colour range
    # of its 3x3 expected neighbourhood by a wide margin (sub-pixel edge
    # placement and antialiasing are not visible distortions).
    lo = e.copy(); hi = e.copy()
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            r = np.roll(np.roll(e, dy, 0), dx, 1); lo = np.minimum(lo, r); hi = np.maximum(hi, r)
    bad = (np.maximum(lo - a, a - hi).max(-1) > 40)
    return mse_r, mse_all, int(bad.sum())

def psnr(m): return 10 * math.log10(255 ** 2 / max(m, 1e-9))

def run(name, phases=(0.25, 0.5, 0.75)):
    sc = SCENES[name]
    frames = sc.get("frames", 8)
    pl = Pipeline()
    res = []
    for k in range(frames):
        img, _ = compose(float(k), sc)
        pl.push(img)
        if k < 2: continue
        img0, m0 = compose(float(k - 1), sc)
        for t in phases:
            exp, mt = compose(k - 1 + t, sc)
            act = pl.resolve(t)
            region = m0 | mt | compose(float(k), sc)[1]
            # dilate region by 2 px
            r = region.copy()
            for dy in (-2, 0, 2):
                for dx in (-2, 0, 2): r |= np.roll(np.roll(region, dy, 0), dx, 1)
            res.append(metrics(act, exp, r, mt))
    r = np.array(res)
    return psnr(r[:, 0].mean()), psnr(r[:, 1].mean()), r[:, 2].mean(), r[:, 2].max()


# Measured with this implementation (PSNR dB, mean gross-error pixels per
# generated frame). Limits leave headroom for rasteriser differences; the
# values before the propagation estimator and trajectory resolve were, e.g.,
# curve-heading 18.75 dB / 38.8 px, spin-translate-flat 20.76 / 19.1,
# two-objects 21.90 / 30.9, irregular 19.96 / 9.2.
LIMITS = {
    "linear-flat":         (60.0, 0.5),
    "linear-textured":     (45.0, 0.5),
    "curve-flat":          (28.0, 1.0),
    "curve-heading":       (21.0, 8.0),
    "curve-heading-tex":   (24.5, 8.0),
    "rotate-flat":         (24.0, 2.0),
    "rotate-tri":          (20.0, 2.5),
    "rotate-textured":     (26.0, 1.5),
    "spin-translate":      (26.5, 1.5),
    "spin-translate-flat": (22.0, 2.5),
    "accelerate":          (25.5, 2.0),
    "irregular":           (18.0, 9.0),
    "irregular-tex":       (30.5, 1.0),
    "two-objects":         (21.5, 13.0),
    "pan-rotating-obj":    (21.0, 3.5),
    "pan-linear-obj":      (20.0, 26.0),
    "pan-hud-rotating":    (22.0, 21.0),
    "many-flat":           (21.0, 55.0),
    "many-flat-fast":      (17.0, 360.0),
}

def hud_error():
    """A static HUD over a moving camera must not be dragged by the motion."""
    sc = SCENES["pan-hud-rotating"]
    pl = Pipeline()
    worst = 0.0
    for k in range(6):
        pl.push(compose(float(k), sc)[0])
        if k < 2:
            continue
        for t in (0.25, 0.5, 0.75):
            act = pl.resolve(t)[12:28, 14:88, :3].astype(float)
            exp = compose(k - 1 + t, sc)[0][12:28, 14:88, :3].astype(float)
            worst = max(worst, np.abs(act - exp).mean())
    return worst

if __name__ == "__main__":
    names = sys.argv[1:] or list(SCENES)
    failures = []
    for n in names:
        p, _, bad, worst = run(n)
        low, most = LIMITS[n]
        ok = p >= low and bad <= most
        print(f"{'PASS' if ok else 'FAIL'} {n:20s} motion PSNR {p:6.2f} dB (>= {low}), "
              f"gross errors {bad:5.1f} px/frame (<= {most}), worst frame {worst:.0f}")
        if not ok:
            failures.append(n)
    if not sys.argv[1:] or "pan-hud-rotating" in names:
        e = hud_error()
        print(f"{'PASS' if e < 1.0 else 'FAIL'} static HUD over panning camera: mean error {e:.2f}")
        if e >= 1.0:
            failures.append("hud")
    assert not failures, failures
