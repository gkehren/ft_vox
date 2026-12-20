"""Reproduce the Phase A tables from interval rows, including the repeated subset.

The generated tables live in docs/benchmarks/rendering-v2-campaigns.md (DOC
below); they moved out of docs/rendering-v2.md, which keeps only the normative
art direction, measurement rules and budgets plus pointers to this archive.
"""
import argparse
import csv
import io
import statistics
from pathlib import Path

import check_rendering as check

ROOT = Path(__file__).resolve().parents[1]
RESULTS = ROOT / "benchmarks/results"
DOC = ROOT / "docs" / "benchmarks" / "rendering-v2-campaigns.md"
SPREAD = RESULTS / "rendering-variation.csv"
SIZES = (1080, 1440, 3440)
TIERS = ("Low", "Medium", "High", "Cinematic")
SUBSET = {"dry", "mountains", "forest", "river_lake", "water_shallow_top", "sky", "cave_emissive"}
METRICS = ("GPU Frame", "Shadow", "Opaque", "Water", "Sky", "Post", "SSAO", "CPU Record")


def grid(headers, rows):
    return "\n".join("| " + " | ".join(map(str, row)) + " |"
                     for row in [headers, ["---"] * len(headers), *rows])


def overview(campaigns):
    rows = []
    for campaign in campaigns:
        extent = "×".join(map(str, campaign.meta["extent"]))
        for tier, label in enumerate(TIERS):
            frames = {s: times for (s, t, metric), times in campaign.rows.items()
                      if t == tier and metric == "GPU Frame"}
            medians = [f"{statistics.median(v):.3f}" for v in zip(*frames.values())]
            worst = max(frames, key=lambda s: frames[s][1])
            allocated = max(n for (_, t), n in campaign.memory.items() if t == tier)
            rows.append([extent, label, *medians, f"{worst} {frames[worst][1]:.3f}",
                         f"{allocated / 2**20:.1f}"])
    return grid(["Extent", "Preset", *check.PCTS, "Largest scene p95", "Max local MiB"], rows)


def detail(campaign):
    return grid(["Scene", *METRICS],
                [[scene, *(f"{campaign.rows[scene, 2, metric][0]:.3f}" for metric in METRICS)]
                 for scene in check.SCENES])


def official(directory):
    """Check that the three reference files represent one clean build and matrix."""
    campaigns = []
    ids = set()
    for size, extent in zip(SIZES, ([1920, 1080], [2560, 1440], [3440, 1440])):
        run = check.load(directory / str(size) / "baseline.csv")
        m = run.meta
        check.require(m["schema"] == 2 and m["extent"] == extent, f"{size}: wrong reference schema or size")
        check.provenance(m)
        check.require(m["build"] == "Release" and not m["validation"] and not m["save_images"]
                      and m["tiers"] == [0, 1, 2, 3], f"{size}: unexpected reference protocol")
        check.require(m["campaign"] not in ids, "reused campaign ID")
        ids.add(m["campaign"])
        if campaigns:
            first = campaigns[0].meta
            for key in sorted(set(m) - {"campaign", "csv_crc32", "extent", "views"}):
                check.require(m[key] == first[key], f"{size}: reference differs in {key}")
            for a, b in zip(first["views"], m["views"]):
                for key in sorted(set(a) - check.DRAW_FIELDS - {"water_draws"}):
                    check.require(a[key] == b[key], f"{size}/{a['scene']}: reference differs in {key}")
        campaigns.append(run)
    return campaigns


def pass_costs(campaigns):
    rows = []
    for c in campaigns:
        for tier, name in enumerate(TIERS):
            row = [c.meta["extent"][0], name]
            for metric in METRICS[1:]:
                values = [v[0] for (_, t, m), v in c.rows.items() if t == tier and m == metric]
                row.append(f"{statistics.median(values):.3f}" if values else "off")
            rows.append(row)
    return grid(["Width", "Preset", *METRICS[1:]], rows)


def spread(values, floor):
    # Report the full range, including spikes, even with zero median.
    mid = statistics.median(values)
    delta = max(values) - min(values)
    relative = f"{100 * delta / mid:.2f}" if mid else ("n/a" if delta else "0")
    return [*values, mid, min(values), max(values), relative, float(f"{floor:.12g}"),
            "review" if delta > floor else "within"]


def repeatability(directory):
    stream = io.StringIO()
    writer = csv.writer(stream, lineterminator="\n")
    writer.writerow(["width", "scene", "tier", "metric", "stat", "run1", "run2", "run3",
                     "median", "min", "max", "range_pct_median", "allowed_range", "status"])
    counts, examples, rankings = [], [], []
    ids = set()
    for size in SIZES:
        runs = [check.load(directory / f"{size}-{i}/baseline.csv", partial=True) for i in (1, 2, 3)]
        for i, run in enumerate(runs):
            check.require(run.meta["campaign"] not in ids, "duplicate repeat campaign")
            ids.add(run.meta["campaign"])
            check.require(set(s for s, _ in run.memory) == SUBSET, "unexpected repeat subset")
            check.require(run.meta["extent"] == {1080: [1920, 1080], 1440: [2560, 1440],
                                                3440: [3440, 1440]}[size], "wrong repeat extent")
            check.require(run.meta["tiers"] == ([3, 2, 1, 0] if i == 1 else [0, 1, 2, 3]),
                          "expected forward/reverse/forward")
            for key in ("engine", "harness", "built"):
                check.require(run.meta[key] == runs[0].meta[key] and not run.meta["dirty"],
                              "repeat build mismatch")
            check.compatible(runs[0], run, allow_order=True)
        width = runs[0].meta["extent"][0]
        # Compare the same seven views across tiers, never a partial vs full median.
        if size in (1080, 1440):
            for tier, index in ([(2, 1), (3, 1)] if size == 1080 else [(0, 2), (1, 2)]):
                medians = [statistics.median(run.rows[s, tier, "GPU Frame"][index] for s in SUBSET)
                           for run in runs]
                rankings.append([width, TIERS[tier], check.PCTS[index],
                                 *(f"{value:.3f}" for value in medians)])
        frame, other, memory = [0]*3, [0]*3, 0
        for key in sorted(runs[0].rows):
            scene, tier, metric = key
            for i, label in enumerate(check.PCTS):
                values = [run.rows[key][i] for run in runs]
                mid = statistics.median(values)
                result = spread(values, check.limit(metric, mid, i) - mid)
                writer.writerow([width, *key, label, *result])
                if result[-1] == "review":
                    (frame if metric == "GPU Frame" else other)[i] += 1
                if (size, scene, tier, metric, label) in (
                    (1440, "dry", 0, "GPU Frame", "p99"), (1440, "dry", 0, "Opaque", "p99"),
                    (1080, "river_lake", 2, "GPU Frame", "p95"),
                    (1080, "river_lake", 3, "GPU Frame", "p95"),
                    (1080, "mountains", 0, "GPU Frame", "p99"),
                ):
                    examples.append([width, scene, TIERS[tier], metric, label,
                                     *(f"{v:.3f}" for v in result[:4]), result[6], result[-1]])
        for key in sorted(runs[0].memory):
            result = spread([run.memory[key] for run in runs], check.MEMORY)
            writer.writerow([width, *key, "local_bytes", "bytes", *result])
            memory += result[-1] == "review"
        counts.append([width, *frame, *other, memory])
    table = grid(["Width", "Frame p50", "Frame p95", "Frame p99", "Other p50", "Other p95",
                  "Other p99", "Memory"], counts)
    examples = grid(["Width", "View", "Tier", "Metric", "Stat", "Run 1", "Run 2", "Run 3",
                     "Median", "Range %", "Decision"], examples)
    tiers = grid(["Width", "Tier", "Stat", "Run 1", "Run 2", "Run 3"], rankings)
    return (table + "\n\nSelected tails in milliseconds\n\n" + examples +
            "\n\nMedian across the seven repeated scenes in milliseconds\n\n" + tiers), stream.getvalue()


def replace_sections(text, sections):
    """Validate all markers before the caller writes anything."""
    offset = 0
    pieces = []
    for name, body in sections.items():
        begin = f"<!-- rendering:{name} -->"
        end = f"<!-- /rendering:{name} -->"
        if text.count(begin) != 1 or text.count(end) != 1:
            raise ValueError(f"missing or duplicate marker for {name}")
        start, stop = text.index(begin), text.index(end)
        if start < offset or stop < start:
            raise ValueError(f"out-of-order markers for {name}")
        pieces.extend([text[offset:start + len(begin)], "\n", body, "\n"])
        offset = stop
    return "".join(pieces) + text[offset:]


def sync_doc(path, sections, update=False):
    raw = path.read_bytes()
    text = raw.decode("utf-8")
    newline = "\r\n" if "\r\n" in text else "\n"
    expected = replace_sections(text.replace("\r\n", "\n"), sections).replace("\n", newline)
    if expected != text:
        if not update:
            raise ValueError("rendering tables drifted; run --update-doc")
        path.write_bytes(expected.encode("utf-8"))


def check_sources(campaign, results):
    """Match every published metric to its original run, including renamed views."""
    sources = campaign.meta["sources"]
    cache = {}
    for scene, source in sources.items():
        name = source["run"]
        if name == "final1080":
            # The entire published file is that run.
            check.require(campaign.meta["extent"] == [1920, 1080], "unexpected final1080 run")
            check.require(source["scene"] == scene, f"invalid final1080 source mapping for {scene}")
            continue
        if name not in cache:
            with (results / "rendering-history" / f"{name}.csv").open(newline="") as stream:
                cache[name] = list(csv.DictReader(stream))
        matched = set()
        for row in cache[name]:
            if row["scene"] != source["scene"]:
                continue
            key = scene, int(row["tier"]), row["metric"]
            check.require([int(row["width"]), int(row["height"])] == campaign.meta["extent"]
                          and row["n"] == "200"
                          and int(row["local_bytes"]) == campaign.memory[key[:2]]
                          and tuple(float(row[p]) for p in check.PCTS) == campaign.rows[key],
                          f"retake mismatch: {name} {key}")
            matched.add(key)
        check.require(matched == {k for k in campaign.rows if k[0] == scene},
                      f"missing source rows for {scene}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--check", action="store_true")
    mode.add_argument("--update-doc", action="store_true")
    mode.add_argument("--write-data", action="store_true")
    args = parser.parse_args()
    historical = [check.load(RESULTS / f"rendering-v2-{size}.csv") for size in SIZES]
    for campaign in historical:
        check_sources(campaign, RESULTS)
    table, data = repeatability(RESULTS / "repeat")
    if args.write_data:
        SPREAD.write_bytes(data.encode("utf-8"))
        return
    check.require(SPREAD.read_text(encoding="utf-8") == data, "variation CSV drifted; run --write-data")
    controls = official(RESULTS / "reference")
    sync_doc(DOC, {"reference": overview(controls), "passes": pass_costs(controls),
                   "overview": overview(historical), "detail": detail(historical[-1]),
                   "repeats": table}, args.update_doc)


if __name__ == "__main__":
    main()
