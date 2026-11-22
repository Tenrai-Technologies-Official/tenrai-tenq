#!/usr/bin/env python3
"""Compare FNV-1a work-value digests across compilers and backends."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

DIGEST = re.compile(r'^digest .* value=([0-9a-f]{16})$', re.MULTILINE)
CXX_CONFIGS = (('O0', ['-O0']), ('O2', ['-O2']), ('O3', ['-O3']), ('Ofast', ['-Ofast']),
               ('O3_native', ['-O3', '-march=native']))
NO_DEVICE = 77


def digest_of(text: str, label: str) -> str:
    match = DIGEST.search(text)
    if not match:
        raise RuntimeError(f'{label}: no digest line in output')
    return match.group(1)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('count', type=int, nargs='?', default=256)
    parser.add_argument('profiles', nargs='*', default=['test', 'bench'])
    parser.add_argument('--build-dir', type=Path, default=None,
                        help='directory holding tenq_cuda and tenq_opencl')
    parser.add_argument('--require-rust', action='store_true')
    parser.add_argument('--require-gpu', action='store_true')
    args = parser.parse_args()
    if not 1 <= args.count <= 1000000 or any(p not in ('test', 'bench', 'prod2g')
                                             for p in args.profiles):
        parser.error('invalid count or profile')

    root = Path(__file__).resolve().parents[1]
    out = root/'build-determinism'
    out.mkdir(exist_ok=True)
    suffix = '.exe' if sys.platform == 'win32' else ''
    rows = []
    skipped = []

    def record(name, digests):
        rows.append((name, digests))
        print('  %-18s%s' % (name, ''.join(' ' + digests[p] for p in args.profiles)), flush=True)

    def run(argv, label):
        completed = subprocess.run(argv, cwd=root, text=True, capture_output=True)
        (out/f'{label}.log').write_text(completed.stdout + completed.stderr)
        if completed.returncode:
            raise RuntimeError(f'{label}: exit {completed.returncode}')
        return completed.stdout

    print(f'TenQ determinism matrix - {args.count} nonces per profile')
    print()
    print('  %-18s%s' % ('backend', ''.join(' %-16s' % p for p in args.profiles)))

    # Native C++ at several optimisation levels.
    for compiler in ('g++', 'clang++'):
        if not shutil.which(compiler):
            skipped.append(f'{compiler}: not installed')
            continue
        for level, flags in CXX_CONFIGS:
            name = compiler.replace('+', 'p') + '_' + level
            exe = out/(name + suffix)
            build = subprocess.run([compiler, '-std=c++17', '-pthread', *flags,
                                    '-I' + str(root/'include'), str(root/'src/tenq.cpp'),
                                    str(root/'tools/tenq_cli.cpp'), '-o', str(exe)],
                                   text=True, capture_output=True)
            if build.returncode:
                (out/f'{name}.build.log').write_text(build.stdout + build.stderr)
                skipped.append(f'{name}: build failed, see build-determinism/{name}.build.log')
                continue
            record(name, {p: digest_of(run([str(exe), 'digest', '--profile', p,
                                            '--count', str(args.count)], f'{name}_{p}'),
                                       f'{name}/{p}') for p in args.profiles})

    # Use the CMake build for MSVC.
    candidates = [args.build_dir] if args.build_dir else [root/'build/Release', root/'build',
                                                          root/'build-release/Release',
                                                          root/'build-release']
    prebuilt = next((d/('tenq_cli' + suffix) for d in candidates
                     if (d/('tenq_cli' + suffix)).exists()), None)
    if prebuilt is not None:
        record('prebuilt_cli', {p: digest_of(run([str(prebuilt), 'digest', '--profile', p,
                                                  '--count', str(args.count)],
                                                 f'prebuilt_cli_{p}'), f'prebuilt_cli/{p}')
                                for p in args.profiles})
    else:
        skipped.append('prebuilt_cli: no CMake build found')

    if shutil.which('cargo'):
        subprocess.run(['cargo', 'build', '--release', '--quiet',
                        '--manifest-path', str(root/'rust/Cargo.toml')], cwd=root, check=True)
        target = Path(os.environ.get('CARGO_TARGET_DIR') or root/'rust/target')
        binary = target/'release'/('tenq-rust' + suffix)
        if not binary.exists():
            raise RuntimeError(f'rust: {binary} not found after a successful build')
        record('rust', {p: digest_of(run([str(binary), p, str(args.count)], f'rust_{p}'),
                                     f'rust/{p}') for p in args.profiles})
    elif args.require_rust:
        raise RuntimeError('rust: cargo not installed and --require-rust was given')
    else:
        skipped.append('rust: cargo not installed')

    for tool, arguments in (('tenq_cuda', lambda p: [p, str(args.count), '4096']),
                            ('tenq_opencl', lambda p: ['--profile', p, '--checks', str(args.count), '--count', '4096'])):
        binary = next((d/(tool + suffix) for d in candidates if (d/(tool + suffix)).exists()), None)
        if binary is None:
            message = f'{tool}: not built in ' + ', '.join(str(d) for d in candidates)
            if args.require_gpu:
                raise RuntimeError(message)
            skipped.append(message)
            continue
        digests = {}
        for profile in args.profiles:
            completed = subprocess.run([str(binary), *arguments(profile)], cwd=root, text=True,
                                       capture_output=True)
            (out/f'{tool}_{profile}.log').write_text(completed.stdout + completed.stderr)
            if completed.returncode == NO_DEVICE:
                break
            if completed.returncode:
                raise RuntimeError(f'{tool}/{profile}: exit {completed.returncode}')
            digests[profile] = digest_of(completed.stdout, f'{tool}/{profile}')
        if len(digests) != len(args.profiles):
            message = f'{tool}: no device'
            if args.require_gpu:
                raise RuntimeError(message)
            skipped.append(message)
            continue
        record(tool, digests)

    if len(rows) < 2:
        raise RuntimeError('at least two backends are required for a comparison')

    print()
    print('  %-18s%s' % ('profile', 'distinct digests'))
    disagreement = False
    for profile in args.profiles:
        values = sorted({digests[profile] for _, digests in rows})
        if len(values) == 1:
            print('  %-18s1  (all agree: %s)' % (profile, values[0]))
            continue
        disagreement = True
        print('  %-18s%d  DISAGREEMENT:' % (profile, len(values)))
        for value in values:
            names = ', '.join(name for name, digests in rows if digests[profile] == value)
            print(f'      {value}  {names}')

    for note in skipped:
        print(f'  skipped: {note}')
    print()
    if disagreement:
        raise RuntimeError('backends disagree')
    print(f'PASS: {len(rows)} backends agree on {len(args.profiles)} profiles')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print(error, file=sys.stderr)
        sys.exit(1)
