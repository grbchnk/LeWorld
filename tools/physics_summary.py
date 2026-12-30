#!/usr/bin/env python3
"""Aggregate independent runs, with no pooling across simulation frames."""
from pathlib import Path
import re,sys,statistics
root=Path(sys.argv[1] if len(sys.argv)>1 else 'results/physics')
for variant in ('local','wide','fine'):
    records={}
    for i in range(1,6):
        lines=(root/f'{variant}-{i}.txt').read_text().splitlines()
        assert 'PHYSICS_OK' in lines and f'sweep={variant}' in lines
        for line in lines:
            if ' us avg=' in line:
                key=line.partition(' n=')[0]
                for field in ('avg','p50','p95','max'):
                    records.setdefault(key+' '+field,[]).append(float(line.split(field+'=')[1].split()[0]))
            for tag,key in [('PASS tiny','idle_100000_us'),('PASS cross_page_bridge','cut_us'),('partial_tree supports','cut_us'),('PASS overflow','cut_us'),('brush=128','detach_us'),('tree_site=8890','statics')]:
                if line.startswith(tag):
                    records.setdefault(tag+' '+key,[]).append(float(line.split(key+'=')[1].split()[0]))
    print(variant,' 5 runs, medians and ranges (microseconds unless count)')
    for key,vals in records.items():
        assert len(vals)==5
        print(f'{key:<36} {statistics.median(vals):10.3f} [{min(vals):.3f}, {max(vals):.3f}]')

