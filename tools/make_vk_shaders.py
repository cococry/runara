#!/usr/bin/env python3
# Copyright (c) 2026 Luca Machiedo
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.

import json
import pathlib
import struct
import subprocess
import sys
import tempfile


def main():
    if len(sys.argv) != 7:
        raise SystemExit("usage: make_vk_shaders.py glslangValidator out.c dedicated.h ui.vert atlas.frag dedicated.frag")
    compiler, output, header, *sources = sys.argv[1:]
    names = ('vertex', 'atlas', 'dedicated')
    generated = ['#include "src/vulkan/shaders.h"\n']
    dedicated = pathlib.Path(sources[2]).read_text()
    private = ['#pragma once\n', 'static const char rn_vk_dedicated_glsl[] =\n']
    private.extend(json.dumps(line) + '\n' for line in dedicated.splitlines(keepends=True))
    private.append(';\n')
    with tempfile.TemporaryDirectory() as directory:
        variants = [(name, source, 16) for name, source in zip(names, sources)]
        variants += [('dedicated4', sources[2], 4), ('dedicated8', sources[2], 8)]
        variants.append(('single', sources[2], 1))
        for name, source, slots in variants:
            compiled = pathlib.Path(directory) / (name + '.spv')
            subprocess.run([compiler, '-V', f'-DRN_TEXTURE_SLOTS={slots}', '--target-env', 'vulkan1.0', '-o', str(compiled), source], check=True)
            data = compiled.read_bytes()
            if len(data) % 4:
                raise ValueError(f"{source} compiled to non-word-aligned SPIR-V")
            words = struct.unpack('<' + 'I' * (len(data) // 4), data)
            target = private if name == 'single' else generated
            prefix = 'static ' if name == 'single' else ''
            target.append(f'{prefix}const uint32_t rn_vk_{name}_spv[] = {{\n')
            for start in range(0, len(words), 8):
                target.append('  ' + ', '.join(f'0x{word:08x}u' for word in words[start:start + 8]) + ',\n')
            target.append('};\n')
            if name != 'single':
                target.append(f'const size_t rn_vk_{name}_spv_size = sizeof(rn_vk_{name}_spv);\n')
    pathlib.Path(output).write_text(''.join(generated))
    pathlib.Path(header).write_text(''.join(private))


if __name__ == '__main__':
    main()

