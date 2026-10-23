# V83: in-place Burley output, offline only

The V81 inventory identified Burley's full temporary-to-MAIN copy as about
0.088 ms on instrumented frames. V80's separate sparse commit did not produce
a useful consistent gain. V83 instead changes ownership: copy original MAIN
to the temporary first, then run the original diffusion kernel with that
immutable temporary as input and MAIN as output. Pixels without diffusion
keep their original MAIN value. This eliminates full-image shader passthrough
writes without introducing a separate sparse commit. It preserves the
filtered MAIN required by cubemap capture and deferred lighting.

This is an offline prototype, not installed or integrated into the game's
resource lifecycle. The installed shader/include snapshot is in
`tests/artifacts/v83-burley-inplace/`, together with the source manifest.
The fixture compares packed R11 color and full MAIN output, including the
required copy on both paths. An active diffusion control verifies that the
test is exercising changed skin pixels, not only no-op passthrough.

Hardware and WARP debug tests each passed 66 checks and 1,997,280 exact pixels.
Diffusion changed 260,725 hardware / 260,735 WARP pixels in the negative
control. Full-size hardware tests passed 386 checks and 265,843,360 exact
pixels at the actual 5156 by 2578 stereo resolution.

The full-chain benchmark rotates native, sparse 8-wide and sparse 32-wide
variants, with 12 samples per variant for each coverage case. Costs are
mixed. At 1% coverage, native versus 8-wide is 0.299 versus 0.283 ms for one
pattern and 0.382 versus 0.366 ms for the other. At 5%, it is 0.583 versus
0.581 ms and 0.835 versus 0.857 ms. Higher-coverage stress cases also disagree.
Moving the copy earlier offsets most of the avoided writes. These synthetic
results establish pixel equivalence, not a game speedup.

Decision: keep V83 offline, with no headset test or deployment for this alone.
V82 direct coverage and V80 sparse commit also remain offline. The next
investigation measures remaining issued draw groups in one native/AFW capture
to find a larger rendering opportunity. Albedo alpha must not be reused as
a coverage flag: the installed Burley implementation consumes it as part of
diffusion scaling.
