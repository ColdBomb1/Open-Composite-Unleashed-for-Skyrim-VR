# V62 live results: seam and black sky persist

The user reports the same lower peripheral vertical seam and black sky during
movement/turning. The annotated bright line resembles the real eye's image-edge
post-processing being transferred into the reconstructed view. This is a useful
hypothesis, not a verified bloom diagnosis. V62's synthetic sky/border cases do
not reproduce the complete live failure. Preserve the accepted V61 moving-NPC
selection and gather rules.

Frozen run: `tests/artifacts/v62-live-seam-feedback-20260920-195302/`.
All 32 installed hashes, 259 deployment evidence files and CS settings matched.
The controller now works: installer 67800, render owner 77504; bindings_ready at
sequence 760 after backend RT hooks. There are 94 controller receipts (47 per
eye), zero stateFailures, all restored/policy true, sceneMono 396–1844. No
controller-disabling failure appears. Both-eye motion/history receipts qualify.

GPU profile remains INVALID: zero accepted frames, 688 `state_or_identity`
rejections. Query Begin now succeeds on the render owner; most rejected samples
have 24 markers. The generic rejection does not identify which endpoint or
identity requirement failed. There is no trustworthy stage-cost breakdown or
net saving percentage from this run. Do not weaken validity requirements to
accept these samples. Investigate endpoint order separately.

No stage textures were recorded in this run. Existing passive capture covers
only a lower-center 1280-square crop, missing these peripheral defects. V63
therefore records full-eye input/stage/UI provenance without changing rendering
or shader behavior. Distinguish black input color from an alpha-zero hole;
accepted black color alone does not prove an unresolved sky ray. Determine
whether the seam is already in the native/history color, introduced by pulling
or stereo filling, introduced by final spatial fill, or added during UI.
