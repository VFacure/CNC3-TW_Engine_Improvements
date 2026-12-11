"""Usage: class_share.py REPORT... - share of samples in the virtual methods of RTTI class groups (pathfinding, locomotor, AI path states).
Inclusive "max" (one function) is a lower bound; "sum" over the group double-counts nested calls (upper bound). Needs build/rtti.json and build/func_starts.json."""
import json, re, bisect, sys
d=json.load(open('build/rtti.json')); starts=json.load(open('build/func_starts.json'))['starts']
def fstart(a):
    i=bisect.bisect_right(starts,a)-1; return starts[i] if i>=0 else None
groups={'Pathfinder':r'^(Pathfinder|AerialPathfinder|PathfindStrategy.*|GenericPathfinderHeuristic|PathToTargetHeuristic)$',
        'Locomotor':r'^(Locomotor|LocomotorSet)$', 'AIFollowPath states':r'^AI.*Path.*State$'}
for rep in sys.argv[1:]:
    txt=open(rep).read(); samples=int(re.search(r'\nsamples=(\d+)',txt).group(1))
    inc={}; exc={}
    sec=None
    for line in txt.splitlines():
        if line.startswith('['): sec=line.split(']')[0][1:]; continue
        p=line.split()
        if sec in('inclusive','exclusive') and len(p)>=2:
            try: a=int(p[0],16); n=int(p[1])
            except: continue
            f=fstart(a)
            tgt=inc if sec=='inclusive' else exc
            tgt[f]=max(tgt.get(f,0),n) if sec=='inclusive' else tgt.get(f,0)+n
    print(rep.split('_')[-1], 'samples', samples)
    for g,pat in groups.items():
        fs=set()
        for k,v in d.items():
            if re.match(pat,k):
                for e in v: fs.update(s for s in e['slots'] if s)
        mx=max([inc.get(f,0) for f in fs]+[0]); sm=sum(inc.get(f,0) for f in fs); ex=sum(exc.get(f,0) for f in fs)
        print(f'  {g}: {len(fs)} virtual fns; inclusive max {100*mx/samples:.2f}% sum {100*sm/samples:.2f}%; exclusive in those fns {100*ex/samples:.2f}%')
