"""Compare Breadbin Release test binaries. Audio stays in memory, reports contain metrics only."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import statistics
import sys


def measure(exe, size, reference):
    flag = "--exact-profile" if size == 512 else "--exact-profile-128"
    output = subprocess.check_output([str(exe.resolve()), flag], timeout=600)
    metrics = {}
    for line in output.splitlines():
        if not line.startswith(b"EXACT "):
            continue
        _, name, frames, blocks, cycles, us, p99, worst, data = line.split()
        name = name.decode()
        raw = bytes.fromhex(data.decode("ascii"))
        if len(raw) != 8 * int(frames) or name in metrics or not int(cycles):
            raise ValueError(f"invalid profile record: {name}")
        expected = reference.setdefault(name, raw)
        same = expected == raw
        if not same:
            first = next((i for i, pair in enumerate(zip(raw, expected))
                          if pair[0] != pair[1]), min(len(raw), len(expected)))
            print(f"{exe.name} {name}: mismatch at frame {first // 8}, channel {first % 8 // 4}",
                  file=sys.stderr, flush=True)
        metrics[name] = dict(frames=int(frames), blocks=int(blocks), exact=same,
                             sha256=hashlib.sha256(raw).hexdigest(), cycles=int(cycles),
                             wall_us=float(us), p99_us=float(p99), max_us=float(worst))
    if len(metrics) != 8 or metrics.keys() != reference.keys():
        raise ValueError("incomplete scenario matrix")
    return metrics


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", nargs="+", type=Path, help="baseline first, then cumulative passes")
    parser.add_argument("--size", type=int, choices=[128, 512], default=512)
    parser.add_argument("--rounds", type=int, default=2)
    parser.add_argument("--report", type=Path, required=True)
    args = parser.parse_args()
    if args.rounds < 1 or len({p.stem for p in args.exe}) != len(args.exe):
        parser.error("use positive rounds and distinct binary names")
    report = dict(rate=48000, block=args.size, channels=2, format="float32 LE interleaved",
                  binaries={p.stem: hashlib.sha256(p.read_bytes()).hexdigest() for p in args.exe},
                  runs=[])
    reference = {}
    for index in range(args.rounds):
        for exe in (args.exe if index % 2 == 0 else reversed(args.exe)):
            metrics = measure(exe, args.size, reference)
            report["runs"].append(dict(build=exe.stem, scenarios=metrics))
            args.report.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
            cycles = sum(m["cycles"] for m in metrics.values())
            wall = sum(m["wall_us"] for m in metrics.values())
            print(exe.stem, "cycles", cycles, "wall seconds", wall / 1e6,
                  "exact", all(m["exact"] for m in metrics.values()), flush=True)
    for name in reference:
        print(name, *(round(statistics.median(
            r["scenarios"][name]["cycles"] / r["scenarios"][name]["blocks"]
            for r in report["runs"] if r["build"] == p.stem)) for p in args.exe))
    return int(any(not m["exact"] for r in report["runs"] for m in r["scenarios"].values()))


if __name__ == "__main__":
    sys.exit(main())
