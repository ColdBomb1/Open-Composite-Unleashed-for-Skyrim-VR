"""Check test INI parsing in the production DLL without initializing VR.

Run only with Skyrim stopped: Config publishes temporary shared upscaler state.
The child uses a temporary DLL/config directory and USERPROFILE, preserving game
files and game logs. No OpenVR exports are called. This verifies parsing, not
headset-dependent source-canvas activation.
"""
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


CHILD = """
import ctypes, os, sys, shutil
from pathlib import Path
ctypes.windll.kernel32.SetErrorMode(0x8003)
search_dirs = [os.add_dll_directory(p) for p in sys.argv[2:]]
backend = ctypes.WinDLL(sys.argv[1])
log = Path(os.environ['USERPROFILE']) / 'Documents/My Games/Skyrim VR/SKSE/OCUnleashedSKSE.log'
if log.exists():
    shutil.copy2(log, os.environ['AFW_CONFIG_LOG_SNAPSHOT'])
print('Production DLL loaded; no VR initialization requested.')
"""


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def equivalent(actual, expected):
    if actual == expected:
        return True
    try:
        return abs(float(actual) - float(expected)) <= 1e-6
    except (ValueError, TypeError):
        return False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dll', type=Path)
    parser.add_argument('ini', type=Path)
    parser.add_argument('receipt', type=Path, help='JSON containing testSettings')
    parser.add_argument('output', type=Path, help='New evidence directory')
    parser.add_argument('--dependency-directory', action='append', default=[])
    parser.add_argument('--binding-runner', type=Path,
                        help='Optional production readiness export test executable')
    parser.add_argument('--binding-ready', choices=('0', '1'), default='1')
    args = parser.parse_args()
    if sys.platform != 'win32' or ctypes.sizeof(ctypes.c_void_p) != 8:
        parser.error('Requires 64-bit Windows Python.')
    processes = subprocess.run(
        ['tasklist', '/FI', 'IMAGENAME eq SkyrimVR.exe', '/FO', 'CSV', '/NH'],
        capture_output=True, text=True, check=True, timeout=10)
    if 'skyrimvr.exe' in processes.stdout.lower():
        parser.error('Close Skyrim VR before checking configuration.')
    settings = json.loads(args.receipt.read_text(encoding='utf-8-sig'))['testSettings']
    audio = re.findall(r'^\s*enableAudioSwitch\s*=\s*(\w+)',
                       args.ini.read_text(encoding='utf-8-sig'), re.MULTILINE)
    if not audio or any(value != 'false' for value in audio):
        parser.error('Test INI must explicitly disable audio switching.')
    args.output.mkdir(parents=True, exist_ok=False)
    errors = []
    bindings = []
    log_text = ''
    with tempfile.TemporaryDirectory(prefix='afw-config-') as staging:
        stage = Path(staging)
        shutil.copy2(args.dll, stage / 'openvr_api.dll')
        shutil.copy2(args.ini, stage / 'opencomposite.ini')
        child_env = os.environ.copy()
        child_env['USERPROFILE'] = str(stage / 'profile')
        # Snapshot before DLL detach: external-state cleanup can write a new
        # log after the normal logging shutdown, replacing the parser evidence.
        snapshot = args.output.resolve() / 'OCUnleashedSKSE.log'
        child_env['AFW_CONFIG_LOG_SNAPSHOT'] = str(snapshot)
        try:
            child = subprocess.run(
                [sys.executable, '-c', CHILD, str(stage / 'openvr_api.dll'),
                 *[str(Path(p).resolve()) for p in args.dependency_directory]],
                cwd=stage, env=child_env, capture_output=True, text=True, timeout=20)
            (args.output / 'child.txt').write_text(
                child.stdout + child.stderr, encoding='utf-8')
            if child.returncode:
                errors.append(f'DLL load process failed: {child.returncode}')
        except subprocess.TimeoutExpired:
            errors.append('DLL load process exceeded 20 seconds.')
        log = snapshot if snapshot.exists() else stage / 'profile/Documents/My Games/Skyrim VR/SKSE/OCUnleashedSKSE.log'
        if log.exists():
            log_text = log.read_text(encoding='utf-8', errors='replace')
            if log.resolve() != snapshot:
                shutil.copy2(log, snapshot)
        else:
            errors.append('Production configuration log was not written.')
        if args.binding_runner:
            for device in ('hardware', 'warp'):
                try:
                    binding_env = child_env.copy()
                    binding_env['PATH'] = os.pathsep.join([
                        *[str(Path(p).resolve()) for p in args.dependency_directory],
                        binding_env.get('PATH', '')])
                    tested = subprocess.run([
                        str(args.binding_runner.resolve()), str(stage / 'openvr_api.dll'),
                        args.binding_ready, device], cwd=stage, env=binding_env,
                        capture_output=True, text=True, timeout=20)
                    output = tested.stdout + tested.stderr
                    (args.output / f'binding-{device}.txt').write_text(output, encoding='utf-8')
                    passed = tested.returncode == 0 and 'BINDING EXPORT PASS' in output
                    bindings.append({'device': device, 'passed': passed,
                                     'expectedReady': args.binding_ready == '1'})
                    if not passed:
                        errors.append(f'Production binding readiness failed: {device}')
                except subprocess.TimeoutExpired:
                    errors.append(f'Production binding readiness timeout: {device}')
    parsed = dict(re.findall(r'Setting config param (\w+) to ([^\r\n]+)', log_text))
    for key, expected in settings.items():
        actual = parsed.get(key)
        if not equivalent(actual, str(expected)):
            errors.append(f'{key}: expected {expected!r}, parsed {actual!r}')
        if f"Unknown config option '{key}'" in log_text:
            errors.append(f'{key}: runtime reported an unknown option')
    if 'Config error on line' in log_text:
        errors.append('Runtime reported an INI syntax error.')
    result = {
        'passed': not errors, 'dllSha256': sha256(args.dll),
        'iniSha256': sha256(args.ini), 'expected': settings,
        'parsed': {key: parsed.get(key) for key in settings},
        'vrInitialized': False, 'errors': errors,
        'bindings': bindings,
    }
    (args.output / 'result.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(result, indent=2))
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main())
