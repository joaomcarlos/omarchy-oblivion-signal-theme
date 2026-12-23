#!/usr/bin/env python3
import csv
import statistics
import sys
from collections import defaultdict

path = sys.argv[1] if len(sys.argv) > 1 else "results.csv"
rows = list(csv.DictReader(open(path)))
groups = defaultdict(list)
for row in rows:
    for key in ("pane", "repetition", "frames", "unique", "skipped", "encoded", "jpeg_bytes", "elapsed_nanos", "checksum"):
        row[key] = int(row[key])
    groups[(row["implementation"], row["pane"], row["mode"])].append(row)

print("implementation,pane,mode,runs,median_ns_per_frame,median_input_fps,median_encoded_fps,median_jpeg_bytes,checksum")
summary = {}
for key in sorted(groups):
    items = groups[key]
    elapsed = statistics.median(i["elapsed_nanos"] for i in items)
    frames = statistics.median(i["frames"] for i in items)
    encoded = statistics.median(i["encoded"] for i in items)
    jpeg = statistics.median(i["jpeg_bytes"] for i in items)
    checksums = {i["checksum"] for i in items}
    checksum = items[0]["checksum"] if len(checksums) == 1 else -1
    ns_frame = elapsed / frames if frames else 0
    fps = frames * 1_000_000_000 / elapsed if elapsed else 0
    efps = encoded * 1_000_000_000 / elapsed if elapsed else 0
    summary[key] = (elapsed, frames, encoded, fps, efps, ns_frame, jpeg, checksum)
    print(f"{key[0]},{key[1]},{key[2]},{len(items)},{ns_frame:.0f},{fps:.2f},{efps:.2f},{jpeg:.0f},{checksum}")

print("\nratios: time Swift / time Rattle; >1 means Rattle is faster")
for pane in sorted({key[1] for key in groups}):
    for mode in sorted({key[2] for key in groups}):
        s = summary.get(("swift", pane, mode))
        r = summary.get(("rattle", pane, mode))
        if s and r:
            print(f"pane {pane} {mode}: {s[0] / r[0]:.3f}x (Swift {s[5]:.0f} ns/frame, Rattle {r[5]:.0f} ns/frame)")

print("\nchecksum comparison")
for pane in sorted({key[1] for key in groups}):
    for mode in sorted({key[2] for key in groups}):
        s = summary.get(("swift", pane, mode))
        r = summary.get(("rattle", pane, mode))
        if s and r:
            state = "match" if s[7] == r[7] else "DIFFER"
            print(f"pane {pane} {mode}: {state} ({s[7]} vs {r[7]})")
