"""python3 tools/summary-v2.py results/v2"""
from statistics import median
import sys
from pathlib import Path
root = Path(sys.argv[1])
variants = ('base','work','v2')
def change(a,b):
    return f'{(b/a-1)*100:+.1f}%' if a else 'n/a'
def log(v,tag,i):
    return (root/f'{v}-{tag}-{i}.txt').read_text().splitlines()
def fmt(v):
    if isinstance(v,int): return str(v)
    return f'{v:.4f}'.rstrip('0').rstrip('.')
def row(name,values):
    print(name,*(fmt(n) for n in values),'vs v1',change(values[1],values[2]))
def grouped(v):
    init=[];axis=[];diag=[];motion=[];counts=[];signatures=[]
    for i in range(1,4):
        data=log(v,'compare',i)
        assert len(data)==12
        init.append(float(data[0].split()[3]))
        motion.append(float(data[2].split()[3]))
        counts.append(tuple(int(line.split()[9]) for line in data[1:6]))
        signatures.append(tuple(line.split()[-1] for line in [data[0]]+data[6:]))
        for j,line in enumerate(data[6:]):
            (diag if j in (2,5) else axis).append(float(line.split()[3]))
    assert len(set(counts))==len(set(signatures))==1
    return [median(a) for a in [init,axis,diag,motion]]+list(counts[0]),signatures[0]
print('base = original, work = optimized v1, v2 = optimized v2. Medians unless specified.')
data=[grouped(v) for v in variants]
assert len(set(d[1] for d in data))==1
print('State checks agree across 7 windows x 3 runs x 3 versions')
for name,vals in zip(('init_ms','axial_ms','diagonal_ms','moving_ms','view1','view3','view10','view4','excavated'),zip(*(r[0] for r in data))):
    row(name,vals)
for tag,count in [('single',6),('dual',3),('all',3)]:
    runs=[]
    for v in variants:
        items=[]
        for i in range(1,count+1):
            words=log(v,tag,i)[0].split()
            item=dict(zip(words[::2],map(float,words[1::2])))
            assert item['shifts']==10 and item['speed']==1440
            items.append(item)
        runs.append(items)
    print(tag,count,'runs')
    for key in ['seconds','slowed_ticks','stopped_ticks','episodes','late_ticks']:
        row(key,[median(d[key] for d in r) for r in runs])
    for variant,r in zip(variants,runs):
        print(variant,'times',*[fmt(d['seconds']) for d in r])
        print(variant,'stopped per run',*[int(d['stopped_ticks']) for d in r],
            'episodes total',int(sum(d['episodes'] for d in r)),'stopped ticks total',int(sum(d['stopped_ticks'] for d in r)))
