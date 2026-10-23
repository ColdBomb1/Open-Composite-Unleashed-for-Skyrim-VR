# V75: specialize the native-world shader and defer source-body classification

V74 measured native 10.0871 ms versus full AFW 8.7129 ms: 1.3742 ms net
saving (13.62%), with 2.5896 ms gross rendering saving. Its AFW quarter means
were steady, consistent with the user's previously observed 8.8 ms. This does
not invalidate the protocol-valid unfavorable V73 repeat or prove a cause for
the discrepancy. See AFW-v74-live-results-20260924.md.

V75 applies two shader optimizations together:

- The retained-depth/native-world path gets a dedicated CSNativeWorld entry.
  It and CSMain call the same WriteNativeWorld function. CPU selection exactly
  matches the existing HLSL predicate: both native flags > 0.5 and debug < 0.5.
  Every legacy/debug case retains CSMain. The new entry uses 11 DXBC temporary
  registers versus 20 in CSMain, with the same inputs and dispatch dimensions.
- CSDepth rejects destinations already covered by validated history before
  classifying the source hand/body neighbourhood. Both predicates read stable
  inputs; this dispatch only writes atomic winners, never the coverage image.
  The same source pixels remain eligible; no ownership rule is relaxed.

No pass or effect is removed. Menus, hands, NPC motion, clear sky, the V68
history-color border exclusion, render suppression and sampling rules remain.
The general warp binary is byte-identical to V74. Among the original seven
shader binaries, only stereo_depth changes; native_world is the eighth entry.
All eight ship precompiled, with the existing dependency/hash cache behavior.
Game shader caches and visual settings are unchanged. Input remains V72.

Validation:

- Eight saved 2578x2578 GPU captures, both eyes: 319,012,032 exact comparisons
  of history color, atomic depth winners, stereo color, final color/depth/MV.
- Production paired replay, 24 balanced rounds of 64 complete four-kernel
  pipelines: mean capture medians 0.663202 -> 0.636575 ms (0.026627 ms, 4.01%).
  All eight capture medians improve. These are standalone fixture timings,
  not a live net saving or an estimate of game FPS. Earlier candidates retained
  in v75-stereo-rejection-investigation; the production run is authoritative.
- Hardware and WARP: both CSMain and CSNativeWorld pass moving-history and
  sky/border regression oracles; native-hand/legacy tests also pass. 341,932
  quality checks per device plus 532 runtime timer/ABBA checks per device.
- All eight shipped shaders match release compilation exactly and create
  successfully on hardware and WARP debug devices. 55 Python tests pass.
- Existing V69/V71/V72/V73/V74 performance reports reproduce exactly, including
  rejected and unfavorable runs. V74 diagnostics also reproduce exactly.

The live V75 ABBA comparison preserves the V74 measurement protocol: 64
qualified transition frames excluded, 128 native samples per phase, 64 per-eye
AFW samples per phase, unchanged 10% native-control drift limit. Counter frames
remain separate from timings; logs remain deferred until measurements drain.
Two one-time shader-selection receipts confirm specialization for both eyes;
the V75 reporter rejects comparisons missing either receipt.

Next test: usual outdoor save, roughly steady viewpoint for about 90 seconds
without menus/reloads, then exit. Both eyes stay visible and normal AFW resumes
after the comparison. Check movement/menus afterward if convenient. Capture
with tests/capture_afw_run.py using v75-native-world-specialization, label
native-afw; run both performance and submission diagnostic reporters. Live
performance and visual confirmation remain pending.
