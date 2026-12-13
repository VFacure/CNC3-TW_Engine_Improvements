"""Symbolises a TWEngine profile report against the engine image.
Usage: analyze_profile.py REPORT.txt [--top N] [--md OUT.md]
Function starts come from direct call targets, RTTI vtable slots and tools/names.json; each sampled
address is attributed to the nearest start at or below it. Names: names.json first, then Class::vN
from RTTI, else sub_XXXXXX."""
import argparse, bisect, collections, json, re, struct, sys
from pathlib import Path
import _deps
from pe import Image

ROOT = Path(__file__).resolve().parent.parent

def load_starts(im):
    cache = ROOT / 'build' / 'func_starts.json'
    if cache.exists():
        d = json.loads(cache.read_text())
        if d.get('exe') == str(im.path) and d.get('size') == len(im.mem): return d['starts'], d['vnames']
    t = im.text(); starts = set(); i = t.find(b'\xE8')
    while i != -1:
        if i + 5 <= len(t):
            tgt = im.text_lo + i + 5 + struct.unpack_from('<i', t, i + 1)[0]
            if im.text_lo <= tgt < im.text_hi: starts.add(tgt)
        i = t.find(b'\xE8', i + 1)
    vnames = {}
    rt = ROOT / 'build' / 'rtti.json'
    if rt.exists():
        for cls, vts in json.loads(rt.read_text()).items():
            for vt in vts:
                for k, f in enumerate(vt['slots']):
                    starts.add(f)
                    vnames.setdefault(str(f), f"{cls}::v{k}" + (f"@{vt['offset']}" if vt['offset'] else ''))
    starts = sorted(starts)
    cache.write_text(json.dumps({'exe': str(im.path), 'size': len(im.mem), 'starts': starts, 'vnames': vnames}))
    return starts, vnames

def main():
    ap = argparse.ArgumentParser(); ap.add_argument('report'); ap.add_argument('--top', type=int, default=40); ap.add_argument('--md')
    a = ap.parse_args()
    txt = Path(a.report).read_text(errors='replace')
    head = dict(re.findall(r'^([a-z_0-9]+)=(.*)$', txt.split('[threads]')[0], re.M))
    secs = {}; cur = None
    for line in txt.splitlines():
        if line.startswith('['): cur = line.split(']')[0][1:]; secs[cur] = []; continue
        if cur and line and not line.startswith('#'): secs[cur].append(line)
    im = Image(); starts, vnames = load_starts(im)
    names = {}
    nf = ROOT / 'tools' / 'names.json'
    if nf.exists(): names = {int(k, 16): v for k, v in json.loads(nf.read_text()).items()}
    allstarts = sorted(set(starts) | set(names))
    def func(va):
        i = bisect.bisect_right(allstarts, va) - 1
        return allstarts[i] if i >= 0 else 0
    def name(f): return names.get(f) or vnames.get(str(f)) or f'sub_{f:06x}'
    samples = int(head.get('samples', '0')) or 1
    lo, hi = im.text_lo, im.text_hi
    excl = collections.Counter(); ext = collections.Counter()
    for l in secs.get('exclusive', []):
        p = l.split(); va, c = int(p[0], 16), int(p[1])
        if lo <= va < hi: excl[func(va)] += c
        else: ext[p[3].split('+')[0] if len(p) > 3 else '?'] += c
    incl = collections.Counter()
    for l in secs.get('inclusive', []):
        p = l.split(); va, c = int(p[0], 16), int(p[1]); incl[func(va - 1)] = max(incl[func(va - 1)], c)
    callers = collections.Counter()
    for l in secs.get('external_callers', []):
        p = l.split(); callers[func(int(p[0], 16) - 1)] += int(p[1])
    out = []
    w = out.append
    w(f"# Profile {Path(a.report).name}\n")
    for k in ('exe_kind', 'capture_seconds', 'samples', 'sample_rate_hz', 'frames', 'fps_avg', 'frame_ms_p50', 'frame_ms_p90', 'frame_ms_p99',
              'frame_ms_max', 'present_ms_avg', 'present_share_pct', 'logic_frames', 'logic_fps', 'cpu_process_pct_of_one_core', 'mem_private_peak_mb', 'va_used_peak_mb', 'device'):
        if k in head: w(f"- {k}: {head[k]}")
    # How hard the engine works, whatever the frame cap (reports from builds with the profiler timers)
    work = [k for k in ('limiter_hook', 'work_ms_mean', 'work_ms_p50', 'work_ms_p95', 'work_ms_p99', 'work_ms_max', 'limiter_wait_ms_mean', 'potential_fps',
                        'tick_hook', 'ticks', 'tick_ms_mean', 'tick_ms_p50', 'tick_ms_p95', 'tick_ms_p99', 'tick_ms_max', 'tick_budget_ms') if k in head]
    if work:
        w('\n## Engine work per frame and per simulation tick')
        for k in work: w(f"- {k}: {head[k]}")
        if 'tick_ms_mean' in head and 'tick_budget_ms' in head:
            w(f"- tick_budget_used_pct: {100 * float(head['tick_ms_mean']) / float(head['tick_budget_ms']):.1f}")
    rows = [l.split() for l in secs.get('timeline', [])]
    if rows and len(rows[0]) >= 5:
        busy = sorted(rows, key=lambda r: -float(r[4]))[:5]
        w('\n## Busiest seconds by tick cost (second frames logic_frames work_ms tick_ms)'); [w('    ' + ' '.join(r)) for r in busy]
    w('\n## Threads (CPU % of one core)'); [w('    ' + l) for l in secs.get('threads', []) if float(l.split()[1]) >= 1.0]
    w('\n## Modules (exclusive samples)'); [w('    ' + l) for l in secs.get('modules', [])]
    w(f'\n## Top exclusive functions (engine image)');
    for f, c in excl.most_common(a.top): w(f'    {100*c/samples:6.2f}%  {f:08x}  {name(f)}')
    w(f'\n## Top inclusive functions (approximate: stack-scan attribution)')
    for f, c in incl.most_common(a.top * 2): w(f'    {100*c/samples:6.2f}%  {f:08x}  {name(f)}')
    w(f'\n## Engine call sites into other modules (who calls the driver/CRT)')
    for f, c in callers.most_common(a.top): w(f'    {100*c/samples:6.2f}%  {f:08x}  {name(f)}')
    s = '\n'.join(out)
    print(s)
    if a.md: Path(a.md).write_text(s, encoding='utf-8')

if __name__ == '__main__': main()
