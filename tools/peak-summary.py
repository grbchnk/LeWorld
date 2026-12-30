#!/usr/bin/env python3
from pathlib import Path
import math,sys,csv,statistics
out=Path(sys.argv[1] if len(sys.argv)>1 else 'results/peaks')
ref=(out/'original-1.log').read_bytes()
for mode in ['original','paced']:
    print(mode,'five runs, 60 Hz input, times in ms')
    values=[]
    for i in range(1,6):
        assert (out/f'{mode}-{i}.log').read_bytes()==ref
        rows=list(csv.DictReader((out/f'{mode}-{i}.csv').open()))
        assert sum(int(r['ticks']) for r in rows)==2053
        assert sum(int(r['points']) for r in rows)==41298
        def times(name):return sorted(float(r[name])*.001 for r in rows)
        wall=times('wall_us')
        cpu=times('thread_us')
        queue=[float(r['backlog_ticks']) for r in rows]
        def q(n):return wall[math.ceil(len(rows)*n/100)-1]
        row=[len(rows),q(50),q(95),q(99),max(wall),max(cpu),sum(x>6 for x in wall),sum(x>16.667 for x in wall),
            sum(wall),max(queue),max(int(r['ticks']) for r in rows)]
        values.append(row)
    print('        frames      p50      p95      p99     peak   thread       >6   >16.67    total    queue    ticks')
    for i,row in enumerate(values,1):
        print('%5s'%i,''.join(f'{v:9.3f}' for v in row))
    for label,stat in [('med',statistics.median),('max',max)]:
        print('%5s'%label,''.join(f'{stat(v):9.3f}' for v in zip(*values)))
    print('Total counts >6, >16.67 ms:',sum(row[6] for row in values),sum(row[7] for row in values))
print(ref.decode().strip())
print('Queue and ticks are peak deferred and executed fixed steps per frame.')

