"""Compare test_terrain --underground exports and analyze traversability & regional diversity."""
import argparse
import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy import ndimage as nd
from scipy.sparse import csr_matrix
from scipy.sparse.csgraph import connected_components, breadth_first_order


def read(path):
    records = np.fromfile(path, np.uint8).reshape(6, 12, 12, 16, 16, 258)
    return records.transpose(0, 1, 3, 2, 4, 5).reshape(6, 192, 192, 258)


def analyze_walkability(voxels, y_min=12, y_max=47, entrance_y_max=None, column_mask=None):
    """Simplified player traversal model aligned with ft_vox PlayerController:
    - Player body 0.6 x 1.8 x 0.6 => requires 2 blocks dry air clearance (y, y+1).
    - Solid floor support required directly underneath (y - 1 != AIR/WATER/LAVA).
    - Water and lava are excluded for dry traversal.
    - Round-trip walkable graph: 4-neighbor horizontal moves with |dy| <= 1 and
      y+2 air headroom when stepping up 1 block (jumpSpeed=8.5, g=24 => 1.505m apex).
    - Directed descent graph (entrances -> deep Y<=24): allows dy in [-3, +1]
      with vertical air clearance along safe drops up to 3 blocks.

    `column_mask` (Z, X) restricts every metric to the selected columns: excluded
    columns become walls, so spatial/walkable components, denominators and the
    entrance graph can never route a path through them. Boundaries turn rooms
    that straddle the mask edge into separate components; that side effect is
    intended for regional (single-province) metrics. `None` keeps the historical
    whole-window behaviour.

    `entrance_y_max=None` derives the top of the accessibility graph from the
    exported volume: the highest occupied sample plus two rows, clamped to the
    volume bounds. Natural entrances above Y96 are therefore included, while
    empty sky is still never scanned. Pass an explicit value for diagnostics
    that must reproduce a fixed band.
    """
    Z, X, H = voxels.shape
    is_air = voxels == 1
    is_solid = (voxels != 1) & (voxels != 2) & (voxels != 3)
    if column_mask is None:
        domain = np.ones((Z, X), dtype=bool)
    else:
        domain = np.asarray(column_mask, dtype=bool)
        if domain.shape != (Z, X):
            raise ValueError(f"column_mask shape {domain.shape} does not match {(Z, X)}")
        domain = domain.copy()
    dome = domain[:, :, None]

    # Spatial 6-connected 2-high clearance over [y_min, y_max)
    air_band = is_air[:, :, y_min : y_max + 1]
    clear2 = air_band[:, :, :-1] & air_band[:, :, 1:] & dome
    sp_labels, sp_n = nd.label(clear2)
    sp_sizes = np.bincount(sp_labels.ravel())[1:]
    sp_largest = int(sp_sizes.max(initial=0))
    sp_total = int(sp_sizes.sum())

    # Symmetric round-trip walkable positions over [y_min, y_max)
    walk = (
        is_solid[:, :, y_min - 1 : y_max - 1]
        & is_air[:, :, y_min:y_max]
        & is_air[:, :, y_min + 1 : y_max + 1]
        & dome
    )
    n_walk = int(walk.sum())
    if n_walk == 0:
        return {
            "spatial_components": int(sp_n),
            "spatial_positions": sp_total,
            "spatial_largest": sp_largest,
            "spatial_share": sp_largest / max(1, sp_total),
            "walkable_positions": 0,
            "walkable_components": 0,
            "walkable_largest": 0,
            "walkable_share": 0.0,
            "walkable_horiz_span": 0.0,
            "deep_walkable": 0,
            "deep_reachable_directed": 0,
            "deep_reachable_roundtrip": 0,
            "walk_labels": np.zeros(walk.shape, dtype=np.int32),
            "spatial_labels": sp_labels,
        }

    walk_idx = np.full(walk.shape, -1, dtype=np.int32)
    walk_idx[walk] = np.arange(n_walk, dtype=np.int32)
    rows, cols = [], []
    for dz, dx in ((0, 1), (1, 0)):
        z0, z1 = 0, Z - dz
        x0, x1 = 0, X - dx
        nz0, nz1 = dz, Z
        nx0, nx1 = dx, X

        u0 = walk_idx[z0:z1, x0:x1, :]
        v0 = walk_idx[nz0:nz1, nx0:nx1, :]
        m0 = (u0 >= 0) & (v0 >= 0)
        if np.any(m0):
            rows.append(u0[m0])
            cols.append(v0[m0])

        # Step up +1 from (z,x,y) to (nz,nx,y+1): needs headroom at (z,x,y+2)
        u1 = walk_idx[z0:z1, x0:x1, :-1]
        v1 = walk_idx[nz0:nz1, nx0:nx1, 1:]
        h1 = is_air[z0:z1, x0:x1, y_min + 2 : y_max + 1]
        m1 = (u1 >= 0) & (v1 >= 0) & h1
        if np.any(m1):
            rows.append(u1[m1])
            cols.append(v1[m1])

        # Step up +1 in reverse direction (nz,nx,y) -> (z,x,y+1)
        u2 = walk_idx[nz0:nz1, nx0:nx1, :-1]
        v2 = walk_idx[z0:z1, x0:x1, 1:]
        h2 = is_air[nz0:nz1, nx0:nx1, y_min + 2 : y_max + 1]
        m2 = (u2 >= 0) & (v2 >= 0) & h2
        if np.any(m2):
            rows.append(u2[m2])
            cols.append(v2[m2])

    if rows:
        r_all = np.concatenate(rows)
        c_all = np.concatenate(cols)
        sym_r = np.concatenate([r_all, c_all])
        sym_c = np.concatenate([c_all, r_all])
        adj = csr_matrix(
            (np.ones(len(sym_r), dtype=np.int8), (sym_r, sym_c)),
            shape=(n_walk, n_walk),
        )
        w_n, w_comp = connected_components(adj, directed=False)
    else:
        w_n = n_walk
        w_comp = np.arange(n_walk, dtype=np.int32)

    w_sizes = np.bincount(w_comp)
    w_largest_id = int(np.argmax(w_sizes))
    w_largest = int(w_sizes[w_largest_id])
    wz, wx, wy = np.where(walk)
    in_best = w_comp == w_largest_id
    dx_span = int(wx[in_best].max() - wx[in_best].min())
    dz_span = int(wz[in_best].max() - wz[in_best].min())
    horiz_span = float(np.hypot(dx_span, dz_span))

    walk_labels = np.zeros(walk.shape, dtype=np.int32)
    walk_labels[walk] = w_comp + 1

    # Entrance-to-deep reachability across [y_min, ey_max)
    if entrance_y_max is None:
        # Highest occupied sample plus two rows: enough for a stance on the
        # terrain top with dry headroom, and no sky scan above it.
        occupied = np.flatnonzero(np.any(voxels != 1, axis=(0, 1)))
        ey_top = int(occupied[-1]) + 2 if occupied.size else y_min + 1
        ey_max = min(H - 2, ey_top)
    else:
        ey_max = min(H - 2, entrance_y_max)
    deep_walkable = int(walk[:, :, : max(0, 25 - y_min)].sum())
    deep_dir = 0
    deep_rt = 0
    if ey_max > 47:
        walk_full = (
            is_solid[:, :, y_min - 1 : ey_max - 1]
            & is_air[:, :, y_min:ey_max]
            & is_air[:, :, y_min + 1 : ey_max + 1]
            & dome
        )
        n_wf = int(walk_full.sum())
        if n_wf > 0:
            # Sky-exposed walkable cells at Y >= 46 (all voxels above y are dry air)
            sky_from_46 = np.ones((Z, X), dtype=bool)
            if ey_max < H:
                sky_from_46 = is_air[:, :, ey_max:].all(axis=2)
            # Reverse cumulative AND from ey_max down to y_min
            sky_col = np.empty((Z, X, ey_max - y_min), dtype=bool)
            running = sky_from_46.copy()
            for idx_y in range(ey_max - y_min - 1, -1, -1):
                running = running & is_air[:, :, y_min + idx_y]
                sky_col[:, :, idx_y] = running
            entrances_mask = walk_full & sky_col
            entrances_mask[:, :, : 46 - y_min] = False

            if np.any(entrances_mask):
                wf_idx = np.full(walk_full.shape, -1, dtype=np.int32)
                wf_idx[walk_full] = np.arange(n_wf, dtype=np.int32)
                d_rows, d_cols = [], []
                s_rows, s_cols = [], []
                for dz, dx in ((0, 1), (1, 0), (0, -1), (-1, 0)):
                    z0 = max(0, -dz)
                    z1 = min(Z, Z - dz)
                    x0 = max(0, -dx)
                    x1 = min(X, X - dx)
                    nz0, nz1 = z0 + dz, z1 + dz
                    nx0, nx1 = x0 + dx, x1 + dx

                    # Flat (dy = 0)
                    u0 = wf_idx[z0:z1, x0:x1, :]
                    v0 = wf_idx[nz0:nz1, nx0:nx1, :]
                    m0 = (u0 >= 0) & (v0 >= 0)
                    if np.any(m0):
                        d_rows.append(u0[m0])
                        d_cols.append(v0[m0])
                        s_rows.append(u0[m0])
                        s_cols.append(v0[m0])

                    # Step up +1 (headroom at source y+2)
                    u1 = wf_idx[z0:z1, x0:x1, :-1]
                    v1 = wf_idx[nz0:nz1, nx0:nx1, 1:]
                    h1 = is_air[z0:z1, x0:x1, y_min + 2 : ey_max + 1]
                    m1 = (u1 >= 0) & (v1 >= 0) & h1
                    if np.any(m1):
                        d_rows.append(u1[m1])
                        d_cols.append(v1[m1])
                        s_rows.append(u1[m1])
                        s_cols.append(v1[m1])
                        # Reverse edge for symmetric round-trip graph
                        s_rows.append(v1[m1])
                        s_cols.append(u1[m1])

                    # Safe drops dy = -1, -2, -3 (clear destination shaft y-k .. y+1)
                    for drop in (1, 2, 3):
                        ud = wf_idx[z0:z1, x0:x1, drop:]
                        vd = wf_idx[nz0:nz1, nx0:nx1, :-drop]
                        md = (ud >= 0) & (vd >= 0)
                        for extra in range(2, drop + 2):
                            md = md & is_air[nz0:nz1, nx0:nx1, y_min + extra : ey_max - drop + extra]
                        if np.any(md):
                            d_rows.append(ud[md])
                            d_cols.append(vd[md])

                seed_nodes = wf_idx[entrances_mask]
                super_src = n_wf
                deep_limit = max(0, 25 - y_min)
                wf_z, wf_x, wf_y = np.where(walk_full)
                deep_nodes = wf_y < deep_limit

                if d_rows:
                    dr = np.concatenate(d_rows + [np.full(len(seed_nodes), super_src, dtype=np.int32)])
                    dc = np.concatenate(d_cols + [seed_nodes])
                    d_adj = csr_matrix((np.ones(len(dr), dtype=np.int8), (dr, dc)), shape=(n_wf + 1, n_wf + 1))
                    order_d = breadth_first_order(d_adj, super_src, directed=True, return_predecessors=False)
                    reached_d = order_d[order_d < n_wf]
                    deep_dir = int(deep_nodes[reached_d].sum())

                if s_rows:
                    sr = np.concatenate(s_rows + [np.full(len(seed_nodes), super_src, dtype=np.int32)])
                    sc = np.concatenate(s_cols + [seed_nodes])
                    s_adj = csr_matrix((np.ones(len(sr), dtype=np.int8), (sr, sc)), shape=(n_wf + 1, n_wf + 1))
                    order_s = breadth_first_order(s_adj, super_src, directed=True, return_predecessors=False)
                    reached_s = order_s[order_s < n_wf]
                    deep_rt = int(deep_nodes[reached_s].sum())

    return {
        "spatial_components": int(sp_n),
        "spatial_positions": sp_total,
        "spatial_largest": sp_largest,
        "spatial_share": sp_largest / max(1, sp_total),
        "walkable_positions": n_walk,
        "walkable_components": int(w_n),
        "walkable_largest": w_largest,
        "walkable_share": w_largest / max(1, n_walk),
        "walkable_horiz_span": horiz_span,
        "deep_walkable": deep_walkable,
        "deep_reachable_directed": deep_dir,
        "deep_reachable_roundtrip": deep_rt,
        "walk_labels": walk_labels,
        "spatial_labels": sp_labels,
    }


def staircase(z, x0, y_top, steps, shape):
    """Solid 3-high corridor: 2-block stance clearance plus one headroom block,
    stepping down one block per column along X."""
    vol = np.zeros(shape, dtype=np.uint8)
    for i in range(steps):
        floor_y = y_top - i
        vol[z, x0 + i, floor_y + 1 : floor_y + 4] = 1
    return vol


def self_test_walkability():
    def blank():
        return np.zeros((5, 16, 64), dtype=np.uint8)

    # 1. Horizontal gallery with solid support -> walkable
    v = blank()
    v[2, 1:14, 20:22] = 1
    r = analyze_walkability(v, y_min=12, y_max=47)
    assert r["walkable_components"] == 1 and r["walk_labels"][2, 1, 20 - 12] == r["walk_labels"][2, 13, 20 - 12] > 0

    # 2. Gallery with 1-block climbable steps and headroom -> walkable
    v = blank()
    for x in range(1, 14):
        fy = 20 + max(0, (x - 4) // 2)
        v[2, x, fy : fy + 3] = 1
    r = analyze_walkability(v, y_min=12, y_max=47)
    assert r["walkable_components"] == 1 and r["walk_labels"][2, 1, 20 - 12] == r["walk_labels"][2, 13, 24 - 12] > 0

    # 3. Vertical shaft without intermediate ledges -> spatially connected, NOT round-trip walkable
    v = blank()
    v[2, 1:5, 20:22] = 1
    v[2, 5, 20:29] = 1
    v[2, 6:14, 27:29] = 1
    r = analyze_walkability(v, y_min=12, y_max=47)
    assert r["spatial_components"] == 1
    assert r["walk_labels"][2, 1, 20 - 12] != r["walk_labels"][2, 13, 27 - 12]

    # 4. Passage with 1-block headroom -> NOT walkable
    v = blank()
    v[2, 1:5, 20:22] = 1
    v[2, 5, 20] = 1
    v[2, 6:14, 20:22] = 1
    r = analyze_walkability(v, y_min=12, y_max=47)
    assert r["walk_labels"][2, 1, 20 - 12] != r["walk_labels"][2, 13, 20 - 12]

    # 5. Passage interrupted by lava -> NOT dry-walkable
    v = blank()
    v[2, 1:14, 20:22] = 1
    v[2, 6, 19:21] = 3
    r = analyze_walkability(v, y_min=12, y_max=47)
    assert r["walk_labels"][2, 1, 20 - 12] != r["walk_labels"][2, 13, 20 - 12]

    # 6. Two galleries separated by wall -> NOT connected
    v = blank()
    v[2, 1:5, 20:22] = 1
    v[2, 6:14, 20:22] = 1
    r = analyze_walkability(v, y_min=12, y_max=47)
    assert r["spatial_components"] == 2 and r["walkable_components"] == 2

    # 7. Natural entrance above Y96 with a descending staircase: the
    #    accessibility band follows the exported volume instead of Y96.
    v = np.zeros((5, 126, 160), dtype=np.uint8)
    v[2, 1, 139:160] = 1                      # sky-open shaft above the entrance
    for i in range(120):
        floor_y = 138 - i
        v[2, 1 + i, floor_y + 1 : floor_y + 4] = 1
    r = analyze_walkability(v, y_min=12, y_max=47)
    assert r["deep_walkable"] > 0, r
    assert r["deep_reachable_directed"] == r["deep_walkable"], r
    assert r["deep_reachable_roundtrip"] == r["deep_walkable"], r
    # An explicit limit keeps a fixed band and therefore misses the entrance.
    r_limited = analyze_walkability(v, y_min=12, y_max=47, entrance_y_max=96)
    assert r_limited["deep_reachable_directed"] == 0, r_limited
    assert r_limited["deep_reachable_roundtrip"] == 0, r_limited

    # 8. Three-block drop without a way back: downhill only.
    v = np.zeros((5, 126, 160), dtype=np.uint8)
    v[2, 1, 139:160] = 1                      # entrance stance at Y=139
    v[2, 2, 136:141] = 1                      # clear shaft for the 3-block drop
    for i in range(2, 121):
        floor_y = 136 - i
        v[2, 1 + i, floor_y + 1 : floor_y + 4] = 1
    r = analyze_walkability(v, y_min=12, y_max=47)
    assert r["deep_walkable"] > 0, r
    assert r["deep_reachable_directed"] == r["deep_walkable"], r
    assert r["deep_reachable_roundtrip"] == 0, r

    # 9. Continuous one-block staircase below Y96: reachable both ways.
    v = staircase(2, 1, 59, 40, (5, 50, 80))
    v[2, 1, 60:80] = 1                        # sky-open entrance shaft
    r = analyze_walkability(v, y_min=12, y_max=47)
    assert r["deep_walkable"] > 0, r
    assert r["deep_reachable_directed"] == r["deep_walkable"], r
    assert r["deep_reachable_roundtrip"] == r["deep_walkable"], r

    # 10. Vertical well 40 blocks deep: no ledge, so no route in either graph.
    v = np.zeros((5, 6, 80), dtype=np.uint8)
    v[2, 1, 60:80] = 1                        # entrance stance at Y=60
    v[2, 2, 20:61] = 1                        # open well down to a deep landing
    r = analyze_walkability(v, y_min=12, y_max=47)
    assert r["deep_walkable"] == 1, r
    assert r["deep_reachable_directed"] == 0, r
    assert r["deep_reachable_roundtrip"] == 0, r

    # 11. Descent interrupted by a solid wall; the far side is 31 blocks lower.
    v = staircase(2, 1, 59, 10, (5, 16, 80))
    v[2, 1, 60:80] = 1
    v[2, 12, 20:23] = 1                       # isolated deep landing
    r = analyze_walkability(v, y_min=12, y_max=47)
    assert r["deep_walkable"] == 1, r
    assert r["deep_reachable_directed"] == 0, r
    assert r["deep_reachable_roundtrip"] == 0, r

    # 12. Lava floods the only step down to the landing: no dry deep route.
    v = staircase(2, 1, 59, 10, (5, 16, 80))
    v[2, 1, 60:80] = 1
    v[2, 11, 20:52] = 3                       # lava column between both sides
    v[2, 12, 20:22] = 1                       # deep landing at Y=20
    r = analyze_walkability(v, y_min=12, y_max=47)
    assert r["deep_walkable"] == 1, r
    assert r["deep_reachable_directed"] == 0, r

    print("PASS: underground.py synthetic walkability fixtures (12/12)")


def self_test_regional_mask():
    """Regional domain fixtures: the mask is part of every metric it touches."""
    air = 1
    water = 2
    lava = 3

    def blank(z=5, x=16, h=64):
        return np.zeros((z, x, h), dtype=np.uint8)

    # 1. Two cavities joined only through an excluded column are two components.
    v = blank()
    v[2, 1:5, 20:22] = air
    v[2, 5, 20:22] = air                     # single-column connector
    v[2, 6:14, 20:22] = air
    mask = np.ones((5, 16), dtype=bool)
    mask[2, 5] = False
    whole = analyze_walkability(v)
    assert whole["spatial_components"] == 1 and whole["walkable_components"] == 1, whole
    split = analyze_walkability(v, column_mask=mask)
    assert split["spatial_components"] == 2, split
    assert split["walkable_components"] == 2, split
    assert split["walkable_largest"] < whole["walkable_largest"], (split, whole)

    # 2. Positions outside the mask are excluded and every denominator follows
    #    the selected columns.
    v = blank()
    v[2, 1:8, 20:22] = air
    v[2, 9:15, 20:22] = air                  # fully excluded gallery
    mask = np.ones((5, 16), dtype=bool)
    mask[2, 9:15] = False
    inside = analyze_walkability(v, column_mask=mask)
    is_air = v == air
    is_solid = (v != air) & (v != water) & (v != lava)
    band = is_air[:, :, 12:48]
    expected_clear2 = int((band[:, :, :-1] & band[:, :, 1:] & mask[:, :, None]).sum())
    expected_walk = int((is_solid[:, :, 11:46] & is_air[:, :, 12:47] &
                         is_air[:, :, 13:48] & mask[:, :, None]).sum())
    assert inside["spatial_positions"] == expected_clear2, inside
    assert inside["walkable_positions"] == expected_walk == 7, inside
    assert inside["walkable_share"] == inside["walkable_largest"] / inside["walkable_positions"]
    assert inside["spatial_share"] == inside["spatial_largest"] / inside["spatial_positions"]
    unmasked = analyze_walkability(v)
    assert unmasked["walkable_positions"] > inside["walkable_positions"], unmasked

    # 3. Chamber cores are counted only inside the domain.
    band = np.zeros((20, 20, 36), dtype=bool)
    band[1:11, 1:11, 10:26] = True           # room A: keeps a 9-core
    band[12:19, 12:19, 10:26] = True         # room B: 7 wide, no 9-core
    core_mask = np.ones((20, 20), dtype=bool)
    core_mask[:, 11:] = False
    whole9, whole7 = chamber_cores(band)
    masked9, masked7 = chamber_cores(band, core_mask)
    assert (whole9, whole7) == (1, 2), (whole9, whole7)
    assert (masked9, masked7) == (1, 1), (masked9, masked7)

    # 4. A full mask is exactly the historical whole-window analysis.
    v = staircase(2, 1, 59, 40, (5, 50, 80))
    v[2, 1, 60:80] = air
    reference = analyze_walkability(v)
    full = analyze_walkability(v, column_mask=np.ones(v.shape[:2], dtype=bool))
    for key, value in reference.items():
        if key.endswith("labels"):
            assert np.array_equal(value, full[key]), key
        else:
            assert value == full[key], (key, value, full[key])

    print("PASS: underground.py regional mask fixtures (4/4)")


def report(paths):
    counts = np.zeros((5, 9), dtype=np.int64)
    faces = np.zeros(2, dtype=np.int64)
    samples = []
    walk_samples = []
    wet = 0
    entrances = 0
    for path in paths:
        for i, data in enumerate(read(path)):
            rock = data[:, :, 1]
            voxels = data[:, :, 2:]
            z, x, y = np.where(voxels >= 4)
            np.add.at(counts, (rock[z, x], voxels[z, x, y] - 4), 1)
            counts[:, 8] += np.bincount(rock.ravel(), minlength=5)
            # Includes deep ocean columns. Exclude only the outer window rim,
            # keeping every internal chunk seam in the five-face check.
            water = voxels[1:-1, 1:-1, 1:37] == 2
            wet += water.sum()
            for neighbor in (voxels[1:-1, 1:-1, :36], voxels[2:, 1:-1, 1:37],
                             voxels[:-2, 1:-1, 1:37], voxels[1:-1, 2:, 1:37],
                             voxels[1:-1, :-2, 1:37]):
                if np.any(water & ((neighbor == 1) | (neighbor == 3))):
                    raise ValueError(f"{path} window {i} has unsupported water")
            # Fixed elevation band excludes the lava table. Count dry
            # 2-high positions, then chambers with 9-block cubic clearance.
            air = voxels[:, :, 12:48] == 1
            clearance = air[:, :, :-1] & air[:, :, 1:]
            labels, n = nd.label(clearance)
            # Require a straight open shaft to sky at Y46 and a connected
            # route to Y24. This deliberately misses winding entrances.
            sky = (voxels[:, :, 46:] == 1).all(axis=2)
            entrances += np.count_nonzero(sky & (labels[:, :, -1] != 0) &
                                          np.isin(labels[:, :, -1], labels[:, :, 12]))
            sizes = np.bincount(labels.ravel())[1:]
            chambers, m = nd.label(nd.minimum_filter(air.astype(np.uint8), 9, mode="constant"))
            volumes = np.bincount(chambers.ravel())[1:]
            largest = sizes.max(initial=0)
            samples.append((n, largest, largest / max(1, sizes.sum()), m, volumes.max(initial=0)))

            w = analyze_walkability(voxels)
            walk_samples.append((
                w["walkable_positions"],
                w["walkable_components"],
                w["walkable_largest"],
                w["walkable_share"],
                w["walkable_horiz_span"],
                w["deep_reachable_directed"],
                w["deep_reachable_roundtrip"],
                w["deep_walkable"],
                w["spatial_share"] - w["walkable_share"],
            ))
            print(path, i, *np.round(samples[-1], 3), "| walk:",
                  w["walkable_positions"], w["walkable_components"], w["walkable_largest"],
                  round(w["walkable_share"], 3), round(w["walkable_horiz_span"], 1),
                  f"deep_dir={w['deep_reachable_directed']}/{w['deep_walkable']}")
            for axis in range(3):
                changes = np.diff(air, axis=axis).swapaxes(0, axis)[:-1]
                for parity in range(2):
                    faces[parity] += changes[parity::2].sum()
    print("supported water", wet, "sky columns linked to Y24", entrances)
    print("median spatial components, largest, share, chamber cores, largest core",
          np.median(samples, axis=0))
    print("median walkable_pos, walk_comps, walk_largest, walk_share, horiz_span, deep_dir, deep_rt, deep_total, share_diff",
          np.round(np.median(walk_samples, axis=0), 3))
    print("even/odd air transitions", faces)
    print("ore blocks per chunk, final column = chunk equivalents")
    for row in [*counts, counts.sum(axis=0)]:
        print(*np.round(row[:8] * 256 / row[8], 2), row[8] / 256)


PROVINCE_NAMES = ["Sedimentary", "Granitic", "Metamorphic", "Volcanic", "Karst"]

# Minimum regional columns per window. A window below this is excluded from the
# aggregates; the geological filter is never relaxed to reach the count.
MIN_REGION_COLUMNS = 500


def read_large(path):
    with open(path, "rb") as f:
        magic = f.read(4)
        if magic != b"FTUL":
            raise ValueError(f"{path}: invalid magic {magic!r}")
        hdr = np.frombuffer(f.read(7 * 4), dtype=np.uint32)
        size, y0, y1, y2, y3, cross_z, cross_h = [int(v) for v in hdr]
        cols = np.frombuffer(f.read(size * size * 8), dtype=np.uint8).reshape(size, size, 8)
        cross = np.frombuffer(f.read(size * cross_h), dtype=np.uint8).reshape(size, cross_h)
    return {
        "size": size,
        "y_slices": [y0, y1, y2, y3],
        "cross_z": cross_z,
        "cross_h": cross_h,
        "height": cols[:, :, 0],
        "province": cols[:, :, 1],
        "slices": cols[:, :, 2:6],
        "void_band": cols[:, :, 6],
        "max_clear": cols[:, :, 7],
        "cross": cross,
    }


def _autocorr_2d_peak(field, mask):
    """Normalized zero-mean 2D autocorrelation at lags 48..192 along X and Z."""
    f = np.where(mask, field.astype(np.float64), np.nan)
    mean = np.nanmean(f)
    f = np.where(mask, f - mean, 0.0)
    var = np.sum(f * f)
    if var <= 0.0:
        return {}
    out = {}
    for lag in (48, 64, 80, 96, 112, 144, 192):
        cx = np.sum(f[:, :-lag] * f[:, lag:]) / var
        cz = np.sum(f[:-lag, :] * f[lag:, :]) / var
        out[lag] = (float(cx), float(cz))
    return out


def _passage_widths_2d(slice_2d, dry_mask):
    """2 * Euclidean distance to nearest non-air block on a horizontal slice."""
    air = (slice_2d == 1) & dry_mask
    if not np.any(air):
        return np.array([], dtype=np.float32)
    dist = nd.distance_transform_edt(slice_2d == 1)
    return (2.0 * dist[air]).astype(np.float32)


def large_report(paths, out_prefix):
    palette = np.array([[43, 48, 62], [232, 223, 199], [53, 161, 206],
                        [236, 100, 54]] + [[248, 193, 57]] * 8, np.uint8)
    prov_colors = np.array([
        [205, 140, 82],   # Sedimentary
        [185, 110, 115],  # Granitic
        [135, 148, 165],  # Metamorphic
        [95, 70, 90],     # Volcanic
        [205, 205, 185],  # Karst
    ], np.uint8)

    for idx, path in enumerate(paths):
        d = read_large(path)
        size = d["size"]
        ys = d["y_slices"]
        dry_cover = d["height"] >= 66  # >=19 blocks cover over Y=12..47
        ac_void = _autocorr_2d_peak(d["void_band"], dry_cover)
        ac_y28 = _autocorr_2d_peak((d["slices"][:, :, 1] == 1), dry_cover)
        print(f"=== Large-scale {path} ({size}x{size}, dry_cover_cols={int(dry_cover.sum())}/{size*size}) ===")
        print("  void_band autocorr (lag -> X, Z):",
              {k: (round(v[0], 4), round(v[1], 4)) for k, v in ac_void.items()})
        print("  Y28_air autocorr   (lag -> X, Z):",
              {k: (round(v[0], 4), round(v[1], 4)) for k, v in ac_y28.items()})

        # Measure horizontal straight-run vs diagonal orientation on Y=28 dry air
        air28 = (d["slices"][:, :, 1] == 1) & dry_cover
        if np.any(air28):
            h_adj = np.sum(air28[:, :-1] & air28[:, 1:])
            v_adj = np.sum(air28[:-1, :] & air28[1:, :])
            d1_adj = np.sum(air28[:-1, :-1] & air28[1:, 1:])
            d2_adj = np.sum(air28[:-1, 1:] & air28[1:, :-1])
            print(f"  Y28 adjacency H={h_adj} V={v_adj} Diag={d1_adj + d2_adj} (Diag/(H+V)={(d1_adj+d2_adj)/max(1, h_adj+v_adj):.3f})")

        print("  Province metrics (cover-controlled height>=66):")
        for pid, pname in enumerate(PROVINCE_NAMES):
            pmask = (d["province"] == pid) & dry_cover
            ncols = int(pmask.sum())
            if ncols == 0:
                continue
            void_pct = 100.0 * float(d["void_band"][pmask].sum()) / (ncols * 36.0)
            w_vals = np.concatenate([_passage_widths_2d(d["slices"][:, :, k], pmask) for k in (0, 1, 2)])
            wp50, wp90 = (np.percentile(w_vals, [50, 90]) if len(w_vals) else (0.0, 0.0))
            ch_vals = d["max_clear"][pmask]
            ch_open = ch_vals[ch_vals > 0]
            cp50, cp90, cmax = (np.percentile(ch_open, [50, 90]).tolist() + [int(ch_open.max())]
                                if len(ch_open) else [0.0, 0.0, 0])
            shafts = 100.0 * float(np.sum(ch_vals >= 10)) / ncols
            print(f"    {pname:12s} cols={ncols:7d} void={void_pct:5.2f}% width_p50/p90={wp50:4.2f}/{wp90:5.2f} "
                  f"clearH_p50/p90/max={cp50:4.1f}/{cp90:4.1f}/{cmax:2d} shafts>=10={shafts:5.2f}%")

        # Render multi-panel atlas: 4 horizontal slices + void/province map + Z=0 cross-section
        if out_prefix:
            panel_sz = 512 if size >= 1024 else size // 2
            pad = 16
            header_h = 34
            cross_draw_h = 160
            W = pad + panel_sz * 2 + pad + panel_sz + pad
            H = header_h + panel_sz * 2 + pad * 2 + cross_draw_h + pad
            # Layout: 2x2 slices on left (Y=20,28,36,48), right column top=Provinces, bottom=Void density,
            # bottom full-width = Z=0 cross-section
            img = Image.new("RGB", (W, H), "#141825")
            draw = ImageDraw.Draw(img)
            font = ImageFont.load_default(size=18)

            def paste_panel(arr_rgb, px, py, title):
                im = Image.fromarray(arr_rgb).resize((panel_sz, panel_sz), Image.Resampling.NEAREST)
                img.paste(im, (px, py))
                draw.text((px + 6, py + 4), title, font=font, fill=(240, 240, 240))

            for k, (gy, gx) in enumerate([(0, 0), (1, 0), (0, 1), (1, 1)]):
                px = pad + gx * (panel_sz + pad)
                py = header_h + gy * (panel_sz + pad)
                paste_panel(palette[d["slices"][:, :, k]], px, py, f"Y={ys[k]} ({size}x{size})")

            # Right column: Geology provinces + Void density heatmap
            rx = pad + 2 * (panel_sz + pad)
            prov_rgb = prov_colors[np.clip(d["province"], 0, 4)].copy()
            prov_rgb[~dry_cover] = (prov_rgb[~dry_cover] * 0.45).astype(np.uint8)
            paste_panel(prov_rgb, rx, header_h, "Geology Provinces (dim=ocean/low)")

            vb = np.clip(d["void_band"].astype(np.float32) / 18.0, 0.0, 1.0)
            heat = np.zeros((size, size, 3), dtype=np.uint8)
            heat[:, :, 0] = (20 + 230 * vb).astype(np.uint8)
            heat[:, :, 1] = (24 + 185 * (vb ** 1.4)).astype(np.uint8)
            heat[:, :, 2] = (37 + 90 * np.sqrt(vb)).astype(np.uint8)
            paste_panel(heat, rx, header_h + panel_sz + pad, "Underground Void Density Y12-47")

            # Cross section Z=0 at bottom (with dark label strip above)
            cy = header_h + 2 * (panel_sz + pad)
            cross_rgb = palette[d["cross"].T[::-1]]
            cross_w = W - 2 * pad
            cross_im = Image.fromarray(cross_rgb).resize((cross_w, cross_draw_h - 24), Image.Resampling.NEAREST)
            img.paste(cross_im, (pad, cy + 24))
            draw.text((pad + 4, cy + 2), f"Vertical cross-section Z=0 (Y=0..{d['cross_h']-1}, width={size})",
                      font=font, fill=(240, 240, 240))
            draw.text((pad, 6), f"Large-scale Underground Atlas ({size}x{size}, ~{size/96:.1f} periods of 96-grid) - {path}",
                      font=font, fill=(232, 223, 199))
            dest = f"{out_prefix}_{idx}.png" if len(paths) > 1 else f"{out_prefix}.png"
            img.save(dest)
            print("  saved large atlas:", dest)


def chamber_cores(air_band, column_mask=None):
    """9^3 and 7^3 clearance cores, optionally restricted to selected columns.

    Excluded columns are turned into walls before the erosion, so a room that
    straddles the mask edge yields one core per retained side.
    """
    air = air_band if column_mask is None else air_band & column_mask[:, :, None]
    air_u8 = air.astype(np.uint8)
    _, m9 = nd.label(nd.minimum_filter(air_u8, 9, mode="constant"))
    _, m7 = nd.label(nd.minimum_filter(air_u8, 7, mode="constant"))
    return int(m9), int(m7)


def provinces_report(path):
    """Analyze 15 cover-controlled windows (3 seeds x 5 provinces) from --underground-provinces.

    Every metric is evaluated on the same domain: columns whose dominant
    geology is the province under test AND whose surface height reaches 66
    blocks (>= 19 blocks of cover over Y = 12..47). A window that yields fewer
    than MIN_REGION_COLUMNS such columns is reported as insufficient and left
    out of the aggregates instead of silently relaxing the geological filter.
    """
    raw = np.fromfile(path, np.uint8).reshape(3, 5, 12, 12, 16, 16, 258)
    windows = raw.transpose(0, 1, 2, 4, 3, 5, 6).reshape(3, 5, 192, 192, 258)
    print(f"=== Cover-controlled Regional Province Metrics ({path}, 3 seeds x 5 provinces = 2,160 chunks) ===")
    print(f"    Regional domain: dominant rock == province and surface height >= 66 "
          f"(>= {MIN_REGION_COLUMNS} columns per window, else the window is excluded)")
    header = (
        f"{'Province':12s} | {'Win':>5s} | {'Cols':>6s} | {'Void%':>5s} | {'W_p50/p90':>9s} | "
        f"{'H_p50/p90/max':>13s} | {'Chamb9/7':>8s} | {'SpShare':>7s} | "
        f"{'WalkPos':>7s} | {'W_Comp':>6s} | {'W_Larg':>6s} | {'W_Share':>7s} | {'Span':>5s} | "
        f"{'Lake/256':>8s} | {'Shaft%':>6s} | {'Drop>=4%':>8s}"
    )
    print(header)
    cross_walk = []
    for pid, pname in enumerate(PROVINCE_NAMES):
        void_pcts, wp50s, wp90s = [], [], []
        hp50s, hp90s, hmaxs = [], [], []
        ch9s, ch7s, sp_shares = [], [], []
        w_poss, w_comps, w_largs, w_shares, w_spans = [], [], [], [], []
        lakes_256, shaft_pcts, drop_pcts = [], [], []
        x_poss, x_comps, x_largs, x_shares, x_spans = [], [], [], [], []
        total_cols = 0
        kept = 0

        for s_idx in range(3):
            data = windows[s_idx, pid]
            heights = data[:, :, 0]
            rock = data[:, :, 1]
            voxels = data[:, :, 2:]
            dry_mask = (heights >= 66) & (rock == pid)
            ncols = int(dry_mask.sum())
            if ncols < MIN_REGION_COLUMNS:
                print(f"    {pname}: seed slot {s_idx} excluded, only {ncols} regional "
                      f"columns (< {MIN_REGION_COLUMNS}); geological filter kept")
                continue
            kept += 1
            total_cols += ncols

            air_band = voxels[:, :, 12:48] == 1
            void_pcts.append(100.0 * float(air_band[dry_mask].sum()) / max(1, ncols * 36))

            w_samples = np.concatenate([_passage_widths_2d(voxels[:, :, y], dry_mask) for y in (20, 28, 36)])
            if len(w_samples):
                wp50s.append(float(np.percentile(w_samples, 50)))
                wp90s.append(float(np.percentile(w_samples, 90)))

            # Contiguous vertical air clearance height above solid floors in Y=12..60
            is_air60 = voxels[:, :, 12:61] == 1
            is_solid59 = (voxels[:, :, 11:60] != 1) & (voxels[:, :, 11:60] != 2) & (voxels[:, :, 11:60] != 3)
            floors = is_solid59 & is_air60
            clear_heights = []
            max_col_clear = np.zeros((192, 192), dtype=np.int32)
            zs, xs, ys = np.where(floors & dry_mask[:, :, None])
            for z, x, y in zip(zs, xs, ys):
                run = 0
                col_air = is_air60[z, x]
                while y + run < len(col_air) and col_air[y + run]:
                    run += 1
                clear_heights.append(run)
                if run > max_col_clear[z, x]:
                    max_col_clear[z, x] = run
            if clear_heights:
                ch_arr = np.array(clear_heights, dtype=np.float32)
                hp50s.append(float(np.percentile(ch_arr, 50)))
                hp90s.append(float(np.percentile(ch_arr, 90)))
                hmaxs.append(int(ch_arr.max()))
            shaft_pcts.append(100.0 * float(np.sum(max_col_clear[dry_mask] >= 10)) / max(1, ncols))

            m9, m7 = chamber_cores(air_band, dry_mask)
            ch9s.append(m9)
            ch7s.append(m7)

            # Regional topology: the mask is part of the domain, so components,
            # shares and denominators never cross a neighbouring province or an
            # under-covered column.
            w = analyze_walkability(voxels, column_mask=dry_mask)
            sp_shares.append(w["spatial_share"])
            w_poss.append(w["walkable_positions"])
            w_comps.append(w["walkable_components"])
            w_largs.append(w["walkable_largest"])
            w_shares.append(w["walkable_share"])
            w_spans.append(w["walkable_horiz_span"])

            # Window-wide (cross-province) connectivity, reported separately so
            # the two domains are never averaged together.
            w_cross = analyze_walkability(voxels)
            x_poss.append(w_cross["walkable_positions"])
            x_comps.append(w_cross["walkable_components"])
            x_largs.append(w_cross["walkable_largest"])
            x_shares.append(w_cross["walkable_share"])
            x_spans.append(w_cross["walkable_horiz_span"])

            # Underground lakes (Y=12..36 water strictly inside dry-cover columns)
            lake_water = (voxels[:, :, 12:37] == 2)[dry_mask].sum()
            lakes_256.append(float(lake_water) * 256.0 / max(1, ncols))

            # Steep drops >= 4 blocks between adjacent walkable floors. Both the
            # walkable cell and the dropped-into column must be in the domain.
            n_walk = w["walkable_positions"]
            if n_walk > 0:
                is_air = voxels == 1
                is_solid = (voxels != 1) & (voxels != 2) & (voxels != 3)
                walk3d = ((is_solid[:, :, 11:46] & is_air[:, :, 12:47] & is_air[:, :, 13:48])
                          & dry_mask[:, :, None])
                # A steep drop edge exists where walkable (z,x,y) steps onto non-walkable air/drop >= 4
                has_drop = np.zeros_like(walk3d)
                for dz, dx in ((0, 1), (0, -1), (1, 0), (-1, 0)):
                    z0, z1 = max(0, -dz), min(192, 192 - dz)
                    x0, x1 = max(0, -dx), min(192, 192 - dx)
                    nz0, nz1 = z0 + dz, z1 + dz
                    nx0, nx1 = x0 + dx, x1 + dx
                    # Neighbor is air at y, y-1, y-2, y-3 (meaning >=4 block drop)
                    deep_air = (
                        is_air[nz0:nz1, nx0:nx1, 12:47]
                        & is_air[nz0:nz1, nx0:nx1, 11:46]
                        & is_air[nz0:nz1, nx0:nx1, 10:45]
                        & is_air[nz0:nz1, nx0:nx1, 9:44]
                    ) & dry_mask[nz0:nz1, nx0:nx1, None]
                    has_drop[z0:z1, x0:x1, :] |= walk3d[z0:z1, x0:x1, :] & deep_air
                drop_pcts.append(100.0 * float(has_drop.sum()) / n_walk)

        if kept == 0:
            print(f"{pname:12s} | insufficient regional sample, province excluded")
            continue

        print(
            f"{pname:12s} | {kept:>3d}/3 | {total_cols:6d} | {np.mean(void_pcts):5.2f} | "
            f"{np.mean(wp50s):4.2f}/{np.mean(wp90s):4.2f} | "
            f"{np.mean(hp50s):4.1f}/{np.mean(hp90s):4.1f}/{max(hmaxs, default=0):3d} | "
            f"{np.mean(ch9s):4.1f}/{np.mean(ch7s):3.1f} | {np.mean(sp_shares):7.3f} | "
            f"{np.mean(w_poss):7.0f} | {np.mean(w_comps):6.0f} | {np.mean(w_largs):6.0f} | "
            f"{np.mean(w_shares):7.3f} | {np.mean(w_spans):5.1f} | "
            f"{np.mean(lakes_256):8.1f} | {np.mean(shaft_pcts):6.2f} | {np.mean(drop_pcts):8.2f}"
        )
        cross_walk.append((pname, kept, x_poss, x_comps, x_largs, x_shares, x_spans))

    if cross_walk:
        print()
        print("Cross-province connectivity (same windows, no column mask: includes")
        print("neighbouring provinces and under-covered columns; NOT a regional metric)")
        print(f"{'Province':12s} | {'Win':>5s} | {'WalkPos':>7s} | {'W_Comp':>6s} | "
              f"{'W_Larg':>6s} | {'W_Share':>7s} | {'Span':>5s}")
        for pname, kept, x_poss, x_comps, x_largs, x_shares, x_spans in cross_walk:
            print(f"{pname:12s} | {kept:>3d}/3 | {np.mean(x_poss):7.0f} | "
                  f"{np.mean(x_comps):6.0f} | {np.mean(x_largs):6.0f} | "
                  f"{np.mean(x_shares):7.3f} | {np.mean(x_spans):5.1f}")



def atlas(before, after, dest):
    palette = np.array([[43, 48, 62], [232, 223, 199], [53, 161, 206],
                        [236, 100, 54]] + [[248, 193, 57]] * 8, np.uint8)
    image = Image.new("RGB", (1224, 884), "#141825")
    draw = ImageDraw.Draw(image)
    font = ImageFont.load_default(size=20)
    for left, path, title in [(24, before, "v10"), (624, after, "v11")]:
        data = read(path)[0, :, :, 2:]
        draw.text((left, 18), title + "   /   Y 24   +   Z -21", font=font)
        for top, section in [(58, data[:, :, 24]), (652, data[75, :, :64].T[::-1])]:
            panel = Image.fromarray(palette[section])
            image.paste(panel.resize((576, panel.height * 3), Image.Resampling.NEAREST),
                        (left, top))
    draw.text((24, 852), "Seed 1337    X/Z -96 to 95    |    Cream air     Blue water     Orange lava     Gold minerals", font=font)
    image.save(dest)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", nargs="+")
    parser.add_argument("--after", nargs="+")
    parser.add_argument("--out", default="underground.png")
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--large", nargs="+")
    parser.add_argument("--large-out", default="")
    parser.add_argument("--provinces")
    args = parser.parse_args()
    if args.self_test:
        self_test_walkability()
        self_test_regional_mask()
    if args.before:
        report(args.before)
    if args.after:
        report(args.after)
    if args.before and args.after:
        atlas(args.before[0], args.after[0], args.out)
    if args.large:
        large_report(args.large, args.large_out)
    if args.provinces:
        provinces_report(args.provinces)
