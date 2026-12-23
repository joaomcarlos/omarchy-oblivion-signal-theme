#!/usr/bin/env python3
import subprocess
import sys
from pathlib import Path

root = Path(__file__).resolve().parent
out_path = root / (sys.argv[1] if len(sys.argv) > 1 else "results.csv")
input_name = sys.argv[2] if len(sys.argv) > 2 else "input.rgb"
rows = ["implementation,pane,mode,repetition,frames,unique,skipped,encoded,jpeg_bytes,elapsed_nanos,checksum"]

for pane in (2, 5):
    for mode in ("copy", "pre", "full"):
        for implementation in ("swift", "rattle"):
            command = [
                "docker", "run", "--rm", "--platform", "linux/amd64", "-e", "QEMU_CPU=max",
                "-v", f"{root}:/work", "-w", "/work", "tab5-rattle-bench",
                f"./build/bench-{implementation}", input_name, str(pane), "3", mode,
            ]
            result = None
            for attempt in range(5):
                result = subprocess.run(command, text=True, capture_output=True)
                if result.returncode == 0 and result.stdout.strip():
                    break
            else:
                sys.stderr.write(f"failed after retries: {' '.join(command)}\n{result.stderr if result else ''}\n")
                raise SystemExit(1)
            rows.extend(result.stdout.strip().splitlines())
            print(f"done {implementation} pane {pane} {mode}", flush=True)

out_path.write_text("\n".join(rows) + "\n")
print(out_path)
