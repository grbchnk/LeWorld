"""Read the bundled raw logs (run from project root)."""
from pathlib import Path
from statistics import median
import sys
data=Path(sys.argv[1]) if len(sys.argv)>1 else Path('results/verified')
def logs(tree,pattern):
    found=sorted(data.glob(tree+'-'+pattern))
    if not found: found=sorted((data/tree).glob(pattern))
    if not found: raise ValueError(f'No logs {tree} {pattern}')
    return [[x.split() for x in f.read_text().splitlines()] for f in found]
trees=['base','work']
runs=[logs(t,'compare-?.txt') for t in trees]
fingerprints=[[[line[-1] for line in run if 'digest' in line] for run in group] for group in runs]
assert fingerprints[0]==fingerprints[1]
print('Match: all comparable world fingerprints')
for label,indices,column in [('start',[0],3),('fixed',[1],3),('moving',[2],3),('visibility',[2],5),
                             ('mesh build',[2],7),('axis',[6,7,9,10],3),('diagonal',[8,11],3),
                             ('all shifts',range(6,12),3)]:
    result=[[float(run[i][column]) for run in group for i in indices] for group in runs]
    left,right=map(median,result)
    print(f'{label} (n={len(result[0])}), median ms {left:.4f} -> {right:.4f}, change {100*(right/left-1):.1f}%' if label!='fixed' else 'fixed below 0.001 ms after reuse' if right<.001 else f'fixed: {left} -> {right}')
for group in ['','dual-','single-']:
    for tree in trees:
        runs=logs(tree,'flight-'+group+'?.txt')
        values=[[float(run[0][i]) for run in runs] for i in [3,5,7,9,11,13]]
        print(tree,group or 'all','seconds shifts slowed stopped episodes late (medians)',*[round(median(v),5) for v in values], 'stopped per run',values[3])
