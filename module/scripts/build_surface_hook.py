"""Compile the small Java callback and embed its DEX for InMemoryDexClassLoader."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--sdk', required=True, type=Path)
    parser.add_argument('--source', required=True, type=Path, nargs='+')
    parser.add_argument('--symbol', default='kSurfaceHookDex')
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    platforms = [p for p in (args.sdk / 'platforms').glob('android-*')
                 if re.fullmatch(r'android-\d+', p.name) and (p / 'android.jar').is_file()]
    tools = [p for p in (args.sdk / 'build-tools').iterdir()
             if re.fullmatch(r'\d+(\.\d+)*', p.name) and (p / 'lib/d8.jar').is_file()]
    if not platforms or not tools:
        raise RuntimeError('Install an SDK platform and Android build-tools with d8.jar')
    android_jar = max(platforms, key=lambda p: int(p.name.split('-')[1])) / 'android.jar'
    d8_jar = max(tools, key=lambda p: tuple(map(int, p.name.split('.')))) / 'lib/d8.jar'
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='surface-dex-', dir=args.output.parent) as work:
        classes = Path(work) / 'classes'
        dex = Path(work) / 'dex'
        classes.mkdir()
        dex.mkdir()
        subprocess.run(['javac', '--release', '8', '-classpath', str(android_jar),
                        '-d', str(classes), *map(str, args.source)], check=True)
        subprocess.run(['java', '-cp', str(d8_jar), 'com.android.tools.r8.D8',
                        '--min-api', '26', '--lib', str(android_jar), '--output', str(dex),
                        *map(str, classes.rglob('*.class'))], check=True)
        data = (dex / 'classes.dex').read_bytes()
    rows = [', '.join(f'0x{b:02x}' for b in data[i:i + 16]) for i in range(0, len(data), 16)]
    header = ('#pragma once\n#include <cstddef>\n'
              f'alignas(8) inline constexpr unsigned char {args.symbol}[] = {{\n    ' +
              ',\n    '.join(rows) + '\n};\n'
              f'inline constexpr size_t {args.symbol}Size = sizeof({args.symbol});\n')
    temporary = args.output.with_suffix('.tmp')
    temporary.write_text(header)
    temporary.replace(args.output)
    print(f'Embedded {args.symbol}: {len(data)} DEX bytes')


if __name__ == '__main__':
    main()
