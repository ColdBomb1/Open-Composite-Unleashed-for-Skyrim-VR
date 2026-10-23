# V53 live results — September 20, 2026

All 48 early-eye traces passed, six per eye per phase. Reserve, depth, compositor advance, world and release agree: one advance, one depth and one world per native player token. All 20 installed file hashes match the deployment; the game exited before collection.

630 primary samples: native 9.773019 -> scene 6.845083 ms, 2.927937 ms / **29.9594% gross rendering savings**. 808 matched samples: V45 6.925439 -> scene 6.772138 ms, 0.153300 ms / 2.2136%. V49 reduction policy is unchanged. These are not net AFW gains, a ceiling, or an improvement attributable to V53. Preparation/generation remain disabled.

The depth audit has 21 stable patterns, all represented in every sampled frame, without overflow or suppression. Main depth is 5156x2578, D24S8, no color targets, depth write enabled and LESS_EQUAL. The two 1289x644 auxiliary patterns must remain native. Cached DXBC fingerprints identify the non-Utility groups as DistantTree depth (20,806 draws) and RunGrass depth (5,271 draws); Utility covers the remaining main-depth draws. Cache matches are identity evidence, not permission to alter all family permutations. Utility also renders shared shadow maps. Grass owns b7 and cannot use the existing selected-eye constant contract unchanged.

The early controller is now qualified for a restricted implementation experiment. Depth needs a dedicated reflected shader contract, main-target/state guards, null-PS support, native instance/layout control, and balanced restoration. The reserved eye must agree with subsequent world/submission policy. V53 diagnostic GPU stages include audit overhead; use V52 for the clean coarse baseline.

Frozen evidence: `tests/artifacts/v53-live-early-20260920-025803/`. See early-report.json for full validation and per-pattern data, capture-manifest.json for installed/source hashes, and cache-shader-identities.json for exact cached bytecode matches.
