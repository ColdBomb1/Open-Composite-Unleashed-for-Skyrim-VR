"""Build the reviewed AFW overlay from an unmodified CSX 3.20.1 shader bundle.

This stages files only; it never changes a game installation or shader cache.
Unknown source versions and non-unique patch contexts are rejected.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re


def digest(data):
    return hashlib.sha256(data).hexdigest()


def build(stock, output):
    integration = Path(__file__).resolve().parents[1] / "shaders/CSX-3.20.1-AFW"
    manifest = json.loads((integration / "manifest.json").read_text())
    patch = (integration / "integration.patch").read_text(encoding="utf-8")
    sections = re.split(r"^--- a/", patch, flags=re.MULTILINE)[1:]
    patches = {section.splitlines()[0]: section for section in sections}
    prepared = []
    for item in manifest["files"]:
        rel = Path(item["path"])
        if rel.is_absolute() or ".." in rel.parts:
            raise ValueError("Unsafe patch path")
        original = (stock / rel).read_bytes()
        if digest(original) != item["stockSha256"]:
            raise ValueError(f"Expected unmodified CSX 3.20.1 file: {rel}")
        text = original.decode("utf-8-sig").replace("\r\n", "\n")
        for hunk in re.split(r"^@@[^\n]*\n", patches[item["path"]], flags=re.MULTILINE)[1:]:
            lines = hunk.splitlines(keepends=True)
            before = "".join(line[1:] for line in lines if line[:1] in (" ", "-"))
            after = "".join(line[1:] for line in lines if line[:1] in (" ", "+"))
            if not before or text.count(before) != 1:
                raise ValueError(f"Non-unique patch context: {rel}")
            text = text.replace(before, after, 1)
        payload = text.encode("utf-8")
        if digest(payload) != item["overlaySha256"]:
            raise ValueError(f"Unexpected patched result: {rel}")
        target = output / rel
        if target.exists() and target.read_bytes() != payload:
            raise ValueError(f"Output contains different work: {target}")
        prepared.append((target, payload))
    # Validate all inputs before publishing any output.
    for target, payload in prepared:
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(payload)
    print(f"Verified AFW overlay: {len(prepared)} CSX 3.20.1 files")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stock", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    build(args.stock, args.output)
