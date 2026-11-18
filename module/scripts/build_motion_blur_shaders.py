import argparse
from pathlib import Path
import struct
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--compiler', required=True)
parser.add_argument('--source', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
common = args.source.read_text()
args.output.parent.mkdir(parents=True, exist_ok=True)
parts = ['#pragma once', '#include <cstdint>', 'namespace rtx::blur {']
vk = '''#version 450
layout(local_size_x=8,local_size_y=8) in;
layout(set=0,binding=0) uniform sampler2D previousFrame;
layout(set=0,binding=1) uniform sampler2D currentFrame;
layout(rgba8,set=0,binding=2) uniform writeonly image2D flowOutput;
layout(set=0,binding=3) uniform sampler2D flowFrame;
layout(rgba8,set=0,binding=4) uniform writeonly image2D blurOutput;
layout(push_constant) uniform Params { vec2 extent; float strength; float debug; } params;
#define mbExtent params.extent
#define mbStrength params.strength
#define mbDebug params.debug
'''
gl = '''#version 300 es
precision highp float;
precision highp int;
in vec2 uv;
out vec4 color;
uniform sampler2D previousFrame;
uniform sampler2D currentFrame;
uniform sampler2D flowFrame;
uniform vec2 mbExtent;
uniform float mbStrength;
uniform float mbDebug;
'''
mains = {
    'motion': ('ivec2 p=ivec2(gl_GlobalInvocationID.xy);ivec2 size=imageSize(flowOutput);if(any(greaterThanEqual(p,size)))return;imageStore(flowOutput,p,mbMotion((vec2(p)+0.5)/vec2(size)));', 'color=mbMotion(uv);'),
    'resolve': ('ivec2 p=ivec2(gl_GlobalInvocationID.xy);if(any(greaterThanEqual(p,ivec2(mbExtent))))return;imageStore(blurOutput,p,mbResolve((vec2(p)+0.5)/mbExtent));', 'color=mbResolve(uv);')
}
with tempfile.TemporaryDirectory(prefix='motion-blur-', dir=args.output.parent) as work:
    for name, (compute, fragment) in mains.items():
        source = Path(work) / (name + '.comp')
        source.write_text(vk + common + '\nvoid main(){' + compute + '}\n')
        output = Path(work) / (name + '.spv')
        subprocess.run([args.compiler, '-V', '--target-env', 'vulkan1.0', '-Os', '-o', str(output), str(source)], check=True)
        data = output.read_bytes()
        words = struct.unpack('<' + 'I' * (len(data) // 4), data)
        parts.append('inline constexpr uint32_t ' + name + 'Shader[] = {')
        parts.extend(','.join(hex(w) for w in words[i:i+12]) + ',' for i in range(0, len(words), 12))
        parts.append('};')
        shader = gl + common + '\nvoid main(){' + fragment + '}\n'
        fragment_path = Path(work) / (name + '.frag')
        fragment_path.write_text(shader)
        subprocess.run([args.compiler, '-S', 'frag', str(fragment_path)], check=True)
        parts.append('inline constexpr char ' + name + 'Fragment[] = R"MB(' + shader + ')MB";')
parts.append('}')
args.output.write_text('\n'.join(parts) + '\n')
