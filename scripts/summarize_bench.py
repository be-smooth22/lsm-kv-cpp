"""Median ops/s per (threads, benchmark) over the bench-t*-run*.txt files -> markdown + csv."""
import glob, os, re, statistics, sys
out = sys.argv[1]
rows = {}
for path in sorted(glob.glob(os.path.join(out, "bench-t*-run*.txt"))):
    m = re.search(r"bench-t(\d+)-run(\d+)", path)
    threads, run = int(m.group(1)), int(m.group(2))
    seen = {}
    for line in open(path):
        mm = re.match(r"(\w+)\s+:\s+([\d.]+) micros/op\s+(\d+) ops/sec", line)
        if not mm: continue
        name = mm.group(1)
        if name == "waitforcompaction": continue
        seen[name] = seen.get(name, 0) + 1
        label = name if seen[name] == 1 else f"{name}#{seen[name]}"
        rows.setdefault((threads, label), []).append(int(mm.group(3)))
print("| threads | benchmark | runs (ops/s) | median ops/s |")
print("|---|---|---|---|")
csv = ["threads,benchmark,run1,run2,run3,median"]
for (t, name), vals in sorted(rows.items()):
    print(f"| {t} | {name} | {', '.join(str(v) for v in vals)} | **{int(statistics.median(vals))}** |")
    csv.append(f"{t},{name},{','.join(str(v) for v in vals)},{int(statistics.median(vals))}")
open(os.path.join(out, "bench-summary.csv"), "w").write("\n".join(csv) + "\n")
