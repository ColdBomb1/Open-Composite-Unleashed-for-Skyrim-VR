# V66 results and V67 temporary screen-space-shadow control

V66 completed four full-eye samples despite the user's approximately ten-second
controller-battery interruption. Frozen run:
`tests/artifacts/v66-live-locomotion-border-20260923-171502/`.
The copied `EdgeAudit-104544-804818718` contains 135 files, 1887753040 bytes,
verified against the original files. All 32 installed hashes, 359 deployment
evidence files and settings matched. No renderer binary changed in V66.

Actor-position differences between cached history and target are zero in the
first three samples. The fourth is (-1.321289, 4.851562, -2.051758) game units;
camera position changes by (-1.267578, 5.007812, 0.717773). The fourth is usable
locomotion evidence. The pause does not invalidate the capture. Head motion
still occurs in some samples without actor translation.

All four complete-plane/UI audits pass with zero UI mismatch pixels and zero
black clear-depth sky pixels. Baseline replay exactly reproduces all twelve
color stage images and all four depth outputs. It FAILS strict all-byte identity
because sample 3 has 38 differing RG16 motion pixels: one half-float code in X,
maximum UV difference 9.536743e-7 (0.002459 pixels at 2578 width). The other three
motion images match exactly. All 38 have world mask zero. Do not call this an
all-output exact replay or suppress the failure. Its cause is not established;
no color discrepancy accompanies it. Eight known FLOAT/UNORM UAV validation
messages remain, as in V65. No new runtime shader was built or deployed.

All four offline source-routing audits pass acceptance/preservation and native
hand RGB invariants. In sample 3's lower-right ten percent, 311998 pixels use
validated same-eye history and 19275 use spatial fill or unresolved fallback;
zero use current-eye gather, stereo scatter or native hands. Of those fill
pixels, 11202 have reconstructed donor coordinates within two pixels of the
history border; 3023 validated-history pixels also sample that border band.
The fill donor coordinates have RG16 quantization. This narrows the outer strip
to historical image/fill, but does not by itself prove bloom or establish the
producer of a bright edge. See moving-right-edge-attribution.png and routing/.

The installed settings enable Screen Space Shadows, while Screen Space GI/AO
and vendor upscaling are disabled. The installed bend_sss_gpu.hlsli substitutes
far depth for cross-eye rays and uses a border sampler outside the image. Lost
offscreen occlusion is a plausible producer of source-image edge brightening.
This is a hypothesis, not a confirmed defect in that shader. No CS source or
DLL is changed. CS repository guidance/memory were read as background; its
unrelated working changes are untouched.

V67 is a temporary diagnostic control on the same V65 backend and V62 Input.
Change only SettingsUser.json -> Screen Space Shadows -> Enable from 1 to 0,
after saving exact original bytes. Arm the existing NativeEdgeAudit.request
for four full-eye samples. AFW, world skipping, native hands/UI, NPC selection,
game-projection sky fix, and all other settings remain unchanged. Do not claim
turning off shadows is the solution or a performance improvement. Capture
readbacks invalidate benchmarking. There is no shader-cache deletion or binary
replacement. The settings file has one filesystem link only.

Next test: usual outdoor scene, about one minute of comfortable side-to-side
locomotion, then exit normally. Observe whether the outer seam disappears,
weakens, or remains. No precise head position or timing is required.

After the test, first freeze against the V67 receipt and preserve/hash the new
EdgeAudit directory. THEN RESTORE the exact backed-up SettingsUser.json bytes,
checking the current file still matches the V67 diagnostic hash before writing.
If the user changed settings meanwhile, preserve them and restore only the
Screen Space Shadows Enable field. Verify restoration against the original
V65/V66 settings hash when no unrelated changes occurred. Do not leave shadows
disabled as a workaround. Use this controlled run to decide whether to pursue
the source lighting boundary or the spatial fill; preserve the V65 sky fix.
