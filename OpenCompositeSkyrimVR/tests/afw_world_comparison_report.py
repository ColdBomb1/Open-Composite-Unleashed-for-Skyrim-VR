"""V92 native / copied / shared / shared / copied / native comparison."""
import argparse
import json
from pathlib import Path
from afw_repair_comparison_report import repair_report

def world_report(input_log, backend_log, minimum=64):
    return repair_report(input_log, backend_log, minimum, world=True)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('input',type=Path);p.add_argument('backend',type=Path);p.add_argument('--output',type=Path,required=True);a=p.parse_args()
    r=world_report(a.input.read_text(encoding='utf-8-sig'),a.backend.read_text(encoding='utf-8-sig'))
    a.output.write_text(json.dumps(r,indent=2)+'\n');print(json.dumps(r,indent=2));raise SystemExit(0 if r['validComparison'] else 1)
