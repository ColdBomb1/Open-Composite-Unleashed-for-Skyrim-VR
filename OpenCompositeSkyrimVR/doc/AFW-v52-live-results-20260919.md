# V52 live results — September 19, evening

The native player-view profiler succeeds: 48 valid traces, six per eye in each
of four blocks. The ordinary comparison, matched comparison and coverage checks
also pass. All 20 installed file hashes match the V52 deployment. Logs were
frozen with the game stopped in `tests/artifacts/v52-live-frame-20260919-231700/`.

| Untraced comparison | Baseline | Scene controller | Reduction |
|---|---:|---:|---:|
| Native versus scene: render | 9.900212 ms | 6.931241 ms | 2.968971 ms / 29.9890% |
| Native versus scene: render + Submit | 9.949059 ms | 6.974178 ms | 2.974880 ms / 29.9011% |
| V45 versus scene: render | 7.011862 ms | 6.894523 ms | 0.117340 ms / 1.6734% |
| V45 versus scene: render + Submit | 7.054673 ms | 6.938416 ms | 0.116258 ms / 1.6480% |

631 primary GPU samples from completed attempt 1 (initial shader change caused
a restart); 869 matched samples. Block means receive equal weight. Matched
world counters: IA vertices -1.2655%, VS -1.0020%, PS -0.4962%, world CPU +2.2704%.
World CPU is not total application CPU. V49 rendering policy is unchanged;
cross-run differences do not measure an additional optimization or regression.

These are gross savings with AFW preparation/generation off and the partner eye
deliberately blank. They do not establish net working-AFW performance, visual
correctness, fully single-eye rendering, or the maximum possible reduction.

## First successful early-stage measurements

Native timing ownership was acquired at 23:13:26.911 and released at
23:13:40.576 with the native interval closed. The four diagnostic blocks end
at 23:13:40.563. Allocation excludes its frame; all 48 completed traces pass
GPU validity, complete partitions, token/sequence/eye/policy joins and quotas.
No frame-scope failure or unexpected controller failure is reported.

| Exclusive diagnostic interval | Native | Scene controller |
|---|---:|---:|
| Before world, excluding separately named stages | 0.566872 ms | 0.535889 ms |
| Depth prepass | 0.526461 ms | 0.525743 ms |
| Light projection | 0.177493 ms | 0.177365 ms |
| World | 7.695104 ms | 4.772352 ms |
| After world | 4.317561 ms | 7.286260 ms |
| Entire native player-view span | 13.283535 ms | 13.297652 ms |

Each arm has 24 observations of each entered stage. Shadow-mask exclusive cost
and water are below approximately 0.000043 ms in these averages: this says only
that these measured bodies contributed negligible GPU interval in this scene.
First-person was not entered, so its cost is unknown. Coarse-mode fine-stage
zeros do not represent measured zero cost for those sub-stages.

The entire span stays near display cadence. World decreases by 2.922752 ms,
while after-world increases by 2.968699 ms. This is evidence consistent with
idle/scheduling time absorbed after world, not evidence of 7.286 ms of removable
second-eye work. It does not locate a specific wait call. Do not subtract these
diagnostic costs from the separate untraced benchmark or use them as a ceiling.

## Earlier eye ownership

Every one of the 48 player receipts has `world sequence = entry sequence + 1`.
The V51 failed-start receipts also observed identical sequence/eye at player
entry and depth entry in all four blocks. Since the isolation eye is sequence
parity, borrowing the entry eye for depth would select the opposite eye from
the subsequent world. Merely broadening the existing world scope is incorrect.
These observations do not resolve the external hook that advances the sequence.

Depth remains a concrete unreduced stage at about 0.526 ms. Its accumulator is
`34859d8`, distinct from world `34859e0`; its Utility variants also serve shared
shadow-map work. Before enabling depth suppression, establish explicit early eye
ownership across the compositor frame transition and a restricted selected-eye
Utility depth contract, preserving shared maps and every depth consumer needed
by the active eye. Half of 0.526 ms is only an arithmetic scale estimate, not
measured achievable savings; depth alone would not guarantee 35% in this run.

No runtime, shader, cache or settings changes were made after this run.
