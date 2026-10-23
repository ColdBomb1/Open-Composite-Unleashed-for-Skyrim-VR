"""One-shot version updates for diagnostic render attribution (no shaders)."""
from pathlib import Path
oc=Path(__file__).resolve().parents[1]
for relative in ('DrvOpenXR/XrBackend.cpp','OpenOVR/Compositor/AFWComparisonCapture.h'):
 p=oc/relative;b=p.read_bytes();assert b'V75' in b;p.write_bytes(b.replace(b'V75',b'V76'))
for relative in ('tests/afw_performance_compare_report.py','tests/afw_submission_diagnostics_report.py','tests/test_afw_performance_compare_report.py'):
 p=oc/relative;b=p.read_bytes();assert b"'V75')" in b
 b=b.replace(b"'V75')",b"'V75','V76')")
 b=b.replace(b"build=='V75'",b"build in ('V75','V76')")
 p.write_bytes(b)
