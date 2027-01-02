#!/usr/bin/env python3
"""CPU cost of the audio callback, measured with LIGHTHOST_STATS against a dummy JACK server.

  bench.py run [options]            one configuration
  bench.py ab APP_A APP_B [options] the standard set of configurations on two builds, run alternately
                                    (A B A B ...), so that drift of the machine does not decide the result

Numbers are per audio callback, in microseconds ("avg" is the mean over the steady-state seconds).
Read them as relative: the noise between two runs is about +-10 %, a virtualised or non-realtime kernel
adds random spikes to "max" and to JACK xruns, and the test plugins are synthetic (Null = pass-through,
Test Tone = a sine per sample). Compare builds on the same machine, alternately, never across machines.
"""
import argparse
import statistics
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'harness'))
from lhtest import App, JackServer, plugin_list, write_settings  # noqa: E402

# name, inputs, chains, plugins per chain, plugin, mode, rate, buffer
STANDARD = [
    ('routing only, 8 inputs      48k/256', 8, 8, 0,  'Null Mono',   'split',  48000, 256),
    ('8 x 10 Null Mono            48k/256', 8, 8, 10, 'Null Mono',   'split',  48000, 256),
    ('2 x 10 Null Mono            48k/64',  2, 2, 10, 'Null Mono',   'split',  48000, 64),
    ('4 stereo x 10 Null Stereo   48k/128', 8, 4, 10, 'Null Stereo', 'stereo', 48000, 128),
    ('8 x 10 Test Tone (load)     48k/256', 8, 8, 10, 'Test Tone',   'split',  48000, 256),
]


def run_once(app, inputs, chains, plugins, plugin, mode, rate, buffer, seconds, detailed):
    """Returns the measured steady-state numbers of one run."""
    home = tempfile.mkdtemp(prefix='lhbench')
    server = JackServer(inputs, 2, rate, buffer).start()
    try:
        write_settings(home, mode=mode, chains={c: [plugin] * plugins for c in range(chains)} if plugins else {},
                       routes=[dict(src_l=-2, src_r=-2)])   # "Mix": every input is used, so no chain is skipped
        with App(home, stats=2 if detailed else 1, binary=app) as running:
            time.sleep(seconds + 3)
            stats = running.stats_lines()
    finally:
        server.stop()

    steady = stats[3:] or stats
    if not steady:
        raise RuntimeError('no STATS lines were printed')
    return dict(avg=statistics.mean(s['avg'] for s in steady), max=max(s['max'] for s in steady),
                cpu=statistics.mean(s['cpu'] for s in steady), overloads=int(sum(s['overloads'] for s in steady)),
                xruns=int(steady[-1]['xruns']), lock_misses=int(sum(s.get('lock_misses', 0) for s in steady)),   # older builds do not print it
                n=len(steady))


def fmt(r):
    return (f"avg {r['avg']:8.2f} us  max {r['max']:8.1f} us  cpu {r['cpu']:6.2f} %  "
            f"overloads {r['overloads']}  xruns {r['xruns']}  lock_misses {r['lock_misses']}")


def cmd_run(a):
    plugin_list()
    r = run_once(a.app, a.inputs, a.chains, a.plugins, a.plugin, a.mode, a.rate, a.buffer, a.seconds, a.detailed)
    print(fmt(r))


def cmd_ab(a):
    plugin_list()
    results = {}                                   # (config name, 'A'|'B') -> list of runs
    for rnd in range(a.rounds):
        for label, binary in (('A', a.app_a), ('B', a.app_b)):
            for name, *cfg in STANDARD:
                for _ in range(a.repeats):
                    r = run_once(binary, *cfg, a.seconds, False)
                    results.setdefault((name, label), []).append(r)
                    print(f'round {rnd + 1} {label} {name}: {fmt(r)}', flush=True)

    print(f"\n{'configuration':38s} {'A avg us':>9s} {'B avg us':>9s} {'B vs A':>8s}   spread A / B (min-max)   xruns A/B")
    for name, *_ in STANDARD:
        ra, rb = results[(name, 'A')], results[(name, 'B')]
        ma, mb = statistics.mean(r['avg'] for r in ra), statistics.mean(r['avg'] for r in rb)
        print(f"{name:38s} {ma:9.2f} {mb:9.2f} {100 * (mb - ma) / ma:+7.1f}%   "
              f"{min(r['avg'] for r in ra):.1f}-{max(r['avg'] for r in ra):.1f} / "
              f"{min(r['avg'] for r in rb):.1f}-{max(r['avg'] for r in rb):.1f}"
              f"   {sum(r['xruns'] for r in ra)}/{sum(r['xruns'] for r in rb)}")
    print('\nA difference inside the spread of the runs is noise.')


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest='cmd', required=True)

    r = sub.add_parser('run', help='one configuration')
    r.add_argument('--app', help='LightHost executable (default: LIGHTHOST_BIN or the build tree)')
    r.add_argument('--inputs', type=int, default=8)
    r.add_argument('--chains', type=int, default=8)
    r.add_argument('--plugins', type=int, default=10, help='plugins per chain')
    r.add_argument('--plugin', default='Null Mono', help='Null Mono | Null Stereo | Gain Mono | Test Tone')
    r.add_argument('--mode', choices=['split', 'stereo'], default='split')
    r.add_argument('--rate', type=int, default=48000)
    r.add_argument('--buffer', type=int, default=256)
    r.add_argument('--seconds', type=int, default=12)
    r.add_argument('--detailed', action='store_true', help='LIGHTHOST_STATS=2 (measures every plugin, costs extra)')
    r.set_defaults(fn=cmd_run)

    b = sub.add_parser('ab', help='standard configurations on two builds, alternately')
    b.add_argument('app_a')
    b.add_argument('app_b')
    b.add_argument('--rounds', type=int, default=2)
    b.add_argument('--repeats', type=int, default=2)
    b.add_argument('--seconds', type=int, default=12)
    b.set_defaults(fn=cmd_ab)

    a = p.parse_args()
    a.fn(a)


if __name__ == '__main__':
    main()
