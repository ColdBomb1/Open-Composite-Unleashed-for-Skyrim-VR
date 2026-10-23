# V66 diagnostic: remaining locomotion edge seam on V65

User feedback confirms V65 fixes black sky and mostly fixes thumbstick-turn
quality. A narrow bright seam remains at the outer edge during locomotion.
The user suspects post-processing at the previous image's edge travels inward
with that image. This is plausible, but bloom has not been established as the
producer. Keep the accepted sky, NPC, hands/UI and rendering-reduction behavior.

The completed V65 run is frozen at
`tests/artifacts/v65-live-locomotion-seam-20260923-060552/`.
All 32 installed hashes, 334 deployment evidence files and CS settings match.
Both eyes logged gameProjection=1 and infinite depth 1.000036716. This run had
no texture capture armed. The supplied screenshot is copied into
`tests/artifacts/v66-history-border/` with a SHA-256 receipt.

Source inspection confirms validated history uses cached post-processed color.
After history and current-eye coverage fail, CSNativeHands first tries the
nearest hand-free, depth-constrained history border texel, then a bounded
spatial search. This can stretch source edge color across newly exposed strips.
It cannot reconstruct scene detail invisible in both available images.

The new offline afw_edge_source_audit.py separates validated history from the
current-eye gather using GPU replay diagnostics, then identifies stereo fill
and native-hand ownership. It validates acceptance and preservation across
stages before reporting routes. The border-donor map distinguishes transported
history edges from spatial fill; fill UV derived from RG16 motion is approximate.
Black fill may be a real black donor or unresolved. This is source attribution,
not a visual quality score or proof of a particular post-process.

All four existing V64 captures replayed with V65 pass those routing checks.
In sample 0's lower-left ten percent, 131455 pixels use spatial fill and 201107
use history; none use current-eye gather, scatter or hands. In sample 1's
lower-right ten percent, those counts are 139887 and 191386. Most fill donors
are within two source pixels of the border (130579 and 138354 respectively).
These captures contain large turns and establish the edge-fill behavior, not
the cause of the new locomotion-only screenshot seam. No runtime change is
justified by that attribution alone.

V66 is a capture setup, not a new renderer build. Arm the already-tested passive
NativeEdgeAudit.request before launch, retaining the V65 backend, V62 Input,
all settings and shader caches. The marker selects four complete full-eye
samples at 10/12/35/37 seconds after native/history-first eligibility. It consumes
itself and requests no additional native world rendering. About 1.8 GiB is
captured. Readbacks perturb timing, so do not use this run as a benchmark.

Next run: load the usual outdoor scene and make comfortable repeated sideways
passes for about a minute with buildings/ground near the view edges. Favor
locomotion; there is no need to hold the head perfectly still, chase an NPC,
or hit exact timestamps. Exit normally and report completion.

Afterward, freeze logs using capture_afw_run.py with the v66-history-border
receipt, preserve/hash the new EdgeAudit directory, run the complete-plane/UI
contract audit, and replay the captured shaders exactly with --diagnose. Run
afw_edge_source_audit.py on each sample/replay pair. Compare the line against
route boundaries, transported history border taps, and source edge RGB before
choosing any runtime repair. Preserve V65's sky fix and the NPC fixtures.
