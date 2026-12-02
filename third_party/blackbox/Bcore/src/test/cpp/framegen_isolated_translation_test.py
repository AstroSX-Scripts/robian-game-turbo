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

def render(p, width, height, phase=0, temporal=0):
    gl("UseProgram", None, U)(p)
    location = gl("GetUniformLocation", I, U, C.c_char_p)
    ui = gl("Uniform1i", None, I, I)
    for key, unit in ((b"previousFrame", 0), (b"currentFrame", 1), (b"coarseSeed", 2),
                      (b"forwardFlow", 2), (b"backwardFlow", 3), (b"globalFlow", 4),
                      (b"fgFine", 2), (b"fgMode", 1), (b"fgReverse", 0),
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
texture(4, np.zeros((1, 2, 4), np.uint8))
for dx, dy in ((-96, 0), (96, 0), (24, 16), (-24, -16)):
    x, y = (106 if dx < 0 else 30), (55 if dy < 0 else 30)
    texture(0, frame(x, y))
    texture(1, frame(x+dx, y+dy))
    metadata = render(isolated, 2, 1)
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
assert not np.any(render(isolated, 2, 1)[0, 1])
print("PASS changing silhouette rejected")
# A foreground remains rigid even when only part of it is visible.
for x, y, dx, dy in ((8, 40, -16, 0), (-8, 40, 16, 0),
                      (208, 40, 16, 0), (224, 40, -16, 0),
                      (80, 8, 0, -16), (80, -8, 0, 16),
                      (80, 80, 0, 16), (80, 96, 0, -16),
                      (8, 8, -16, -16), (-8, -8, 16, 16)):
    texture(0, frame(x, y))
    texture(1, frame(x+dx, y+dy))
    metadata = render(isolated, 2, 1)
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
assert not np.any(render(isolated, 2, 1)[0, 1])
print("PASS discontinuous jump rejected")

# The first visible frame is already inside the screen. Reuse a known
# positive 48-pixel displacement from an earlier, valid pair.
texture(0, frame(40, 40))
texture(1, frame(88, 40))
prior = render(isolated, 2, 1)
assert np.any(prior[0, 1])
texture(4, prior)
texture(0, frame(-40, 40))
texture(1, frame(8, 40))
metadata = render(isolated, 2, 1, temporal=1)
assert metadata[0, 1, 0] >= 128, "expected temporal entry flag"
texture(4, metadata)
for i in range(1, 8):
    pixels = render(resolve, 256, 128, i / 8)
    expected = frame(-40+48*i//8, 40)
    assert np.abs(pixels.astype(int)-expected.astype(int)).max() <= 2, i
print("PASS temporal entry from empty endpoint")
