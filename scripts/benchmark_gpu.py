#!/usr/bin/env python3
"""Time the CUDA and OpenCL tools and record the device state while each runs.

A GPU number without the device state that produced it is not reproducible, so
every sample carries the SM clock, power draw and the number of foreign compute
contexts observed while it ran. Both tools verify against the CPU before timing;
a sample whose run did not report bit-exact agreement is rejected.
"""
import argparse
import io
import json
from pathlib import Path
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

BENCH = re.compile(r'^  full hash: ([\d.]+) kH/s over (\d+) attempts$', re.MULTILINE)
EXACT = re.compile(r'^bit-exact$', re.MULTILINE)
STATIC_FIELDS = ('name', 'driver_version', 'compute_cap', 'memory.total', 'power.limit',
                 'clocks.max.sm', 'clocks.max.memory')
SAMPLE_FIELDS = ('clocks.sm', 'clocks.mem', 'utilization.gpu', 'power.draw', 'temperature.gpu',
                 'memory.used')


def smi(fields):
    if not shutil.which('nvidia-smi'):
        return None
    query = subprocess.run(['nvidia-smi', '--query-gpu=' + ','.join(fields),
                            '--format=csv,noheader,nounits'], text=True, capture_output=True)
    if query.returncode:
        return None
    return dict(zip(fields, [v.strip() for v in query.stdout.splitlines()[0].split(',')]))


def observe(argv, cwd, interval=0.1):
    """Run a command and poll the device while it runs.

    Sampling after the process exits would record the idle clock and idle power,
    which says nothing about the state the timed kernel actually ran under.
    """
    # Files rather than pipes: nothing reads the pipes until the process exits, and
    # a child that fills the pipe buffer would deadlock waiting for a reader.
    with tempfile.TemporaryFile('w+') as out, tempfile.TemporaryFile('w+') as err:
        process = subprocess.Popen(argv, cwd=cwd, text=True, stdout=out, stderr=err)
        states = []
        while process.poll() is None:
            state = smi(SAMPLE_FIELDS)
            if state:
                states.append(state)
            time.sleep(interval)
        out.seek(0)
        err.seek(0)
        return process.returncode, out.read(), err.read(), states


def summarise(states):
    """Peak and median of the numeric fields observed during one run."""
    summary = {}
    for field in SAMPLE_FIELDS:
        values = [float(s[field]) for s in states if s.get(field) not in (None, '', '[N/A]')]
        if values:
            summary[field] = {'median': round(statistics.median(values), 2),
                              'max': round(max(values), 2)}
    summary['device_samples'] = len(states)
    return summary


def foreign_contexts():
    if not shutil.which('nvidia-smi'):
        return None
    query = subprocess.run(['nvidia-smi', '--query-compute-apps=pid', '--format=csv,noheader'],
                           text=True, capture_output=True)
    if query.returncode:
        return None
    return len([line for line in query.stdout.splitlines() if line.strip()])


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--build-dir', type=Path, default=None)
    parser.add_argument('--profiles', nargs='+', default=['bench', 'prod2g'])
    parser.add_argument('--batches', type=int, nargs='+', default=[65536, 262144])
    parser.add_argument('--repeats', type=int, default=5)
    parser.add_argument('--output', type=Path, default=Path('benchmark_gpu.json'))
    args = parser.parse_args()
    if args.repeats < 1 or any(b < 1 for b in args.batches):
        parser.error('repeats and batches must be positive')

    root = Path(__file__).resolve().parents[1]
    suffix = '.exe' if sys.platform == 'win32' else ''
    candidates = [args.build_dir] if args.build_dir else [root/'build/Release', root/'build',
                                                          root/'build-release/Release',
                                                          root/'build-release']
    report = {'device': smi(STATIC_FIELDS), 'samples': []}
    print(json.dumps(report['device'], indent=2))

    for tool, arguments in (('tenq_cuda', lambda p, n: [p, '32', str(n)]),
                            ('tenq_opencl', lambda p, n: ['--profile', p, '--checks', '32', '--count', str(n)])):
        binary = next((d/(tool + suffix) for d in candidates if (d/(tool + suffix)).exists()), None)
        if binary is None:
            print(f'skipped: {tool} not built')
            continue
        for profile in args.profiles:
            for batch in args.batches:
                rates, micros, states = [], [], []
                for _ in range(args.repeats):
                    code, stdout, stderr, observed = observe([str(binary),
                                                              *arguments(profile, batch)], root)
                    if code == 77:
                        print(f'skipped: {tool} reports no device')
                        break
                    if code:
                        raise RuntimeError(f'{tool}/{profile}/{batch}: exit {code}\n{stderr}')
                    if not EXACT.search(stdout):
                        raise RuntimeError(f'{tool}/{profile}/{batch}: device did not match the CPU')
                    match = BENCH.search(stdout)
                    if not match:
                        raise RuntimeError(f'{tool}/{profile}/{batch}: no BENCH line')
                    rates.append(float(match.group(1)) * 1000.0)
                    micros.append(1e6 / rates[-1])
                    summary = summarise(observed)
                    summary['foreign_compute_contexts'] = foreign_contexts()
                    states.append(summary)
                if not rates:
                    continue
                sample = {'backend': tool, 'profile': profile, 'batch': batch,
                          'repeats': len(rates),
                          'median_hashes_per_s': round(statistics.median(rates), 1),
                          'min_hashes_per_s': round(min(rates), 1),
                          'max_hashes_per_s': round(max(rates), 1),
                          'median_us_per_hash': round(statistics.median(micros), 2),
                          'device_state': states}
                report['samples'].append(sample)
                print('%-12s %-7s batch=%-6d median=%10.1f H/s  range=[%.1f, %.1f]  %.2f us/hash'
                      % (tool, profile, batch, sample['median_hashes_per_s'],
                         sample['min_hashes_per_s'], sample['max_hashes_per_s'],
                         sample['median_us_per_hash']), flush=True)

    if not report['samples']:
        raise RuntimeError('no samples were collected')
    path = root/args.output
    # newline='' keeps the bytes identical on every platform; the release manifest
    # hashes this file, and a CRLF copy would not match a fresh checkout.
    with io.open(path, 'w', encoding='utf-8', newline='') as handle:
        handle.write(json.dumps(report, indent=2) + '\n')
    print(f'wrote {path}')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print(error, file=sys.stderr)
        sys.exit(1)
