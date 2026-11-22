#!/usr/bin/env python3
"""Build and test a release tree. Missing required backends are errors."""
import argparse
import json
import re
from pathlib import Path
import shutil
import subprocess
import sys


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--build-dir', type=Path, default=Path('build-release'))
    parser.add_argument('--production', action='store_true')
    parser.add_argument('--require-gpu', action='store_true')
    parser.add_argument('--require-rust', action='store_true')
    parser.add_argument('--jobs', type=int, default=2)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    build = args.build_dir.resolve()
    result = {'version': '1.0.0', 'spec_revision': 9, 'commands': [], 'skipped': []}

    def run(command: list[str], capture: bool = False) -> str:
        print('+', ' '.join(command), flush=True)
        completed = subprocess.run(command, cwd=root, check=False, text=True, capture_output=capture)
        if capture:
            print(completed.stdout, end="")
            print(completed.stderr, end="", file=sys.stderr)
        result['commands'].append({'argv': command, 'returncode': completed.returncode})
        if completed.returncode:
            raise RuntimeError(f'command failed with exit {completed.returncode}')
        return completed.stdout if capture else ''

    try:
        if args.jobs < 1:
            raise ValueError('--jobs must be positive')
        run(['cmake', '-S', str(root), '-B', str(build), '-DCMAKE_BUILD_TYPE=Release',
             f'-DTENQ_REQUIRE_GPU={"ON" if args.require_gpu else "OFF"}',
             f'-DTENQ_TEST_PRODUCTION={"ON" if args.production else "OFF"}'])
        run(['cmake', '--build', str(build), '--config', 'Release', '--parallel', str(args.jobs)])
        run(['ctest', '--test-dir', str(build), '-C', 'Release', '--output-on-failure', '-j', '1'])
        binary_dir = build/'Release' if (build/'Release').is_dir() else build
        ext = '.exe' if sys.platform == 'win32' else ''
        if shutil.which('cargo'):
            run(['cargo', 'test', '--locked', '--release', '--manifest-path', str(root/'rust/Cargo.toml')])
            profiles = ('test', 'bench', 'prod2g') if args.production else ('test', 'bench')
            for profile in profiles:
                native = run([str(binary_dir/('tenq_cli'+ext)), 'digest', '--profile', profile, '--count', '512'], True)
                rust = run(['cargo', 'run', '--locked', '--release', '--manifest-path',
                            str(root/'rust/Cargo.toml'), '--', profile, '512'], True)
                pattern = rf'^digest profile={profile} count=512 revision=9 value=([0-9a-f]{{16}})$'
                n = re.search(pattern, native, re.MULTILINE)
                r = re.search(pattern, rust, re.MULTILINE)
                if not n or not r or n.group(1) != r.group(1):
                    raise RuntimeError(f'Rust/native digest mismatch or missing output: {profile}')
                result.setdefault('rust_digests', {})[profile] = n.group(1)
        elif args.require_rust:
            raise RuntimeError('required Rust toolchain is missing')
        else:
            result['skipped'].append('Rust toolchain unavailable')
        if args.require_gpu:
            binary_dir = build/'Release' if (build/'Release').is_dir() else build
            ext = '.exe' if sys.platform == 'win32' else ''
            for profile in ('test', 'bench', 'prod2g'):
                checks = '64' if profile == 'prod2g' else '512'
                run([str(binary_dir/('tenq_cuda'+ext)), profile, checks, '65536'])
                run([str(binary_dir/('tenq_opencl'+ext)), '--profile', profile, '--checks', checks, '--count', '65536'])
        result['status'] = 'passed'
        return_code = 0
    except (OSError, RuntimeError, ValueError) as error:
        result['status'] = 'failed'
        result['error'] = str(error)
        print(error, file=sys.stderr)
        return_code = 1
    build.mkdir(parents=True, exist_ok=True)
    (build/'release-check.json').write_text(json.dumps(result, indent=2)+'\n', encoding='utf-8')
    return return_code


if __name__ == '__main__':
    sys.exit(main())
