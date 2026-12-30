"""Linux. Run from repository root with out/before and out/after built.
See results/flight/README.md. Only one process measures at a time.
"""
import csv
import math
import subprocess
from contextlib import ExitStack
from pathlib import Path
from statistics import median

VERSIONS = ('before', 'after')
RUNS = 4
FRAMES = 240


def measure():
    rows = []
    with ExitStack() as stack:
        processes = {}
        for name in VERSIONS:
            p = stack.enter_context(subprocess.Popen(
                ['out/' + name, 'paired'], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                text=True))
            if p.stdout.readline() != 'ready\n':
                raise RuntimeError(f'{name} failed to initialise')
            processes[name] = p

        for run in range(1, RUNS + 1):
            order = VERSIONS if run % 2 else VERSIONS[::-1]
            for name in order:
                p = processes[name]
                p.stdin.write('a')
                p.stdin.flush()
                lines = [p.stdout.readline() for _ in range(2 * FRAMES + 1)]
                if not all(lines):
                    raise RuntimeError(f'{name} stopped during pair {run}')
                rows.extend(dict(version=name, run=run, **r) for r in csv.DictReader(lines))
        for p in processes.values():
            if p.wait():
                raise RuntimeError(f'{p.args} failed')
    return rows


def summary(data):
    for lap in range(2):
        for version in VERSIONS:
            rows = [r for r in data if r['version'] == version and int(r['lap']) == lap]
            for part in ('all', 'start', 'motion'):
                group = [r for r in rows if part == 'all' or (int(r['frame']) == 0) == (part == 'start')]
                line = dict(version=version, lap=lap, part=part, n=len(group))
                for metric in ('scene_us', 'blocking_us', 'thread_us'):
                    values = sorted(float(r[metric]) for r in group)
                    line[metric + '_50'] = round(median(values), 2)
                    for n in (95, 99):
                        line[f'{metric}_{n}'] = round(values[math.ceil(n * len(values) / 100) - 1], 2)
                    line[metric + '_max'] = round(values[-1], 2)
                line['blocking_us_per_lap'] = round(sum(float(r['blocking_us']) for r in group) / RUNS, 2)
                for key in ('built', 'requested', 'prepared', 'restored'):
                    line[key] = sum(int(r[key]) for r in group) / RUNS
                yield line


def save(path, rows):
    with path.open('w', newline='') as f:
        writer = csv.DictWriter(f, fieldnames=rows[0].keys(), lineterminator='\n')
        writer.writeheader()
        writer.writerows(rows)


if __name__ == '__main__':
    data = measure()
    save(Path('out/route.csv'), data)
    save(Path('out/summary.csv'), list(summary(data)))
