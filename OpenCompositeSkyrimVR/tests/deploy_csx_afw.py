"""Deploy a verified CSX AFW shader overlay and prepare an AFW test profile.

Backs up every changed file and moves caches intact. No binaries are replaced.
The companion profiler is disabled; captures and diagnostics are not enabled.
"""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def closed():
    result = subprocess.run(["powershell", "-NoProfile", "-Command",
                             "if (Get-Process SkyrimVR -ErrorAction SilentlyContinue) {exit 1}"],
                            capture_output=True)
    if result.returncode:
        raise RuntimeError("Close Skyrim VR before deploying")


def replace_bytes(target, data):
    target.parent.mkdir(parents=True, exist_ok=True)
    temporary = target.with_name(target.name + ".afw-deploy-tmp")
    if temporary.exists():
        raise RuntimeError(f"Unexpected temporary file: {temporary}")
    temporary.write_bytes(data)
    os.replace(temporary, target)


def config(path, changes):
    text = path.read_bytes().decode("utf-8-sig")
    for key, value in changes.items():
        pattern = rf"(?m)^{re.escape(key)}=[^\r\n]*"
        if len(re.findall(pattern, text)) != 1:
            raise ValueError(f"Expected exactly one {key} in {path}")
        text = re.sub(pattern, f"{key}={value}", text)
    return text.encode("utf-8")


def deploy(game, mods, overlay, backup):
    closed()
    if backup.exists():
        raise ValueError("Backup already exists; do not overwrite a checkpoint")
    data = game / "Data"
    cs = mods / "cs-1.7.3-PL3.165-AIO-VR_RC59"
    companion = mods / "OpenCompositeInput/SKSE/Plugins/AFWEngineEye.ini"
    engine = data / "SKSE/Plugins/AFWEngineEye.ini"
    manifest = json.loads((Path(__file__).resolve().parents[1] /
                           "shaders/CSX-3.20.1-AFW/manifest.json").read_text())
    writes = []
    for item in manifest["files"]:
        source = overlay / item["path"]
        if sha(source) != item["overlaySha256"]:
            raise ValueError(f"Overlay mismatch: {source}")
        for root in (data, cs):
            target = root / "Shaders" / item["path"]
            if sha(target) != item["stockSha256"]:
                raise ValueError(f"Installed shader differs from stock release: {target}")
            writes.append((target, source.read_bytes()))
    writes.append((game / "opencomposite.ini", config(game / "opencomposite.ini", {
        "aswEnabled": "false", "afwEnabled": "true", "afwRenderSkip": "true",
        "afwNativeSceneDepth": "true", "afwNativeHands": "true",
        "afwRenderIsolation": "false"})))
    for path in (engine, companion):
        writes.append((path, config(path, {"runtimeProfile": "0"})))
    protected = [game / "openvr_api.dll", data / "SKSE/Plugins/OpenCompositeInput.dll",
                 data / "SKSE/Plugins/CommunityShaders.dll",
                 data / "SKSE/Plugins/CommunityShaders/SettingsUser.json",
                 data / "Shaders/Lighting.hlsl",
                 game / "nvngx_dlss.dll", game / "amd_fidelityfx_upscaler_dx12.dll"]
    protected_hashes = {str(path): sha(path) for path in protected}
    cache_roots = (data / "ShaderCache", cs / "ShaderCache")
    for cache, parent in zip(cache_roots, (data, cs)):
        if not cache.resolve().is_relative_to(parent.resolve()):
            raise ValueError("Cache path outside deployment root")
    backup.mkdir(parents=True)
    records = []
    for index, (path, payload) in enumerate(writes):
        saved = backup / "files" / f"{index:02d}-{path.name}"
        saved.parent.mkdir(exist_ok=True)
        shutil.copy2(path, saved)
        if sha(path) != sha(saved):
            raise RuntimeError("Backup verification failed")
        records.append({"target": str(path), "backup": str(saved), "before": sha(saved),
                        "after": hashlib.sha256(payload).hexdigest()})
    cache_records = [{"target": str(path), "backup": str(backup / f"cache-{index}")}
                     for index, path in enumerate(cache_roots) if path.exists()]
    record = {"status": "backed-up", "createdUtc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
              "files": records, "caches": cache_records, "protected": protected_hashes}
    receipt = backup / "deployment.json"
    receipt.write_text(json.dumps(record, indent=2))
    closed()
    completed, moved = [], []
    try:
        for entry in cache_records:
            shutil.move(entry["target"], entry["backup"])
            moved.append(entry)
        for (path, payload), entry in zip(writes, records):
            replace_bytes(path, payload)
            completed.append(entry)
            if sha(path) != entry["after"]:
                raise RuntimeError("Deployment hash mismatch")
        for path, expected in protected_hashes.items():
            if sha(Path(path)) != expected:
                raise RuntimeError(f"Protected file changed: {path}")
        record["status"] = "deployed-verified"
    except Exception:
        for entry in reversed(completed):
            replace_bytes(Path(entry["target"]), Path(entry["backup"]).read_bytes())
        for entry in reversed(moved):
            shutil.move(entry["backup"], entry["target"])
        record["status"] = "rolled-back-after-error"
        raise
    finally:
        receipt.write_text(json.dumps(record, indent=2))
    print(json.dumps({"status": record["status"], "verifiedFiles": len(records),
                      "preservedFiles": len(protected), "backup": str(backup)}, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("game", "mods", "overlay", "backup"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    deploy(args.game.resolve(), args.mods.resolve(), args.overlay.resolve(), args.backup.resolve())
