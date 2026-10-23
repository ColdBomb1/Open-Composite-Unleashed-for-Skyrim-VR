# V82 direct coverage: offline experiment, September 26

**Correct in the tested cases, but not selected for deployment.** Reading the
original coverage texture in the final depth/hand extraction avoids an earlier
conversion pass. At the current 5156x2578 combined-eye resolution the complete
conversion/extraction comparison usually saved only about 0.03 ms, with results
from a 0.002 ms regression to a 0.060 ms saving. No game speedup is claimed and
no headset test is requested for this candidate.

The current native-player material replay writes its original pixel-shader color
into a private R11G11B10_FLOAT texture cleared to NaNs. Finite RGB identifies
written pixels, including black. A full-screen compute pass converts this into
R8_UINT coverage. At submission, the V78 fused producer reads that coverage,
compares material-boundary and current D24 depth for native-hand visibility,
and produces the current eye's R32 depth and R8 hand mask.

The offline candidate removes the R11-to-R8 conversion and tests finiteness
directly in the existing final producer. Depth comparison and outputs are
unchanged. It increases downstream coverage read bandwidth, so the earlier
conversion's isolated diagnostic time is not the achievable net saving.

`tests/AFWDirectCoverageTests.cpp` compiles the existing production ExtractShader
as its baseline and makes only the coverage input/type-test substitution for
the candidate. The baseline conversion matches production. Packed test data
includes finite channels, black, NaN/inf in each channel, D24 clear values and
depth tolerance boundaries. It changes final depth between eye submissions and
checks that processing the second eye preserves the first eye. It compares
both masks and float depth byte-for-byte and rejects debug-layer warnings/errors.

Final correctness checks:

- Hardware debug: 99,864 exact pixels, 26,106 visible pixels, 100,029 checks.
- WARP debug: the same counts; zero warning/error messages on both devices.
- Full-resolution hardware: 132,921,680 exact pixels, 18,168,543 visible pixels,
  132,949,624 checks, debug layer off for timing.

The first fixture allowed some unintended nonfinite packed channels in its
nominal finite branch. The final generator clears an exponent bit in each
channel, making that branch finite. Initial and final logs are retained; final
logs and the snapshotted source are authoritative.

| Coverage density / arrangement | Baseline ms | Direct ms | Saved ms |
|---|---:|---:|---:|
| 0% contiguous | 0.197224 | 0.199208 | -0.001984 |
| 0% scattered | 0.239538 | 0.207036 | 0.032502 |
| 1% contiguous | 0.266368 | 0.206592 | 0.059776 |
| 1% scattered | 0.217262 | 0.216746 | 0.000516 |
| 5% contiguous | 0.254380 | 0.210098 | 0.044282 |
| 5% scattered | 0.256794 | 0.228960 | 0.027834 |
| 25% contiguous | 0.245286 | 0.218472 | 0.026814 |
| 25% scattered | 0.272998 | 0.246114 | 0.026884 |
| 100% contiguous | 0.276860 | 0.251360 | 0.025500 |
| 100% scattered | 0.277952 | 0.250804 | 0.027148 |

Each standalone ABBA fixture has 24 samples per mode and eight complete-chain
repeats per sample. Timing includes conversion plus both-eye extraction for the
baseline, and both-eye direct extraction for the candidate. It excludes the
unchanged original material replay, clear, material-depth snapshot, and later
compositor. GPU elapsed intervals include submission gaps; the difference
between nominally equivalent arrangements shows why these small changes must
not be presented as a reliable game improvement.

The production lifecycle was not modified: raw-coverage sealing/ownership and
precompiled shader integration would still be required for a deployed version.
Only the standalone test and its EXCLUDE_FROM_ALL CMake target were added.
No DLL was replaced. This candidate is retained as a possible component of a
larger change, not another iteration for the user to test.

Reproduction from the Input project build directory:

```text
cmake --build build/vs --config Release --target OCUAFWDirectCoverageTests
build/vs/Release/OCUAFWDirectCoverageTests.exe --hardware
build/vs/Release/OCUAFWDirectCoverageTests.exe
build/vs/Release/OCUAFWDirectCoverageTests.exe --hardware --benchmark
```

The first two invocations enable the D3D debug layer. The last runs full-size
correctness and timings on hardware. Source/dependencies, final executable,
build/test logs and hashes are saved under `tests/artifacts/v82-direct-coverage/`.
