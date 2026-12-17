"""Phase I. Verify three complete pairs per extent and report Phase A margins.

The input directory contains SIZE-ROUND-{a,i}/baseline{.csv,_manifest.json}.
Use extracted originals, never rounded tables. All times are milliseconds.
"""
import argparse
import csv
from pathlib import Path
from statistics import median

import check_rendering as contract

EXTENTS = {"1080": [1920, 1080], "1440": [2560, 1440], "3440": [3440, 1440]}


def match(a, b):
    """Allow only documented renderer outputs to differ between A and I."""
    for key in a.meta.keys() - contract.PROVENANCE - {"views"}:
        contract.require(a.meta[key] == b.meta[key], f"changed {key}")
    medium = {v["scene"]: v["graphics"] for v in a.meta["views"] if v["tier"] == 1}
    for v, w in zip(a.meta["views"], b.meta["views"], strict=True):
        label = f"{v['scene']}/{v['tier']}"
        for key in v.keys() - {"fog", "shadow_chunks", "graphics"}:
            contract.require(v[key] == w[key], f"{label}: changed {key}")
        # Phase E writes the sampled fog layer into the manifest. Phase B
        # corrected caster coverage. Neither is an input to the camera path.
        for key, value in v["graphics"].items():
            current = w["graphics"][key]
            if key in ("postContrast", "postSaturation") and v["tier"] >= 2:
                # Phase H unified High and Cinematic with Medium.
                expected = medium[v["scene"]][key]
                contract.require(current == expected, f"{label}: unexpected {key}")
            else:
                contract.require(value == current, f"{label}: changed {key}")


def aggregate(runs):
    """Take medians of the three per-run percentiles, never pool samples."""
    first = runs[0]
    for run in runs[1:]:
        contract.require(run.meta["views"] == first.meta["views"], "repeat view drift")
        contract.compatible(first, run)
    return contract.Campaign(
        first.meta,
        {k: tuple(map(median, zip(*(r.rows[k] for r in runs)))) for k in first.rows},
        {k: median(r.memory[k] for r in runs) for k in first.memory},
    )


def compare(root):
    campaigns = set()
    revisions = {}
    host = None
    views = {}
    for size, extent in EXTENTS.items():
        sides = []
        for side in "ai":
            runs = []
            for index in range(1, 4):
                path = root / f"{size}-{index}-{side}" / "baseline.csv"
                run = contract.load(path)
                m = run.meta
                contract.require(m["schema"] == 2 and m["extent"] == extent and not m["validation"]
                                 and m["build"] == "Release" and not m["save_images"]
                                 and m["tiers"] == list(range(4)), f"{path}: wrong protocol")
                contract.provenance(m)
                contract.require(m["campaign"] not in campaigns, f"{path}: duplicate campaign")
                campaigns.add(m["campaign"])
                rev = revisions.setdefault(side, m["engine"])
                contract.require(rev == m["engine"] == m["harness"], f"{path}: revision mismatch")
                identity = {k: v for k, v in m.items()
                            if k not in contract.PROVENANCE | {"views", "extent"}}
                if host is None:
                    host = identity
                contract.require(host == identity, f"{path}: host or protocol drift")
                # Ultrawide sees additional chunks. Compare visibility counts
                # within each extent, and all other camera inputs across extents.
                visible = {"water_draws", "opaque_chunks", "opaque_draws", "opaque_indices", "water_indices"}
                fixed = [{k: v for k, v in view.items() if k not in visible} for view in m["views"]]
                contract.require(views.setdefault(side, fixed) == fixed, f"{path}: view drift across extents")
                runs.append(run)
            sides.append(aggregate(runs))
        a, b = sides
        contract.require(revisions["a"] != revisions["i"], "identical renderer revisions")
        match(a, b)
        for key, before in a.rows.items():
            after = b.rows[key]
            flags = [p for i, p in enumerate(contract.PCTS)
                     if after[i] > contract.limit(key[2], before[i], i)]
            old, new = a.memory[key[:2]], b.memory[key[:2]]
            if key[2] == "GPU Frame" and new - old > contract.MEMORY:
                flags.append("memory")
            yield (*extent, *key, *before, *after, old, new, " ".join(flags))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    rows = list(compare(args.root))
    with args.output.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow("width height scene tier metric a50 a95 a99 i50 i95 i99 a_bytes i_bytes review".split())
        writer.writerows(rows)
    print(f"{len(rows)} intervals, {sum(bool(r[-1]) for r in rows)} require review")
