# V46 scene-controller live results — September 18, 2026

The engine controller was exercised, but it did **not** improve GPU cost over
V45 in the matched comparison. Do not promote this experiment as an additional
optimization or a complete one-eye frame. Its pixel-shader invocation count
increased substantially, and live visual correctness remains unconfirmed.

## GPU results

Both schedules completed. Equal weights for the mirrored blocks prevent
different asynchronous sample counts from weighting one block more heavily.
The first and last 100 ms of each block are excluded.

| Comparison | Control render | Candidate render | Saving |
|---|---:|---:|---:|
| Primary native / scene / scene / native | 10.104108 ms | 7.017688 ms | 3.086420 ms / 30.5462% |
| Matched V45 / scene / scene / V45 | 7.298116 ms | 7.340223 ms | -0.042108 ms / -0.5770% |

The primary has 532 GPU samples; the matched comparison has 798. Including
submission, primary totals are 10.153269 -> 7.060974 ms; matched totals are
7.339854 -> 7.382049 ms. The small negative matched timing difference is not
evidence of a reproducible slowdown of exactly 0.042 ms; this run demonstrates
no incremental benefit. Do not compare the earlier primary candidate timing
directly against the later matched control to claim a gain.

AFW preparation and generation remain disabled. These are gross rendering
savings with the diagnostic blank partner, not the net performance of working
AFW reconstruction. No theoretical maximum or 35% ceiling is established.

## Work and coverage

The world-scope pipeline samples in the matched comparison show:

| Metric | V45 | Scene controller | Change |
|---|---:|---:|---:|
| IA vertices | 5,572,755 | 5,556,104 | -0.2988% |
| VS invocations | 3,640,166 | 3,632,375 | -0.2140% |
| PS invocations | 49,596,588 | 64,255,519 | **+29.5563%** |
| World CPU | 1.609661 ms | 1.641692 ms | +0.032032 ms / +1.9900% |
| Qualified indexed-helper receipts | 673.71 | 627.16 | -6.9097% |

These averages weight each eye and each mirrored block equally. Pipeline
counts cover Main_RenderWorld, not the complete GPU frame. PS invocations are
work counts, not unique pixels or a proportional prediction of GPU duration.
Scene animation and ordinary sample variation also remain possible.

- Both pre-resolve and post-resolve accumulator scopes were entered once per
  sampled frame in both eyes, with zero rejected scopes.
- The matched scene blocks average about 646 and 654 qualified native-state
  updates, 727 and 728 retained updates, and 112 and 110 transitions per frame.
  Every qualified mono update has an observed indexed draw receipt.
- There are **zero live object-instanced mono receipts**. Offline tests prove
  the input-layout contract in fixtures; this scene did not demonstrate that
  the broader controller eliminated any object-instanced work.
- Deferred, Burley and shadow policies pass their existing coverage gates and
  remain constant between the V45 and scene arms.
- Primary attempt 0 restarted when the tagged PS count increased from 2006 to
  2011. Only completed attempt 1 is used. The matched comparison completed on
  attempt 0 with stable 1003 VS / 2011 PS tags.
- At 10:55:22.593 the comparison completed and released its dispatch policy.
  Subsequent rendering was native; the process was stopped before collection.

The broader entry points did not translate into materially less vertex work.
They also qualified fewer of the old indexed-helper draws and incurred much
more pixel-shader work. This is a coverage/state-handling regression to
investigate, not proof that a frame-wide selected-eye mode cannot work.
Current receipts cannot distinguish the exact contributions of draws outside
the accumulator, fallback classification, changed depth/occlusion behavior,
or a constant-buffer/state mismatch. No root cause is claimed yet.

The next implementation investigation should reconcile those missing helper
draws and the extra PS work at the engine scene/state boundary before another
headset benchmark. Audit the selected-eye constants, native stereo cache/input
layout, and target/depth state at actual draw issuance and at scope exits.
Keep the user-requested frame-wide direction; another marginal shader-family
optimization does not resolve this result. Do not blindly broaden mono to
unverified routes or treat black-partner presentation as visual certification.

## Evidence and changes after the run

Frozen evidence: `tests/artifacts/v46-live-scene-20260918/` contains the three
logs, CS settings, capture manifest, original schema-1 report, schema-2 report,
run summary and Python test output. All 20 installed file hashes match V46's
deployment manifest. No DLL, shader, cache, INI or runtime setting changed
during this analysis.

The offline report now exposes the matched pipeline/CPU comparison instead
of hiding it behind aggregate GPU timings. V46's asynchronous pipeline
receipts have no attempt field, so their attempt is verified by joining the
same sequence/eye/phase to its synchronous scene receipt. Missing/duplicate
sequences, missing/nonfinite/negative metrics and mismatched attempts are
rejected. A PS regression remains visible even when a timing comparison is
otherwise valid. 87 Python tests pass.

`report.json` has `validComparison=true`: this means its measurement and
receipt checks pass, not that V46 is faster, visually correct, or ready to ship.
