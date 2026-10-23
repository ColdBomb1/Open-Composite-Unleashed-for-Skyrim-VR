# V112 stage completion and V113 white-color trace

V112 completed 1536 accepted offscreen consumer frames (768 per physical eye),
one menu reset, and 712 frames after re-prime. World/depth confirmed counts were
2618887 / 1894712. Deferred reduction was confirmed in all 1536 frames; native /
issued groups were 463970304 / 232243200. Original selected player Lighting draws
32890 equaled projected draws; original selected Utility prepass draws were
10752. Final receipts reported restored=1, failures=0, one pipeline COMPLETE,
one consumer COMPLETE, no STOPPED. This validates these audited work receipts,
not the displayed native partner color, full mono rendering, or GPU savings.

The user observed persistent white flashing, absent while the menu was open,
resuming for several seconds after closing it, then normal until exit. Normal
rendering is consistent with experiment cancellation at COMPLETE. The exact
first failing color boundary remains unproven. The reconstruction stays offscreen;
the native partner being presented is incomplete. Do not call this a quality pass.

Four V112 original submit captures finished at 02:53:43.901, at the initial fade.
All were almost or entirely black, with zero RGB>=250 white pixels; two were
100 percent black and the other two 99.9797 / 99.9724 percent black. They cannot
locate the reported white. The first two boundary log slots were consumed by
unaccepted startup receipts, so in-player vs post-return Submit order is still
not established. Do not convert the ordering hypothesis into a runtime fact.

Logs, matching installed/deployed hashes, four raw AFWTEX1 images, metadata,
statistics, previews and run-result are archived in
`tests/artifacts/v112-submit-boundary/run-20261001-0256`. V93 backend, V88 Input
(game and Vortex) and exact prior INI were restored and verified at
2026-10-01T02:56:50.1528891-04:00 before preparing V113.

V113 preserves V112 rendering, eye selection, skip policy and submission sealing.
It captures two matching consecutive physical-eye pairs at each of three stages:

- `before-ui`: original packed color copied at the final UI draw boundary,
  already after Skyrim postprocessing; this is not raw HDR/G-buffer color.
- `game-final`: original final color at normal game submission.
- `xr-copy`: actual swapchain color immediately before runtime release, after
  normal copy/sharpen/presentation code; local destination coordinates.

Both physical eyes are labeled real/partner from the same exact sealed receipt.
Sequences, restored state, one depth/world call and nonzero audited world/depth
work must match. Wrong ABI, eye, frame, stage or resource is rejected; a missing
stage/frame explicitly stops. Each phase saves twelve RGBA images plus metadata.
Two phases (`before-menu` and `after-menu`) total 24 bounded images. Pre-menu
sampling arms after 256 accepted gameplay frames with no menu reset yet; post-menu
sampling arms after 64 accepted re-prime frames. Each captures the next two
sequences. These counts schedule evidence only; renderer readiness still comes
from owner/context/binding/stage receipts, never a delay or count.

No GPU wait/Flush is added. Staging uses nonblocking event polling and READ maps
with DO_NOT_WAIT; asynchronous disk writers receive CPU bytes. No submitted
source is modified. Capture frames cannot represent performance. Whole-white
counts are diagnostic metadata, not a replacement for examining the images.
Reduction now ends after both capture batches are fully saved, at least 512
accepted frames and a post-menu re-prime, instead of repeating the proven
1536-frame V112 cycle. It retains the 4096 accepted-frame cap and existing 600
pending-receipt limit. A menu before the first batch explicitly stops rather than
mislabeling after-menu images as before-menu. Pending writes continue polling
after stop. There is no claimed white fix; normal after withdrawal proves none.

Accepted and pending submission logs now have separate two-entry limits, so
startup cannot consume the accepted ordering evidence. Normalizing just these
bounded logs makes AFWEngineEye.h byte-identical to the frozen V112 source.
Hash checks verify all rendering/depth/deferred/collector/consumer dependencies
are unchanged; prior pixel/scope/binding proofs are preserved and reused.

Fresh hardware and WARP checks pass for three distinct matching stage colors,
packed vs local XR crops, linear/sRGB formats, each source byte-unchanged,
per-stage white provenance, wrong ABI/frame/eye/stage rejection, bounded windows,
sequence wrap, missing stages and asynchronous completion, with no D3D warnings.
Prior submission sealing, original installed Utility/instanced tree depth/MRT
and selected player prepass tests also pass. Production Input/backend Release
builds pass. Six final-DLL configurations / twelve actual exported binding checks
pass, including native source-input readiness and null/deferred rejection, with
no VR initialization. Guarded predeploy parser/export smoke also passes.

V113 deployed at 2026-10-01T03:15:36.8016590-04:00, verified at 2026-10-01T03:17:08.004638-04:00.
Backend `f0084ca3b07c0bb6b8b1b1d19f76de7c970ce15b3bf8ab094f5c2da385ff2b57`; Input `ec347c60538bdc73e1ada2ca6dd4886ffbf2d1f58c4dd9b38bbf0931ed82c795`.
All four installed files/four request markers match; all 150 installed shader
sources and EngineEye INI remain unchanged, with no cache invalidation. Accepted
baseline rollback backups, deploy/restore scripts and all proof hashes are guarded.

Next headset test: outdoor save; keep the menu closed for about 12 seconds,
open it for about two seconds, close it, then move/turn for about 15 seconds and
quit. Three stages on each side of that menu transition are collected in one run;
white may remain until the short diagnostic ends. Compare original real/partner
color at the three matching boundaries and the accepted runtime ordering logs.
Do not judge this as displayed reconstruction or performance. First resolve or
identify the white-producing boundary, then finish eliminating retained partner
postprocessing and integrate the completed generated eye at XR. Settled,
equal-output native / accepted V93 / new completed AFW GPU comparisons remain
required. Source-only disocclusion gaps remain pending. DLSS stays deferred.
