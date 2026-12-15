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


def analyze_walkability(voxels, y_min=12, y_max=47, entrance_y_max=96):
    """Simplified player traversal model aligned with ft_vox PlayerController:
    - Player body 0.6 x 1.8 x 0.6 => requires 2 blocks dry air clearance (y, y+1).
    - Solid floor support required directly underneath (y - 1 != AIR/WATER/LAVA).
    - Water and lava are excluded for dry traversal.
    - Round-trip walkable graph: 4-neighbor horizontal moves with |dy| <= 1 and
      y+2 air headroom when stepping up 1 block (jumpSpeed=8.5, g=24 => 1.505m apex).
    - Directed descent graph (entrances -> deep Y<=24): allows dy in [-3, +1]
      with vertical air clearance along safe drops up to 3 blocks.
    """
    Z, X, H = voxels.shape
    is_air = voxels == 1
    is_solid = (voxels != 1) & (voxels != 2) & (voxels != 3)

    # Spatial 6-connected 2-high clearance over [y_min, y_max)
    air_band = is_air[:, :, y_min : y_max + 1]
    clear2 = air_band[:, :, :-1] & air_band[:, :, 1:]
    sp_labels, sp_n = nd.label(clear2)
    sp_sizes = np.bincount(sp_labels.ravel())[1:]
    sp_largest = int(sp_sizes.max(initial=0))
    sp_total = int(sp_sizes.sum())

    # Symmetric round-trip walkable positions over [y_min, y_max)
    walk = (
        is_solid[:, :, y_min - 1 : y_max - 1]
        & is_air[:, :, y_min:y_max]
        & is_air[:, :, y_min + 1 : y_max + 1]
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
    ey_max = min(H - 2, entrance_y_max)
    deep_walkable = int(walk[:, :, : max(0, 25 - y_min)].sum())
    deep_dir = 0
    deep_rt = 0
    if ey_max > 47:
        walk_full = (
            is_solid[:, :, y_min - 1 : ey_max - 1]
            & is_air[:, :, y_min:ey_max]
            & is_air[:, :, y_min + 1 : ey_max + 1]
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

    print("PASS: underground.py synthetic walkability fixtures (6/6)")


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


def provinces_report(path):
    """Analyze 15 cover-controlled windows (3 seeds x 5 provinces) from --underground-provinces."""
    raw = np.fromfile(path, np.uint8).reshape(3, 5, 12, 12, 16, 16, 258)
    windows = raw.transpose(0, 1, 2, 4, 3, 5, 6).reshape(3, 5, 192, 192, 258)
    print(f"=== Cover-controlled Regional Province Metrics ({path}, 3 seeds x 5 provinces = 2,160 chunks) ===")
    header = (
        f"{'Province':12s} | {'Cols':>6s} | {'Void%':>5s} | {'W_p50/p90':>9s} | "
        f"{'H_p50/p90/max':>13s} | {'Chamb9/7':>8s} | {'SpShare':>7s} | "
        f"{'WalkPos':>7s} | {'W_Comp':>6s} | {'W_Larg':>6s} | {'W_Share':>7s} | {'Span':>5s} | "
        f"{'Lake/256':>8s} | {'Shaft%':>6s} | {'Drop>=4%':>8s}"
    )
    print(header)
    for pid, pname in enumerate(PROVINCE_NAMES):
        void_pcts, wp50s, wp90s = [], [], []
        hp50s, hp90s, hmaxs = [], [], []
        ch9s, ch7s, sp_shares = [], [], []
        w_poss, w_comps, w_largs, w_shares, w_spans = [], [], [], [], []
        lakes_256, shaft_pcts, drop_pcts = [], [], []
        total_cols = 0

        for s_idx in range(3):
            data = windows[s_idx, pid]
            heights = data[:, :, 0]
            rock = data[:, :, 1]
            voxels = data[:, :, 2:]
            dry_mask = (heights >= 66) & (rock == pid)
            if int(dry_mask.sum()) < 500:
                dry_mask = heights >= 64
            ncols = int(dry_mask.sum())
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

            _, m9 = nd.label(nd.minimum_filter(air_band.astype(np.uint8), 9, mode="constant"))
            _, m7 = nd.label(nd.minimum_filter(air_band.astype(np.uint8), 7, mode="constant"))
            ch9s.append(m9)
            ch7s.append(m7)

            w = analyze_walkability(voxels)
            sp_shares.append(w["spatial_share"])
            w_poss.append(w["walkable_positions"])
            w_comps.append(w["walkable_components"])
            w_largs.append(w["walkable_largest"])
            w_shares.append(w["walkable_share"])
            w_spans.append(w["walkable_horiz_span"])

            # Underground lakes (Y=12..36 water strictly inside dry-cover columns)
            lake_water = (voxels[:, :, 12:37] == 2)[dry_mask].sum()
            lakes_256.append(float(lake_water) * 256.0 / max(1, ncols))

            # Steep drops >= 4 blocks between adjacent walkable floors
            walk_y = np.where(w["walk_labels"] > 0)
            floor_map = np.full((192, 192), -1, dtype=np.int32)
            # Highest walkable floor per column in band to sample edge drops
            walk_mask = w["walk_labels"] > 0
            n_walk = int(walk_mask.sum())
            if n_walk > 0:
                # Count walkable cells that have an adjacent column drop >= 4
                is_air = voxels == 1
                is_solid = (voxels != 1) & (voxels != 2) & (voxels != 3)
                walk3d = (is_solid[:, :, 11:46] & is_air[:, :, 12:47] & is_air[:, :, 13:48])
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
                    )
                    has_drop[z0:z1, x0:x1, :] |= walk3d[z0:z1, x0:x1, :] & deep_air
                drop_pcts.append(100.0 * float(has_drop.sum()) / n_walk)

        print(
            f"{pname:12s} | {total_cols:6d} | {np.mean(void_pcts):5.2f} | "
            f"{np.mean(wp50s):4.2f}/{np.mean(wp90s):4.2f} | "
            f"{np.mean(hp50s):4.1f}/{np.mean(hp90s):4.1f}/{max(hmaxs, default=0):3d} | "
            f"{np.mean(ch9s):4.1f}/{np.mean(ch7s):3.1f} | {np.mean(sp_shares):7.3f} | "
            f"{np.mean(w_poss):7.0f} | {np.mean(w_comps):6.0f} | {np.mean(w_largs):6.0f} | "
            f"{np.mean(w_shares):7.3f} | {np.mean(w_spans):5.1f} | "
            f"{np.mean(lakes_256):8.1f} | {np.mean(shaft_pcts):6.2f} | {np.mean(drop_pcts):8.2f}"
        )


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
