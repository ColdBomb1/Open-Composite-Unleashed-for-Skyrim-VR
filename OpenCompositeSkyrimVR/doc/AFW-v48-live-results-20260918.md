# V48 live results — September 18

All three windows completed: native/scene timing, matched V45/scene timing,
and separate native/scene coverage diagnostics. All 20 installed hashes match;
the game was stopped for collection. No fatal observer or state failures.
Native output and compute-policy release occurred at 12:20:28.614.
Frozen evidence: `tests/artifacts/v48-live-scene-20260918-122158/`.

## Measured rendering

582 primary GPU samples, completed attempt 1 (one new PS caused a restart):

| Interval | Native | Scene controller | Reduction |
|---|---:|---:|---:|
| Render to first Submit | 10.132488 ms | 7.138070 ms | 2.994418 ms / 29.5526% |
| Render plus Submit | 10.184798 ms | 7.183724 ms | 3.001074 ms / 29.4662% |

791 matched GPU samples, completed attempt 0:

| Interval | V45 helper policy | Scene controller | Reduction |
|---|---:|---:|---:|
| Render | 7.150770 ms | 7.112788 ms | 0.037982 ms / 0.5312% |
| Render plus Submit | 7.193313 ms | 7.155680 ms | 0.037634 ms / 0.5232% |

The small matched difference is not convincing evidence of an incremental
improvement from scene-level control. These remain gross render savings with
AFW preparation and generation disabled; no complete one-eye-frame or maximum
savings claim. Do not compare the earlier V46 percentage across runs as a
controlled performance regression.

Primary pipeline work (equal phase/eye weights): IA vertices -32.5771%, VS
invocations -31.0907%, PS invocations only -0.9755%. Matched against V45:
IA -1.2825%, VS -1.0616%, **PS +29.7812%**, qualified helper receipts
656.712 -> 600.376 (-56.336/frame). World-scope CPU time 1.679026 ->
1.620255 ms (-3.50%); this is not total application CPU time.

## What the new coverage diagnostics establish

Across diagnostic phases 40/43 versus 41/42, equally weighting both eyes:

| Qualified helper-entry family | Native | Scene mono |
|---|---:|---:|
| Lighting | 522.017 | 501.721 |
| Effect | 32.842 | 1.000 |
| Water | 92.567 | 92.125 |
| Sky | 11.000 | 11.000 |

No already-qualified entry loses its draw receipt. No b7 repairs or state
failures. Outside-helper qualification is about 0.644/frame native and zero
candidate, so the previous outside-scope repair does not explain the large
missing coverage. Object-instanced mono receipts remain zero.

An entry requires a tagged shader pair, main target, and native stereo or an
active AFW mono lease. Therefore the family counts alone do not prove shaders
were replaced, geometry disappeared, or which predicate failed. They point
to a problem already present before helper entry, especially around Effect
work. V48 reports five binding entries throughout; its successful run does not
retrospectively identify V47's generic failure source.

## Next correction

Saved native code shows two direct scene-accumulator callees saving the stereo
flag, temporarily clearing it, then restoring the saved value. Holding AFW's
false flag into their entry lets them save a temporary value. If AFW releases
its lease during their work, their later restore can put false back while AFW
no longer owns the state. A standalone regression reproduces later qualified
world draws being rejected by this sequence.

V49 releases the AFW lease before these native regions save the flag and pauses
requalification until they return. This preserves scene-level control around
native-owned subregions; it does not add pass-by-pass eye suppression. Static
entry/call/return auditing and hardware/WARP tests support the correction, but
V48 has no region-entry ownership receipts. V49 must measure actual releases,
coverage recovery and matched PS/GPU work before attributing the entire loss
to this conflict. Details: [V49 native regions](AFW-v49-native-scene-regions-20260918.md).
