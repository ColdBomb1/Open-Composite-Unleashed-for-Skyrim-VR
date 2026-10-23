# V80 offline experiment: sparse Burley output and commit

V80 is an offline investigation number, not a deployed build. V79 remains
installed and no new headset run is requested. No game shader, cache, DLL,
rendering setting, or quality policy changed.

The V79 profile identified about 0.444 ms in Burley and 0.461 ms across all
CopyResource calls. The prototype removes non-skin color pass-through from
the Burley shader and substitutes a masked compute commit for its full copy
back to MAIN. Both eyes keep the original skin diffusion calculations and
receive complete final color in MAIN. The private temporary is intentionally
undefined outside the active mask and is not offered to other consumers.

The final fixture uses MAIN as both the original color input and eventual
commit destination, unbinds reads before writes, and includes the entire
diffusion plus copy/commit interval. Source restoration is outside the measured
interval. Inputs use R11G11B10 color/masks, R16_UNORM depth and R10G10B10A2
albedo/normals; output uses R11G11B10. These match the captured format layout,
but the image content/constants are synthetic, not a replay of a game frame.
The diffusion radius makes dense cases much costlier than the live pass.

Final RTX 4090 paired GPU timestamp medians at 5156x2578, milliseconds:

| Distribution | Skin coverage | Original plus full copy | Sparse 8x8 plus commit | Sparse 32x8 plus commit |
| --- | ---: | ---: | ---: | ---: |
| Contiguous stripe per eye | 0% | 0.2073 | 0.1564 | 0.1540 |
| Contiguous stripe per eye | 1% | 0.2948 | 0.2466 | 0.2580 |
| Contiguous stripe per eye | 5% | 0.5842 | 0.5421 | 0.5653 |
| Contiguous stripe per eye | 25% | 3.0640 | 3.0533 | 2.8581 |
| Contiguous stripe per eye | 100% | 20.8027 | 20.9381 | 21.9413 |
| Scattered | 0% | 0.2655 | 0.2152 | 0.2380 |
| Scattered | 1% | 0.3803 | 0.3396 | 0.4945 |
| Scattered | 5% | 0.8726 | 0.8665 | 0.8778 |
| Scattered | 25% | 2.5469 | 2.6865 | 2.8584 |
| Scattered | 100% | 21.2457 | 20.6429 | 21.0694 |

Each row interleaves 12 samples per variant with rotating variant order and
two warm-up dispatches. Only compare variants within a row. The two 0% rows
also show why absolute times across sessions/coverage cases are not treated
as precise live predictions. No outlier removal is performed; disjoint or
invalid GPU timestamps fail the test.

At low coverage, 8x8 saves roughly 0.04-0.05 ms. At scattered 25% it loses
about 0.14 ms, and the wider group regresses in several cases. This does not
meet the current aim of larger, dependable savings. **Do not deploy this
prototype or spend a headset run validating it on this evidence.** Runtime
shader qualification, MAIN/temp ownership, unexpected consumers and fallback
contracts have not been integrated.

Verification:

- Exact packed-word equality for 1,997,280 pixel comparisons on hardware and
  WARP debug devices, widths 34, 66 and 5156, partial groups and both eyes.
- Final full-resolution benchmark: 265,843,360 exact pixel comparisons;
  34,805,442 reference pixels differ from unfiltered input, confirming that
  the tested diffusion path is active.
- Both coverage distributions include 0/1/5/25/100%, mixed profile classes
  and strengths. Poisoned temporary output catches unintended reads.
- No D3D debug warning/error. Original game math and packed output are compared
  on each device; no cross-vendor bit-identity claim is made.
- Release test executable built successfully. No game/runtime build needed.

Evidence: `tests/artifacts/v80-burley-sparse-commit/`, including frozen shader
includes, generated HLSL/DXBC, final sources/executable and logs. Preliminary
logs used separate immutable input and destination textures; they are retained
for provenance but are not used in the table or decision. The final aliasing
fixture replaces that arrangement and reduces the low-coverage gain estimate.
