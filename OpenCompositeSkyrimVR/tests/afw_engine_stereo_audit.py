"""Read-only loaded-code audit of Skyrim's candidate stereo controls.

Reads executable sections only, plus the candidate bool. Never writes game
memory, suspends threads, attaches a debugger, or changes renderer state.
Requires pefile and capstone. Addresses in output are module-relative RVAs.
"""
import argparse
import bisect
import ctypes as C
from ctypes import wintypes as W
import hashlib
import json
from pathlib import Path
import re
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--pid', type=int, required=True)
    parser.add_argument('--base', type=lambda x: int(x, 0), required=True)
    parser.add_argument('--exe', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--capstone-dir', type=Path)
    parser.add_argument('--save-code', action='store_true', help='Save executable-section bytes for offline follow-up')
    parser.add_argument('--target', action='append', default=[], help='Additional RVA:name reference target')
    args = parser.parse_args()
    if args.capstone_dir:
        sys.path.insert(0, str(args.capstone_dir))
    import pefile
    import capstone

    pe = pefile.PE(str(args.exe))
    if pe.FILE_HEADER.Machine != 0x8664:
        raise RuntimeError('Expected an x64 executable')
    kernel = C.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.argtypes = [W.DWORD, W.BOOL, W.DWORD]
    kernel.OpenProcess.restype = W.HANDLE
    kernel.ReadProcessMemory.argtypes = [W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)]
    kernel.ReadProcessMemory.restype = W.BOOL
    kernel.CloseHandle.argtypes = [W.HANDLE]
    handle = kernel.OpenProcess(0x10 | 0x400, False, args.pid)  # VM_READ | QUERY_INFORMATION
    if not handle:
        raise C.WinError(C.get_last_error())

    def read(rva, size):
        if rva < 0 or size < 0 or rva + size > pe.OPTIONAL_HEADER.SizeOfImage:
            raise ValueError('Read outside executable module')
        buffer = C.create_string_buffer(size)
        count = C.c_size_t()
        if not kernel.ReadProcessMemory(handle, args.base + rva, buffer, size, C.byref(count)) or count.value != size:
            raise C.WinError(C.get_last_error())
        return buffer.raw

    try:
        if read(0, 2) != b'MZ':
            raise RuntimeError('Wrong module base')
        functions = sorted((e.struct.BeginAddress, e.struct.EndAddress) for e in pe.DIRECTORY_ENTRY_EXCEPTION)
        starts = [a for a, b in functions]
        # Candidate bool and separately documented b13 buffer pointer. Treat
        # names as hypotheses until the reader/writer functions are reviewed.
        targets = {0x3181708: 'candidate_drawStereo', 0x3180688: 'VRValues_buffer_pointer'}
        for target in args.target:
            rva, name = target.split(':', 1)
            targets[int(rva, 0)] = name
        args.output.mkdir(parents=True, exist_ok=True)
        md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
        md.skipdata = True
        hits, sections = [], []
        for section in pe.sections:
            if not section.Characteristics & 0x20000000:
                continue
            data = read(section.VirtualAddress, section.Misc_VirtualSize)
            if args.save_code:
                (args.output / f'code-{section.VirtualAddress:x}.bin').write_bytes(data)
            sections.append({'rva': hex(section.VirtualAddress), 'bytes': len(data), 'loadedSha256': hashlib.sha256(data).hexdigest()})
            for address, size, mnemonic, operands in md.disasm_lite(data, section.VirtualAddress):
                if 'rip' not in operands:
                    continue
                match = re.search(r'\[rip ([+-]) (0x[0-9a-f]+)\]', operands)
                if not match:
                    continue
                target = address + size + int(match[2], 16) * (1 if match[1] == '+' else -1)
                if target not in targets:
                    continue
                index = bisect.bisect_right(starts, address) - 1
                function = functions[index] if index >= 0 and functions[index][1] > address else None
                hits.append({'rva': hex(address), 'target': targets[target], 'instruction': mnemonic + ' ' + operands,
                             'function': [hex(v) for v in function] if function else None})
        report = {'pid': args.pid, 'exeSha256': hashlib.sha256(args.exe.read_bytes()).hexdigest(),
                  'candidateBool': read(0x3181708, 1).hex(), 'sections': sections, 'references': hits,
                  'limits': 'Static loaded-code references only; no proof of pass ownership, state lifetime, selected eye, or performance.'}
        args.output.mkdir(parents=True, exist_ok=True)
        (args.output / 'loaded-stereo-references.json').write_text(json.dumps(report, indent=2) + '\n')
        blocks = []
        for start, end in sorted({tuple(int(x, 16) for x in h['function']) for h in hits if h['function']}):
            blocks.append(f'\nFunction RVA {start:x}-{end:x}')
            blocks.extend(f'{a:x}: {m} {o}' for a, n, m, o in md.disasm_lite(read(start, end - start), start))
        (args.output / 'loaded-stereo-functions.txt').write_text('\n'.join(blocks) + '\n')
        print(json.dumps({'references': len(hits), 'candidateBool': report['candidateBool'], 'output': str(args.output)}))
    finally:
        kernel.CloseHandle(handle)


if __name__ == '__main__':
    main()
