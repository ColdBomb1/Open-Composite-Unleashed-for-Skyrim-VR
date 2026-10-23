"""Validate native/AFW evidence and compare final color and composition offline."""
import argparse
import hashlib
import json
from pathlib import Path


def sha(path):
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        while block := stream.read(4*1024*1024):
            digest.update(block)
    return digest.hexdigest()


def validate(root):
    records = []
    required = {'native_world_atlas', 'native_ui_atlas', 'native_final_atlas', 'generated_final',
                'source_depth', 'source_motion', 'source_player', 'history_color', 'history_depth',
                'history_motion', 'history_player', 'warped_world', 'warped_depth', 'warped_player_composite'}
    keys = set();total = 0
    for path in sorted(root.glob('*/capture.json')):
        r = json.loads(path.read_text());assert r['complete'] and r['schema'] == 1
        assert not r['performanceBenchmark'] and r['nativePartnerIsScoreOnly']
        eye = r['realEye'];assert eye in (0, 1) and r['targetEye'] == 1-eye
        mode = r['mode'];native = r['nativeReferenceValid']
        assert mode == ('native_render_with_afw_reconstruction' if native else 'reduced_afw')
        assert (mode, eye) not in keys;keys.add((mode, eye))
        counts = r['renderCounts'];assert counts['reduced'] != native
        if native:
            assert counts['geometryReplaced'] == counts['postReplaced'] == counts['computeReplaced'] == 0
        else:
            assert counts['geometryReplaced'] > 10 and counts['postReplaced'] > 0
        reconstruction = r['reconstruction']
        assert reconstruction['frame'] == r['frame'] and reconstruction['sourceEye'] == eye
        assert reconstruction['targetEye'] == 1-eye and reconstruction['nativeTargetInputs'] == 0
        assert reconstruction['historyUsed'] and r['historyCamera']['eye'] == 1-eye
        assert r['historyCamera']['sequence']+1 == r['frame']
        files = {f['name']: f for f in r['files']};assert len(files) == len(r['files']) and required <= files.keys()
        for f in files.values():
            assert Path(f['file']).name == f['file']
            source = path.parent/f['file']
            assert source.stat().st_size == f['bytes'] == f['width']*f['height']*f['bytesPerPixel']
            assert sha(source) == f['sha256'];total += f['bytes']
        assert r['bytes'] == sum(f['bytes'] for f in files.values())
        records.append((path.parent, r, files))
    assert len(records) == 4 and total <= 4*1024**3, 'Expected both eyes in native-fed and reduced modes, within 4 GiB'
    return records, total


def analyze(root):
    import numpy as np
    from PIL import Image
    records, total = validate(root);reports = []
    for folder, record, files in records:
        def image(name):
            f = files[name];assert f['format'] == 28 and f['bytesPerPixel'] == 4
            return np.memmap(folder/f['file'], dtype=np.uint8, mode='r', shape=(f['height'], f['width'], 4))
        native = image('native_final_atlas');world = image('native_world_atlas');ui = image('native_ui_atlas')
        generated = image('generated_final');w = generated.shape[1];target = record['targetEye'];real = record['realEye']
        assert native.shape == world.shape == ui.shape and native.shape[1] == 2*w
        def stats(a, b):
            delta = a[:, :, :3].astype(np.float32)-b[:, :, :3].astype(np.float32)
            luma = delta @ np.array([.2126, .7152, .0722], dtype=np.float32)
            return dict(rgbMAE255=float(np.abs(delta).mean()), signedLuma255=float(luma.mean()),
                        lumaP05=float(np.percentile(luma, 5)), lumaP95=float(np.percentile(luma, 95)))
        def preview(name, array):
            Image.fromarray(array[:, :, :3].astype(np.uint8)).resize((900, 900)).save(folder/name)
        report = dict(frame=record['frame'], realEye=real, mode=record['mode'],
                      nativeTargetReferenceValid=record['nativeReferenceValid'], boundaryByEye={})
        # Native final vs the exact captured pre-UI world + native UI equation.
        # A residual exposes a boundary/arithmetic mismatch independently of warp.
        for eye in ((0, 1) if record['nativeReferenceValid'] else (real,)):
            s = slice(eye*w, (eye+1)*w)
            overlay = ui[:, s].astype(np.float32)
            composed = np.rint(np.clip(overlay[:, :, :3]+world[:, s, :3].astype(np.float32)*overlay[:, :, 3:4]/255, 0, 255)).astype(np.uint8)
            report['boundaryByEye'][str(eye)] = stats(composed, native[:, s])
            preview(f'boundary-residual-eye{eye}.png', np.clip(np.abs(composed.astype(np.int16)-native[:, s, :3])*8, 0, 255))
        preview('generated.png', generated)
        if record['nativeReferenceValid']:
            reference = native[:, target*w:(target+1)*w]
            report['generatedVersusNative'] = stats(generated, reference)
            preview('native-reference.png', reference)
            preview('generated-difference-x8.png', np.clip(np.abs(generated[:, :, :3].astype(np.int16)-reference[:, :, :3])*8, 0, 255))
        reports.append(report)
    result = dict(passed=True, integrityValidated=True, totalBytes=total, performanceBenchmark=False, captures=reports,
                  limitation='Native-fed pairs share frame and target camera. Reduced-mode omitted-eye pixels are never a native reference. Differences alone do not identify the responsible effect.')
    (root/'offline-comparison.json').write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps(result, indent=2))
    return result


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__);p.add_argument('directory', type=Path);args = p.parse_args()
    analyze(args.directory)
