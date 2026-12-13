"""Summarises TWEngine profiler reports from an A/B session into one table.

Usage: ab_summary.py REPORT_DIR [--md OUT.md] [--json OUT.json]

REPORT_DIR holds one report per run, named <setup>_<run>.txt (for example engine_2.txt). The setup names are
off, engine, d3d12 and both. Per run it reads the report header (frame times, logic rate, CPU, memory, the
active improvements and renderer), the thread table, the per-second timeline and the share of samples inside
the engine's frame limiter, and prints one row per run and one per setup (mean, min, max).

Work time per frame is the profiler's work_ms_mean (reports from the newer profiler); for older reports it is the
mean frame time minus the share of samples inside the frame limiter's Sleep(0) loop (return 0x62EF3D). Logic tick
ms is tick_ms_mean, the mean time of one simulation update.
"""
import argparse, json, re, statistics, sys
from pathlib import Path

SETUPS = ['off', 'engine', 'd3d12', 'both']
LIMITER_RETURN = '0062ef3d'
EXPECT = {  # (improvements prefix, renderer text) a run must show to count for its setup
    'off': ('Enabled=0', 'Direct3D 9'),
    'engine': ('Enabled=1', 'Direct3D 9'),
    'd3d12': ('Enabled=0', 'Direct3D 12'),
    'both': ('Enabled=1', 'Direct3D 12'),
}


def parse(path):
    t = Path(path).read_text(errors='replace')
    head_txt, _, rest = t.partition('[engine_counters]')
    head = dict(re.findall(r'^([a-z_0-9]+)=(.*)$', head_txt, re.M))
    r = {'file': Path(path).name}
    for k in ('capture_seconds', 'frames', 'fps_avg', 'frame_ms_mean', 'frame_ms_p50', 'frame_ms_p90', 'frame_ms_p99',
              'frame_ms_max', 'present_ms_avg', 'logic_fps', 'work_ms_mean', 'tick_ms_mean', 'cpu_process_pct_of_one_core', 'mem_private_peak_mb'):
        try: r[k] = float(head[k])
        except (KeyError, ValueError): r[k] = None
    r['final'] = head.get('final')
    r['improvements'] = head.get('improvements', '')
    r['renderer'] = head.get('renderer', '')
    m = re.search(r'^\[threads\][^\n]*\n(\d+) ([\d.]+) [^\n]*MAIN', t, re.M)
    r['main_cpu_pct'] = float(m.group(2)) if m else None
    m = re.search(r'^\[inclusive\][^\n]*\n(.*?)^\[', t, re.M | re.S)
    sleep = 0.0
    if m:
        for line in m.group(1).splitlines():
            p = line.split()
            if len(p) == 3 and p[0] == LIMITER_RETURN: sleep = float(p[2]); break
    r['limiter_pct'] = sleep
    m = re.search(r'^\[timeline\][^\n]*\n(.*)\Z', t, re.M | re.S)
    rows = []
    if m:
        for line in m.group(1).splitlines():
            p = line.split()
            if len(p) >= 3 and all(x.isdigit() for x in p[:3]): rows.append(tuple(map(int, p[:3])))
    r['seconds'] = len(rows)
    frames = [x[1] for x in rows]; logic = [x[2] for x in rows]
    r['dip_seconds_pct'] = 100.0 * sum(1 for f in frames if f < 29) / len(frames) if frames else None
    r['fps_min_second'] = min(frames) if frames else None
    r['logic_min_second'] = min(logic) if logic else None
    if r['work_ms_mean'] is not None:
        r['work_ms'] = r['work_ms_mean']          # the profiler's own timer, when the report has it
    elif r['frame_ms_mean'] is not None:
        r['work_ms'] = r['frame_ms_mean'] * (1.0 - sleep / 100.0)   # older reports: frame time minus limiter share
    else:
        r['work_ms'] = None
    r['setup_seen'] = ('Enabled=1' if 'Enabled=1' in r['improvements'] else 'Enabled=0' if 'Enabled=0' in r['improvements'] else '?',
                       'Direct3D 12' if 'Direct3D 12' in r['renderer'] else 'Direct3D 9' if 'Direct3D 9' in r['renderer'] else '?')
    return r


def check(setup, r):
    want = EXPECT[setup]
    return r['setup_seen'] == want and r['final'] == '1'


def mean(v): return statistics.mean(v) if v else None
def fmt(v, d=1): return 'n/a' if v is None else f'{v:.{d}f}'


COLS = [('fps_avg', 'fps mean', 1), ('frame_ms_p50', 'p50 ms', 1), ('frame_ms_p90', 'p90 ms', 1), ('frame_ms_p99', 'p99 ms', 1),
        ('dip_seconds_pct', 'seconds under 29 fps %', 1), ('work_ms', 'work ms/frame', 1), ('tick_ms_mean', 'logic tick ms', 1),
        ('logic_fps', 'logic fps', 2), ('logic_min_second', 'logic min /s', 0), ('main_cpu_pct', 'main thread CPU %', 0),
        ('mem_private_peak_mb', 'peak MB', 0)]


def main():
    ap = argparse.ArgumentParser(); ap.add_argument('dir'); ap.add_argument('--md'); ap.add_argument('--json')
    a = ap.parse_args()
    runs = []
    for p in sorted(Path(a.dir).glob('*_*.txt')):
        m = re.match(r'^(off|engine|d3d12|both)_(\d+)\.txt$', p.name)
        if not m: continue
        r = parse(p); r['setup'] = m.group(1); r['run'] = int(m.group(2)); r['valid'] = check(m.group(1), r); runs.append(r)
    runs.sort(key=lambda r: (SETUPS.index(r['setup']), r['run']))
    out = []
    hdr = '| Setup | Run | Seconds | ' + ' | '.join(c[1] for c in COLS) + ' | Valid |'
    out += [hdr, '|' + '---|' * (len(COLS) + 4)]
    for r in runs:
        out.append(f"| {r['setup']} | {r['run']} | {fmt(r['capture_seconds'], 0)} | " + ' | '.join(fmt(r[k], d) for k, _, d in COLS) +
                   f" | {'yes' if r['valid'] else 'NO: ' + str(r['setup_seen']) + ' final=' + str(r['final'])} |")
    out += ['', '| Setup | Runs | ' + ' | '.join(c[1] + ' (mean, min to max)' for c in COLS) + ' |', '|' + '---|' * (len(COLS) + 2)]
    summary = {}
    for s in SETUPS:
        good = [r for r in runs if r['setup'] == s and r['valid']]
        if not good: continue
        cells = []; summary[s] = {'runs': len(good)}
        for k, _, d in COLS:
            v = [r[k] for r in good if r[k] is not None]
            cells.append('n/a' if not v else f'{mean(v):.{d}f} ({min(v):.{d}f} to {max(v):.{d}f})')
            summary[s][k] = {'mean': mean(v), 'min': min(v) if v else None, 'max': max(v) if v else None}
        out.append(f'| {s} | {len(good)} | ' + ' | '.join(cells) + ' |')
    text = '\n'.join(out)
    print(text)
    if a.md: Path(a.md).write_text(text + '\n')
    if a.json: Path(a.json).write_text(json.dumps({'runs': runs, 'summary': summary}, indent=1, default=str))


if __name__ == '__main__':
    main()
