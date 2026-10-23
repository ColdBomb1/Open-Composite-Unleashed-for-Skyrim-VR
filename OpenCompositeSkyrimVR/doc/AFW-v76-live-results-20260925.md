# V76 results: rendering saves 3.10 ms; net saving 1.92 ms

| GPU interval | Native | Full AFW |
| --- | ---: | ---: |
| Rendering, excluding pacing | 10.6436 ms | 7.5414 ms |
| Preparation/composition | 0.0501 ms | 1.2311 ms |
| Total | 10.6937 ms | 8.7724 ms |

Gross rendering saving 3.102187 ms; added preparation 1.180916 ms;
net 1.921271 ms / 17.9664%. 512 valid timing samples, zero rejected,
31 separate work-counter frames. All three reporters pass. Native controls
drift 8.6070%, within the existing 10% rule, but close enough to materially
limit precision. This is not evidence that V76 instrumentation improved AFW.

Phase totals: native 10.2335, AFW 8.8337, AFW 8.7112, native 11.1539 ms.
AFW preparation is 1.2366 / 1.2255 ms. AFW phase quarters are
8.8690/8.8744/8.7309/8.8603 and 8.7246/8.6324/8.6800/8.8077 ms.
The native endpoints differ more than the AFW phases. Retain all samples;
do not select only the slower native endpoint or faster AFW phase.

Separate diagnostic AFW rendering spans: world about 5.16 ms inclusive,
4.20 ms exclusive; depth 0.55 ms including pacing; light projection 0.18 ms;
DeferredComposite 0.25 ms; Burley SSS 0.43 ms; shadow raymarch 0.28 ms.
Raymarch overlaps enclosing shadow/world scopes. First-person function was
not observed, which does not imply that native player rendering was absent.
Other/residual rendering is about 1.74 ms. Inclusive costs overlap and cannot
be summed. These frames include pipeline query overhead and are excluded
from the paired performance averages. CPU/GPU spans cannot be subtracted
to infer idle time. Shader invocation counts are not execution time.

All 32 installed hashes, 297 V76 evidence files and settings verified.
Both-eye specialized shader receipts and eight build-precompiled kernels
confirmed. The marker was consumed and the game stopped. Existing caught
XR teardown exception followed the completed comparison. No explicit new
visual verdict supplied. Frozen logs and all reports are retained here.

Next: test exact-output Burley scheduling changes offline against the installed
source before choosing a live candidate. Full stereo skin lighting and its
copy-back dependency remain required for hands and NPCs.

Run: tests/artifacts/v76-live-native-afw-20260925-210842/.

Follow-up: both offline Burley candidates were rejected; V76 remains installed.
See [the investigation](AFW-v77-offline-investigation-20260925.md). No new test is armed.
