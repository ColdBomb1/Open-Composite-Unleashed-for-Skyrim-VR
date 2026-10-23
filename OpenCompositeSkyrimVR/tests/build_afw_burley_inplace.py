"""Prepare the V83 immutable-input/in-place-output offline Burley fixture."""
from pathlib import Path
import argparse
from build_afw_burley_commit import prepare

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('installed', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    # Same installed shader/include snapshot and no-passthrough shader as V80.
    # V83 changes resource ownership/order, not the filtering arithmetic.
    prepare(args.installed, args.output)
