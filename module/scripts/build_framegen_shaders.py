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
args.output.parent.mkdir(parents=True, exist_ok=True)
parts = ['#pragma once', '#include <cstdint>', 'namespace rtx::fg {']
with tempfile.TemporaryDirectory(prefix='framegen-', dir=args.output.parent) as work:
    for name in ['motion', 'interpolate']:
        output = Path(work) / (name + '.spv')
        subprocess.run([args.compiler, '-V', '--target-env', 'vulkan1.0', '-Os',
                        '-o', str(output), str(args.source / ('framegen_' + name + '.comp'))], check=True)
        data = output.read_bytes()
        words = struct.unpack('<' + 'I' * (len(data) // 4), data)
        parts.append('inline constexpr uint32_t ' + name + 'Shader[] = {')
        parts.extend(','.join(hex(w) for w in words[i:i+12]) + ',' for i in range(0, len(words), 12))
        parts.append('};')
parts.append('}')
args.output.write_text('\n'.join(parts) + '\n')
