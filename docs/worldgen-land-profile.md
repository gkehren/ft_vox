# WG-J2 / #376: retain the land-rich profile

**Proposed identity decision, pending maintainer sign-off.** Keep generator 11's
land-rich distribution for v4. Do not shift sea level or continentality to bring
the historical samples into the original bands. The [closure register](worldgen-v4-final.md#105-decisions-register--2026-12-16-updated-2026-12-19)
approved the **regression bands** on 2026-12-16 (#373); it explicitly left #376
open. That approval is not sign-off on this proposal.

| Macro median (%) | Phase A objective | Fixed / held-out at closure | Accepted deviation band |
| --- | --- | --- | --- |
| Land | 55–72 | 76.3351 / 79.5868 | 72–82 |
| Ocean | 28–45 | 20.8023 / 16.8930 | 14–28 |

These are separate medians, not complements. Both cohorts miss both original
objectives. Retention preserves overland travel and the reviewed landmarks while
accepting less open ocean. Larger contiguous seas (12–40 km² versus 3–4 in v3,
§10.1 and the target fixture) address basin scale, not the share deficit.

## Review and consequences

- **Accept:** record explicit maintainer approval of the land-rich *identity*
  in #376 and link it from the target document before closing. Retain the
  original objectives and deviation statuses. This option changes no samples,
  generator version, anchor, golden or saved-world boundary.
- **Reject:** before changing generation, choose the next version and define
  compatibility for existing worlds. Compare both versions on the exact same
  32 windows (seeds, bounds, stride and cohort membership); retain the v11
  baseline separately. Check coastlines, spawn safety, river outlets and
  biome coverage. Revisit every visual anchor at its original coordinates,
  document submerged or displaced landmarks, then review replacements and
  goldens separately. Never silently substitute windows or recenter the
  quantitative comparison on newly attractive locations.

To recheck the archived gate, not to remeasure the world:

```sh
python3 tests/worldgen_analyzer.py targets tests/fixtures/worldgen-v4-baseline.json --out /tmp/land-profile.md
```
