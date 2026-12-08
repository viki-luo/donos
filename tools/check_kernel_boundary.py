#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check compiler-resolved dependencies, not runtime isolation."""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
TYPES = re.compile(r'\b(process_t|thread_t|address_space_t|endpoint_t|scheduler_t|syscall_t|process_id_t)\b')


def check(base):
    if not base.is_dir() or not (base / 'base.c').is_file():
        raise ValueError(f'missing base sources: {base}')
    sources = sorted(p for p in base.rglob('*') if p.suffix in ('.c', '.h'))
    if not sources:
        raise ValueError('no sources to inspect')
    forbidden = set()
    with tempfile.TemporaryDirectory(prefix='boundary-', dir=ROOT / 'build') as temp:
        for index, src in enumerate(sources):
            dep = Path(temp) / f'{index}.d'
            error = Path(temp) / f'{index}.err'
            command = [os.environ.get('HOST_CC', 'clang'), '--target=x86_64-unknown-none-elf',
                       '-ffreestanding', '-std=gnu11', '-x', 'c', '-MM', '-MF', str(dep),
                       '-MT', 'boundary', '-I' + str(base / 'include'),
                       '-I' + str(base.parent), '-I' + str(ROOT),
                       '-I' + str(ROOT / 'brain/include'), '-I' + str(ROOT / 'monitor/include'),
                       '-I' + str(ROOT / 'drivers/include'), '-I' + str(ROOT / 'arch/x86_64/include'),
                       str(src)]
            # Files rather than captured pipes also work in confined Windows hosts.
            with error.open('w') as stream:
                result = subprocess.run(command, stdout=stream, stderr=stream, check=False)
            if result.returncode or not dep.exists():
                raise ValueError(f'dependency analysis failed for {src}: {error.read_text()}')
            text = dep.read_text().replace('\\\n', ' ')
            if not text.startswith('boundary:'):
                raise ValueError(f'unrecognized dependency output: {dep}')
            paths = shlex.split(text[len('boundary:'):])
            if not paths:
                raise ValueError(f'empty dependencies for {src}')
            for name in paths:
                path = Path(name).resolve()
                if 'kernel' in (part.lower() for part in path.parts):
                    forbidden.add(f'{src}: kernel dependency {path}')
            if TYPES.search(src.read_text(encoding='utf-8')):
                forbidden.add(f'{src}: process/IPC type in object/base layer')
    if re.search(r'\bsys_[A-Za-z0-9_]+', (base / 'base.c').read_text(encoding='utf-8')):
        forbidden.add('base.c: syscall surface')
    if forbidden:
        raise ValueError('\n'.join(sorted(forbidden)))
    print(f'  ok   compiler dependencies checked for {len(sources)} base/object sources')
    print('  note static dependency check only; no runtime isolation claim')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', nargs='?', default=str(ROOT / 'base'))
    args = parser.parse_args()
    (ROOT / 'build').mkdir(exist_ok=True)
    try:
        check(Path(args.base).resolve())
    except (OSError, ValueError) as error:
        parser.exit(1, str(error) + '\n')
