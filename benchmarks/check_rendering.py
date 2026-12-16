"""Validate and compare opt-in rendering captures. Python standard library only."""
import argparse
import csv
import json
import math
import zlib
from dataclasses import dataclass
from pathlib import Path

SCENES = """meadow mountains forest dry sky fog_frost_dawn sunset midnight water_shore
river_lake water_cave_lava underwater_deep water_shallow_top cave_emissive plains""".split()
MATRICES = {1: SCENES, 2: SCENES + ["sunset_open"]}
COMMON = ("GPU Frame", "Uploads", "Shadow", "Opaque", "Overlays", "Water", "Sky",
          "Post", "Exposure", "Mobs", "Mob shadow 0", "Mob shadow 1", "Mob shadow 2",
          "Composite", "CPU Record")
INTERVALS = {1: {tier: COMMON + (("SSAO", "AA (FXAA)") if tier else ()) for tier in range(4)}}
HEADER = "width,height,scene,tier,local_bytes,metric,n,p50,p95,p99".split(",")
PCTS = ("p50", "p95", "p99")
MARGINS = (0.10, 0.15, 0.25)
MEMORY = 16 * 1024**2
PROVENANCE = {"engine", "harness", "built", "dirty", "campaign", "csv_crc32"}
REQUIRED = """schema intervals matrix campaign engine harness dirty built build os gpu driver vendor
device format extent validation generator pack pack_crc32 profiling submission present frames_in_flight
warmup samples percentile readback save_images partial tiers views csv_crc32""".split()
VIEW = """scene tier fixture seed radius eye yaw pitch fov time day water_draws distance fog exposure
underwater graphics""".split()


@dataclass
class Campaign:
    meta: dict
    rows: dict
    memory: dict


def require(ok, message):
    if not ok:
        raise ValueError(message)


def number(value):
    return type(value) in (float, int) and math.isfinite(value)


def metadata(path, partial):
    manifest = path.with_name(path.stem + "_manifest.json")
    require(manifest.is_file(), f"missing manifest {manifest}")
    m = json.loads(manifest.read_text(encoding="utf-8"))
    require(m["schema"] in (0, 1), "unknown manifest schema")
    require(m["intervals"] in INTERVALS, "unknown interval schema")
    require(m["matrix"] in MATRICES, "unknown scene matrix")
    require(m["csv_crc32"] == zlib.crc32(path.read_bytes()), f"{path}: CSV fingerprint mismatch")
    require(m["extent"] in ([1920, 1080], [2560, 1440], [3440, 1440]), "invalid extent")
    if m["schema"] == 0:
        require(m["matrix"] == 1 and m["intervals"] == 1, "invalid historical contract")
        require(set(m["sources"]) == set(SCENES), "historical source map incomplete")
        return m, SCENES
    require(set(m) == set(REQUIRED), f"manifest fields changed: {set(m) ^ set(REQUIRED)}")
    require(m["matrix"] == 2 and m["samples"] == 200 and m["warmup"] == 30, "invalid protocol")
    require(m["tiers"] in ([0, 1, 2, 3], [3, 2, 1, 0]), "invalid preset order")
    require(not m["partial"] or partial, "targeted campaign requires --partial")
    for key in ("dirty", "validation", "partial", "save_images"):
        require(type(m[key]) is bool, f"invalid {key}")
    for key in ("campaign", "engine", "harness", "built", "build", "os", "gpu", "pack",
                "profiling", "submission", "present", "percentile", "readback"):
        require(isinstance(m[key], str) and m[key].strip(), f"missing {key}")
    for key in ("driver", "vendor", "device", "format", "generator", "pack_crc32", "frames_in_flight"):
        require(type(m[key]) is int and m[key] >= 0, f"invalid {key}")
    require(m["views"], "empty campaign")
    names = []
    for view in m["views"]:
        require(set(view) == set(VIEW), f"missing or unknown view field in {view.get('scene')}")
        require(len(view["eye"]) == 3 and len(view["fog"]) == 8 and len(view["distance"]) == 4,
                f"{view['scene']}: malformed workload")
        graphics = view["graphics"]
        require(isinstance(graphics, dict) and
                {"shadowMapSize", "autoExposureEnabled", "ssaoEnabled", "fxaaEnabled"} <= graphics.keys(),
                "missing graphics settings")
        for field in ("yaw", "pitch", "fov", "time", "day", "exposure"):
            require(number(view[field]), f"invalid {field}")
        for field in ("eye", "fog", "distance"):
            require(all(map(number, view[field])), f"invalid {field}")
        for field in ("seed", "tier", "radius", "water_draws"):
            require(type(view[field]) is int, f"invalid {field}")
        require(view["fixture"] and type(view["underwater"]) is bool, "invalid fixture")
        require(all(type(v) is bool or number(v) for v in view["graphics"].values()), "invalid graphics")
        if view["scene"] not in names:
            names.append(view["scene"])
    expected = [s for s in MATRICES[2] if not m["partial"] or s in names]
    require(names == expected, "incomplete or unknown scene order")
    require([(v["scene"], v["tier"]) for v in m["views"]] ==
            [(s, t) for s in names for t in m["tiers"]], "invalid view coverage or order")
    return m, names


def load(path, partial=False):
    path = Path(path)
    meta, scenes = metadata(path, partial)
    tiers = INTERVALS[meta["intervals"]]
    rows, memory = {}, {}
    with path.open(encoding="utf-8", newline="") as stream:
        reader = csv.reader(stream, strict=True)
        require(next(reader, None) == HEADER, "invalid CSV header")
        for line, row in enumerate(reader, 2):
            require(len(row) == len(HEADER), f"line {line}: malformed column count")
            width, height, scene, tier, size, metric, n, *values = row
            where = f"{scene}/{tier}/{metric}"
            require([width, height] == list(map(str, meta["extent"])), f"{where}: wrong extent")
            require(scene in scenes, f"{where}: unknown scene")
            require(tier in ("0", "1", "2", "3"), f"{where}: unknown tier")
            view = scene, int(tier)
            key = (*view, metric)
            require(metric in tiers[int(tier)], f"{where}: unknown or forbidden metric")
            require(key not in rows, f"{where}: duplicate interval")
            require(n == "200", f"{where}: incomplete samples")
            require(size.isascii() and size.isdigit() and 0 < int(size) < 2**64,
                    f"{where}: invalid allocation")
            require(memory.setdefault(view, int(size)) == int(size), f"{where}: inconsistent allocation")
            try:
                times = tuple(map(float, values))
            except ValueError as exc:
                raise ValueError(f"{where}: malformed time") from exc
            require(0 <= times[0] <= times[1] <= times[2] < math.inf, f"{where}: invalid percentiles")
            require(metric != "GPU Frame" or times[2] > 0, f"{where}: zero GPU Frame")
            rows[key] = times
    for scene in scenes:
        for tier, metrics in tiers.items():
            for metric in metrics:
                require((scene, tier, metric) in rows, f"{scene}/{tier}/{metric}: missing interval")
    return Campaign(meta, rows, memory)


def compatible(a, b, reason="", allow_order=False):
    """Only repeatability analysis may deliberately alternate preset order."""
    require(a.meta["schema"] == b.meta["schema"] == 1,
            "historical provenance incomplete; use two manifested runs")
    ignore = PROVENANCE | {"views"}
    if allow_order:
        ignore.add("tiers")
    for field in sorted(set(a.meta) - ignore):
        require(a.meta[field] == b.meta[field], f"incompatible {field}")
    changes = set()
    other = {(v["scene"], v["tier"]): v for v in b.meta["views"]}
    require(a.rows.keys() == b.rows.keys(), "incompatible interval coverage")
    for v in a.meta["views"]:
        w = other[v["scene"], v["tier"]]
        for field in sorted(set(v) - {"graphics"}):
            require(v[field] == w[field], f"{v['scene']}/{v['tier']}: incompatible {field}")
        for field in v["graphics"].keys() | w["graphics"].keys():
            if v["graphics"].get(field) != w["graphics"].get(field):
                changes.add(f"{v['scene']}/{v['tier']}/{field}")
    if changes:
        require(reason.strip(), f"graphics changed ({min(changes)}); supply --quality-reason")
    return sorted(changes)


def limit(metric, value, index):
    return value + max(0.10 if metric == "GPU Frame" else 0.05, MARGINS[index] * value)


def flags(a, b):
    for key, before in a.rows.items():
        for i, value in enumerate(b.rows[key]):
            bound = limit(key[2], before[i], i)
            if value > bound:
                yield f"{key} {PCTS[i]}: {value:.6g} ms exceeds {bound:.6g} ms"
    for view, ref in a.memory.items():
        if b.memory[view] > ref + MEMORY:
            yield f"{view}: device-local allocations grew by more than 16 MiB"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path, nargs="?")
    parser.add_argument("--partial", action="store_true", help="accept explicit targeted selections")
    parser.add_argument("--quality-reason", default="", help="justify a deliberate graphics change")
    args = parser.parse_args()
    try:
        base = load(args.baseline, args.partial)
        print(f"{args.baseline}: {len(base.memory)} views, {len(base.rows)} complete intervals")
        if not args.candidate:
            return 0
        candidate = load(args.candidate, args.partial)
        changes = compatible(base, candidate, args.quality_reason)
        if changes:
            print("Quality tradeoff:", args.quality_reason, *changes, sep="\n")
        warnings = list(flags(base, candidate))
    except (OSError, KeyError, TypeError, ValueError, csv.Error) as error:
        parser.error(str(error))
    for warning in warnings:
        print(warning)
    print(f"{len(warnings)} review flags")
    return int(bool(warnings))


if __name__ == "__main__":
    raise SystemExit(main())
