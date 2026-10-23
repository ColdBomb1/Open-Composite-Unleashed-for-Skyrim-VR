# V55 live results - September 20, 2026

All 26 installed hashes match; 130 frozen deployment evidence files verified.
The game was stopped before freezing logs/settings. All 48 detailed traces
(six per eye/phase) and both vegetation families pass identity, state, restore,
coverage, draw-count stability and total-work validation. The user reports no
obvious grass or tree visual problems in the rendered eye. This is observational
acceptance for this run, not exhaustive visual correctness.

| Untraced comparison | Baseline | Candidate | Reduction |
|---|---:|---:|---:|
| Native / full scene rendering | 9.981795 ms | 6.922228 ms | 3.059567 ms / 30.6515% |
| Native / full scene render + submit | 10.037111 ms | 6.966491 ms | 3.070620 ms / 30.5927% |
| V45 / full scene rendering | 7.126926 ms | 6.867696 ms | 0.259230 ms / 3.6373% |

Primary has 588 samples (121/147/200/120), after two shader/discovery restarts.
Matched has 819 samples (183/218/200/210). Means weight blocks equally. These
are gross savings with AFW preparation/generation off. No maximum or net AFW
performance claim. Cross-run V54/V55 percentages are not a matched comparison.

| Fourth-window work, equally weighted by eye/phase | Stereo vegetation | Single vegetation | Ratio |
|---|---:|---:|---:|
| Grass draws | 112.4583 | 112 | 0.995924 |
| Grass index work | 2,686,218 | 1,342,647 | 0.499828 |
| Distant-tree draws | 434.125 | 434 | 0.999712 |
| Distant-tree index work | 173,970 | 86,904 | 0.499534 |

World scene reduction is fixed in all four detailed phases; only vegetation
changes. World interval 4.856917 -> 4.748928 ms, 0.107989 ms less. Native stereo
depth is stable at 0.552753 -> 0.550455 ms. Light projection 0.175829 ->
0.176128 ms. These sparse instrumented intervals include scheduling/driver
effects and are not isolated kernel costs or guaranteed incremental net gains.
After-world absorbs scheduling time, as in V52; do not count it as removable
rendering just because it is long.

Matched world IA vertices fall another 26.7881% and VS invocations 28.3494%,
while PS invocations change only -0.5570%. World CPU increases 0.076396 ms
(+4.5556%); this is not whole-app CPU. The geometry reduction is real, but the
remaining pixel workload deserves a batched inventory before more fine-grained
suppression. Native stereo depth and its shared occlusion consumer stay intact.

Frozen evidence: tests/artifacts/v55-live-vegetation-20260920-141855/.
The analysis uses the exact frozen V55 report sources. No settings/shader/cache
changes were made for collection. Next V56 work targets remaining-world draw
and compute attribution; V55 rendering policy remains the candidate baseline.
