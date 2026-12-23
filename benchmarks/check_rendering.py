"""Validate and compare opt-in rendering captures. Python standard library only."""
import argparse
import csv
import json
import math
import re
import warnings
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
# 2: depth prepass before SSAO and the lit pass (issue #575).
INTERVALS[2] = {tier: names + ("Depth prepass",) for tier, names in INTERVALS[1].items()}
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


BUILD_FIELDS = {"cpu", "arch", "compiler", "compiler_version", "flags"}
DRAW_FIELDS = {"opaque_chunks", "opaque_draws", "opaque_indices", "shadow_chunks", "water_indices"}
GRAPHICS_BOOL = set("""autoExposureEnabled fxaaEnabled bloomEnabled ssaoEnabled godRaysEnabled
godRaysDynamicBoostEnabled godRaysDepthOcclusion""".split())
GRAPHICS_INT = set("shadowMapSize bloomBlurIterations ssaoDirections ssaoSteps toneMapper".split())
GRAPHICS_REAL = set("""bloomThreshold bloomIntensity ssaoRadius ssaoIntensity godRaysDensity
godRaysWeight godRaysDecay godRaysExposure godRaysDramaticBoost gamma postSaturation postContrast
filmGrain vignette underwaterStrength waterWaveStrength waterRefraction waterSpecular waterFoamStrength
waterRoughness ambientStrength diffuseIntensity moonAmbientStrength blockLightScale emissiveScale
materialSaturation materialColorBoost materialContrast""".split())
GRAPHICS = {version: GRAPHICS_BOOL | GRAPHICS_INT | GRAPHICS_REAL for version in (1, 2)}


def validate_view(view, schema):
    fields = set(VIEW)
    if schema == 2:
        fields |= DRAW_FIELDS | {"resident_chunks"}
    require(isinstance(view, dict) and set(view) == fields, "missing or unknown view field")
    scene, tier = view["scene"], view["tier"]
    require(scene in MATRICES[2], f"unknown scene {scene}")
    loc = f"{scene}/{tier}"
    require(type(tier) is int and tier in INTERVALS[1], f"{loc}: invalid tier")
    require(type(view["seed"]) is int and -(2**31) <= view["seed"] < 2**31, f"{loc}: invalid seed")
    require(type(view["radius"]) is int and view["radius"] > 0, f"{loc}: invalid radius")
    for key in {"water_draws"} | (DRAW_FIELDS if schema == 2 else set()):
        require(type(view[key]) is int and view[key] >= 0, f"{loc}: invalid {key}")
    if schema == 2:
        require(type(view["resident_chunks"]) is int and view["resident_chunks"] > 0,
                f"{loc}: invalid resident_chunks")
    for key, n in (("eye", 3), ("fog", 8), ("distance", 4)):
        v = view[key]
        require(isinstance(v, list) and len(v) == n and all(map(number, v)), f"{loc}: invalid {key}")
    near, far, shadow, cascade = view["distance"]
    # The existing cold fixture caps visibility at 128 inside its 192-block
    # full mesh range. Keep its actual settings, including in old reports.
    cold = scene == "fog_frost_dawn" and (near, far) == (192, 128)
    require((cold or 0 < near <= far) and 0 < shadow <= cascade, f"{loc}: invalid distance")
    for key in ("yaw", "pitch", "fov", "time", "day", "exposure"):
        require(number(view[key]), f"{loc}: invalid {key}")
    require(-89 <= view["pitch"] <= 89, f"{loc}: invalid pitch")
    require(0 < view["fov"] < 180, f"{loc}: invalid fov")
    require(0 <= view["day"] <= 1, f"{loc}: invalid day")
    require(view["exposure"] > 0, f"{loc}: invalid exposure")
    require(type(view["underwater"]) is bool, f"{loc}: invalid underwater")
    fixture = view["fixture"]
    pattern = scene + (r"-v[1-9][0-9]*" if schema == 1 else r"-vox1-[0-9]{1,10}")
    require(isinstance(fixture, str) and re.fullmatch(pattern, fixture), f"{loc}: invalid fixture")
    if schema == 2:
        require(int(fixture.rsplit("-", 1)[1]) < 2**32, f"{loc}: invalid fixture CRC")
    g = view["graphics"]
    require(isinstance(g, dict), f"{loc}: invalid graphics")
    require(set(g) == GRAPHICS[schema], f"{loc}: graphics fields changed {set(g) ^ GRAPHICS[schema]}")
    for field in GRAPHICS_BOOL:
        require(type(g[field]) is bool, f"{loc}: invalid {field}")
    for field in GRAPHICS_INT:
        require(type(g[field]) is int and g[field] >= 0, f"{loc}: invalid {field}")
    for field in GRAPHICS_REAL:
        require(number(g[field]), f"{loc}: invalid {field}")
    for key in ("ssaoEnabled", "fxaaEnabled"):
        require(g[key] == (tier != 0), f"{loc}: {key} conflicts with interval schema 1")
    require(not g["autoExposureEnabled"], f"{loc}: incompatible autoExposureEnabled")


@dataclass
class Campaign:
    meta: dict
    rows: dict
    memory: dict


def require(ok, message):
    if not ok:
        raise ValueError(message)


def number(value):
    return type(value) in (float, int) and -math.inf < value < math.inf


def metadata(path, partial):
    manifest = path.with_name(path.stem + "_manifest.json")
    require(manifest.is_file(), f"missing manifest {manifest}")
    m = json.loads(manifest.read_text(encoding="utf-8"))
    require(isinstance(m, dict), "invalid manifest")
    require(type(m["schema"]) is int and m["schema"] in (0, 1, 2), "unknown manifest schema")
    require(type(m["intervals"]) is int and m["intervals"] in INTERVALS, "unknown interval schema")
    require(type(m["matrix"]) is int and m["matrix"] in MATRICES, "unknown scene matrix")
    require(m["csv_crc32"] == zlib.crc32(path.read_bytes()), f"{path}: CSV fingerprint mismatch")
    require(m["extent"] in ([1920, 1080], [2560, 1440], [3440, 1440])
            and all(type(n) is int for n in m["extent"]), "invalid extent")
    if m["schema"] == 0:
        require(m["matrix"] == 1 and m["intervals"] == 1, "invalid historical contract")
        require(set(m["sources"]) == set(SCENES), "historical source map incomplete")
        return m, SCENES
    build = BUILD_FIELDS if m["schema"] == 2 else set()
    required = set(REQUIRED) | build
    require(set(m) == required, f"manifest fields changed: {set(m) ^ required}")
    for field in build:
        require(isinstance(m[field], str) and m[field].strip(), f"missing {field}")
    require(m["frames_in_flight"] == 1 and m["submission"] == "submitAndWait",
            "invalid frames_in_flight or submission")
    require(m["present"] == "offscreen" and m["percentile"] == "nearest-rank", "invalid timing protocol")
    require(all(type(t) is int for t in m["tiers"]), "invalid preset order")
    require(m["matrix"] == 2 and type(m["samples"]) is type(m["warmup"]) is int
            and m["samples"] == 200 and m["warmup"] == 30, "invalid protocol")
    require(m["tiers"] in ([0, 1, 2, 3], [3, 2, 1, 0]), "invalid preset order")
    require(not m["partial"] or partial, "targeted campaign requires --partial")
    for key in ("dirty", "validation", "partial", "save_images"):
        require(type(m[key]) is bool, f"invalid {key}")
    for key in ("campaign", "engine", "harness", "built", "build", "os", "gpu", "pack",
                "profiling", "submission", "present", "percentile", "readback"):
        require(isinstance(m[key], str) and m[key].strip(), f"missing {key}")
    for key in ("driver", "vendor", "device", "format", "generator", "pack_crc32", "frames_in_flight"):
        require(type(m[key]) is int and m[key] >= 0, f"invalid {key}")
    require(isinstance(m["views"], list) and m["views"], "empty campaign")
    names = []
    fixtures = {}
    for view in m["views"]:
        validate_view(view, m["schema"])
        require(fixtures.setdefault(view["scene"], view["fixture"]) == view["fixture"],
                f"{view['scene']}: fixture changed between tiers")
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


def provenance(meta, reason=""):
    if meta["schema"] == 0:
        return
    issues = []
    if meta["dirty"]:
        issues.append("dirty checkout")
    for field in ("engine", "harness"):
        rev = meta[field]
        if not re.fullmatch(r"[a-fA-F0-9]{7,40}", rev) or not int(rev, 16):
            issues.append(f"unknown or invalid {field} revision")
    if meta["schema"] == 2:
        for field in sorted(BUILD_FIELDS | {"build"}):
            if meta[field].strip().lower() in {"unknown", "unspecified", "unavailable"}:
                issues.append(f"unknown {field}")
    if issues:
        message = f"{meta['campaign']}: " + ", ".join(issues)
        require(reason.strip(), message + "; experimental runs require --provenance-reason")
        warnings.warn(f"Experimental only: {message}. Reason: {reason}", UserWarning)


def compatible(a, b, reason="", allow_order=False, provenance_reason=""):
    """Only repeatability analysis may deliberately alternate preset order."""
    require(a.meta["schema"] == b.meta["schema"] and a.meta["schema"] in (1, 2),
            "historical provenance incomplete or incompatible manifest schemas")
    for run in (a, b):
        provenance(run.meta, provenance_reason)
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
            if field in DRAW_FIELDS or field == "water_draws":
                if v[field] != w[field]:
                    warnings.warn(f"{v['scene']}/{v['tier']}: {field} changed {v[field]} -> {w[field]}")
                continue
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
    parser.add_argument("--provenance-reason", default="", help="label an experimental build")
    parser.add_argument("--quality-reason", default="", help="justify a deliberate graphics change")
    args = parser.parse_args()
    try:
        base = load(args.baseline, args.partial)
        print(f"{args.baseline}: {len(base.memory)} views, {len(base.rows)} complete intervals")
        if not args.candidate:
            provenance(base.meta, args.provenance_reason)
            return 0
        candidate = load(args.candidate, args.partial)
        changes = compatible(base, candidate, args.quality_reason, provenance_reason=args.provenance_reason)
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
