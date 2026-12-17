"""WG-J4: finite-halo bounds for the patch containing a uniform core land cell."""
import csv
import json
import statistics
import subprocess
from pathlib import Path

HALO = 64  # samples per side, not blocks
TARGETS = {"p50": 1000, "p90": 15000}


def quantiles(areas):
    """Bounds by monotonicity of nearest-rank quantiles, one vote per core cell."""
    lower = sorted(areas)
    upper = sorted(a for a, edge in areas if not edge)
    result = {}
    for key in TARGETS:
        rank = (len(lower) * int(key[1:]) + 99) // 100
        result[key] = {"lower": lower[rank-1][0] if rank else None,
                       "upper": upper[rank-1] if 0 < rank <= len(upper) else None}
    return result


def estimate(labels, size, halo, step):
    """None denotes ocean. Count equal-label 4-connected patches including halo."""
    if len(labels) != size * size or not 0 <= 2 * halo < size or step <= 0:
        raise ValueError("invalid patch grid")
    seen = bytearray(len(labels))
    votes = []
    for z in range(halo, size-halo):
        for x in range(halo, size-halo):
            start = z * size + x
            label = labels[start]
            if seen[start] or label is None:
                continue
            seen[start] = 1
            queue = [start]
            edge = False
            weight = 0
            for index in queue:
                row, col = divmod(index, size)
                weight += halo <= row < size-halo and halo <= col < size-halo
                edge |= row in (0, size-1) or col in (0, size-1)
                for a, b in ((row-1, col), (row+1, col), (row, col-1), (row, col+1)):
                    if 0 <= a < size and 0 <= b < size:
                        neighbor = a * size + b
                        if not seen[neighbor] and labels[neighbor] == label:
                            seen[neighbor] = 1
                            queue.append(neighbor)
            votes.extend([(len(queue) * step**2, edge)] * weight)
    return {"core_land": len(votes), "censored_land": sum(edge for _, edge in votes),
            "eligible": 2 * len(votes) >= (size-2*halo)**2, **quantiles(votes)}


def measure(directory, spec):
    report = json.loads((directory / "report.json").read_text(encoding="utf-8"))
    size, step = spec["size"] + 2 * HALO, spec["step"]
    cx, cz = spec["center"]
    expected = dict(preset="regional", seed=spec["seed"], width=size, height=size,
                    step_blocks=step, center_x=cx, center_z=cz)
    if any(report["window"][key] != value for key, value in expected.items()):
        raise ValueError(f"{directory}: wrong regional halo geometry")
    ids = {item["id"] for item in report["biomes"].values()}
    oceans = {report["biomes"][key]["id"] for key in ("Ocean", "Frozen Ocean", "Coral Reef")}
    if len(ids) != len(report["biomes"]):
        raise ValueError("duplicate biome ids")
    labels = []
    with (directory / "samples.csv").open(newline="", encoding="utf-8") as source:
        for i, sample in enumerate(csv.DictReader(source)):
            z, x = divmod(i, size)
            biome = int(sample["biome"])
            if (biome not in ids or z >= size or int(sample["x"]) != cx+(x-size//2)*step
                    or int(sample["z"]) != cz+(z-size//2)*step):
                raise ValueError(f"{directory}: malformed grid at {i}")
            labels.append(None if biome in oceans else biome)
    return report["generator_version"], estimate(labels, size, HALO, step)


def summarize(rows):
    eligible = [r for r in rows if r["eligible"]]
    result = {"eligible": len(eligible), "total": len(rows)}
    for key, target in TARGETS.items():
        low = statistics.median(r[key]["lower"] for r in eligible) if eligible else None
        high = statistics.median(r[key]["upper"] or float("inf") for r in eligible) if eligible else None
        if high == float("inf"):
            high = None
        verdict = "unresolved"
        if low is not None and low >= target:
            verdict = "supported_by_lower_bound"
        elif high is not None and high < target:
            verdict = "below_target"
        result[key] = {"lower": low, "upper": high, "target": target, "verdict": verdict}
    return result


def run(args, protocol):
    groups = {"fixed": {}, "held_out": {}}
    versions = set()
    for spec in protocol:
        if spec["preset"] != "regional" or spec["group"] not in groups:
            continue
        directory = Path(args.halo_dir) / spec["id"]
        if args.exe:
            # Never overwrite a baseline window (or silently reuse stale output).
            directory.mkdir(parents=True, exist_ok=False)
            subprocess.run([str(Path(args.exe).resolve()), "--analyze", "--preset", "regional",
                            "--seed", str(spec["seed"]), "--center", *map(str, spec["center"]),
                            "--size", str(spec["size"] + 2 * HALO), "--step", str(spec["step"]),
                            "--csv", "--no-maps", "--out-dir", str(directory)],
                           check=True, stdout=subprocess.DEVNULL)
        version, row = measure(directory, spec)
        versions.add(version)
        groups[spec["group"]][spec["id"]] = row
    if len(versions) != 1:
        raise ValueError("expected one generator version")
    print(json.dumps({"generator_version": versions.pop(), "halo_samples": HALO,
                      "cohorts": {k: summarize(list(v.values())) for k, v in groups.items()},
                      "windows": groups}, indent=2, allow_nan=False))
    return 0
