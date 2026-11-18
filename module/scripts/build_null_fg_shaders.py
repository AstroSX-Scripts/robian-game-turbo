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
parts = ['#pragma once', '#include <cstdint>', 'namespace rtx::nullfg {']
vk = '''#version 450
layout(local_size_x=8,local_size_y=8) in;
layout(set=0,binding=0) uniform sampler2D previousFrame;
layout(set=0,binding=1) uniform sampler2D currentFrame;
layout(rgba8,set=0,binding=2) uniform image2D forwardOutput;
layout(rgba8,set=0,binding=3) uniform image2D backwardOutput;
layout(set=0,binding=4) uniform sampler2D forwardFlow;
layout(set=0,binding=5) uniform sampler2D backwardFlow;
layout(rgba8,set=0,binding=6) uniform writeonly image2D generatedOutput;
layout(push_constant) uniform Params { vec2 extent; vec2 padding; } params;
#define nfExtent params.extent
vec4 nfFlow(vec2 p,bool reverse) { return reverse ? textureLod(backwardFlow,p,0.0) : textureLod(forwardFlow,p,0.0); }
'''
gl = '''#version 300 es
precision highp float;
precision highp int;
in vec2 uv;
out vec4 color;
uniform sampler2D previousFrame;
uniform sampler2D currentFrame;
uniform sampler2D forwardFlow;
uniform sampler2D backwardFlow;
uniform vec2 nfExtent;
uniform int reverseFlow;
vec4 nfFlow(vec2 p,bool reverse) { return reverse ? textureLod(backwardFlow,p,0.0) : textureLod(forwardFlow,p,0.0); }
'''
mains = {
    'motion': ('ivec2 cell=ivec2(gl_GlobalInvocationID.xy);ivec2 size=imageSize(forwardOutput);if(any(greaterThanEqual(cell,size)))return;vec2 p=(vec2(cell)+0.5)/vec2(size);imageStore(forwardOutput,cell,nfMotion(p,true));imageStore(backwardOutput,cell,nfMotion(p,false));',
               'color=nfMotion(uv,reverseFlow!=0);'),
    'resolve': ('ivec2 pixel=ivec2(gl_GlobalInvocationID.xy);if(any(greaterThanEqual(pixel,ivec2(nfExtent))))return;imageStore(generatedOutput,pixel,nfMiddle((vec2(pixel)+0.5)/nfExtent));',
                'color=nfMiddle(uv);'),
    'blend': ('ivec2 pixel=ivec2(gl_GlobalInvocationID.xy);if(any(greaterThanEqual(pixel,ivec2(nfExtent))))return;imageStore(generatedOutput,pixel,nfBlend((vec2(pixel)+0.5)/nfExtent));',
              'color=nfBlend(uv);')
}
with tempfile.TemporaryDirectory(prefix='null-fg-', dir=args.output.parent) as work:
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
        parts.append('inline constexpr char ' + name + 'Fragment[] = R"NFG(' + shader + ')NFG";')
parts.append('}')
args.output.write_text('\n'.join(parts) + '\n')
