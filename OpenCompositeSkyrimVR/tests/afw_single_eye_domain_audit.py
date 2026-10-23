"""Offline evidence for a compact source-eye rendering domain.

Uses the already archived, unpacked Skyrim code. Does not open a game process,
patch code, modify shaders, create textures, or establish runtime correctness.
The disk executable is packed and supplies identity/unwind metadata only.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re


EXE_SHA = '6961efb4f4775a307b0fc9a3d637542c1e090be207d3b09467eab216b7f87971'
CODE_SHA = 'ca55f0584fa8a33ea95718359136b89170a83000a759fe2b07afaa2b00c3f361'
SECTION_RVA = 0x1000
CREATE_RVA = 0x1325d10
CREATE_END = 0x1327647

# Reviewed instruction anchors, not a speculative emulation of arbitrary code.
# Full disassembly accompanies the receipt so the dataflow can be reviewed.
ANCHORS = (
    (0x1325d6b, 'call', 'qword ptr [rax + 0x90]', 'per-eye size interface call'),
    (0x1325d7a, 'mov', 'eax, dword ptr [rbp + 0x490]', 'requested eye width'),
    (0x1325d9e, 'lea', 'r8d, [rax + rax]', 'explicit packed width = 2 * eye width'),
    (0x1325e02, 'mov', 'dword ptr [rbp + 0x490], r8d', 'cached packed width'),
    (0x1325e70, 'mov', 'dword ptr [rbp + 0x190], r8d', 'main color width'),
    (0x1325e77, 'mov', 'dword ptr [rbp + 0x194], edx', 'main color eye height'),
    (0x1325da8, 'mov', 'dword ptr [rbp], r8d', 'main copy width'),
    (0x1325f7a, 'mov', 'dword ptr [rbp + 0xa0], r8d', 'get-hit family width'),
    (0x1326178, 'mov', 'dword ptr [rbp + 0x28], r8d', 'normal target width'),
    (0x13260e4, 'mov', 'dword ptr [rbp + 0x1b8], r8d', 'motion vector width'),
    (0x1325e16, 'mov', 'dword ptr [rbp - 0x48], r8d', 'refraction/temporary width'),
    (0x1326830, 'mov', 'eax, dword ptr [rbp + 0x490]', 'main depth reads packed width'),
    (0x132683a, 'mov', 'dword ptr [rbp - 0x20], eax', 'main depth width'),
    (0x1326866, 'call', '0xdc79d0', 'main depth creation'),
    (0x1326e8f, 'mov', 'eax, dword ptr [rbp + 0x490]', 'TAA family reads packed width'),
    (0x1326e9a, 'mov', 'dword ptr [rsp + 0x20], eax', 'TAA family width'),
    (0x1326eda, 'call', '0xdc7980', 'TAA accumulation creation'),
    (0x13268ec, 'mov', 'dword ptr [rbp - 0x68], ebx', 'shadow width has independent producer'),
    (0x132643a, 'mov', 'dword ptr [rbp + 0x258], 0x200', 'face tint fixed width'),
    (0x132731f, 'mov', 'edx, 0x73', 'projected menu target 115'),
    (0x132725c, 'mov', 'eax, dword ptr [rip + 0xbad50e]', 'projected menu independent size'),
    (0x132726e, 'mov', 'eax, dword ptr [rip + 0xbad514]', 'HUD independent size'),
    (0x1327280, 'mov', 'eax, dword ptr [rip + 0xbad51a]', 'world UI independent size'),
    (0x5b936d, 'mov', 'byte ptr [rip + 0x2bc8394], 1', 'player entry re-enables stereo drawing'),
    (0xdc799b, 'movsd', 'xmm0, qword ptr [r8 + 0x20]', 'VR color properties include opaque bytes 32..39'),
    (0xdc79b9, 'jmp', '0xdbc440', 'color manager tail-calls renderer worker'),
    (0xdc79d7, 'imul', 'r9, rax, 0x1c', 'VR depth manager property stride = 28 bytes'),
    (0xdc79f4, 'mov', 'eax, dword ptr [r8 + 0x18]', 'VR depth properties include opaque bytes 24..27'),
    (0xdc7a11, 'jmp', '0xdbc860', 'depth manager tail-calls renderer worker'),
    (0xdbc440, 'mov', 'rax, rsp', 'unmodified native color worker entry'),
    (0xdbc860, 'mov', 'qword ptr [rsp + 0x10], rbx', 'unmodified native depth worker entry'),
    (0xdbc4ef, 'lea', 'r9, [r14 + 0xa60]', 'native renderer color texture output offset'),
    (0xdbc927, 'imul', 'r12, r9, 0x98', 'native depth array record stride'),
    (0xdbc940, 'lea', 'r14, [r12 + 0x21d0]', 'native renderer depth texture output offset'),
)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def audit(code_path, exe_path, shader_dir, cs_repo, output):
    import capstone
    import pefile

    code = code_path.read_bytes()
    require(sha(code) == CODE_SHA, 'Archived unpacked code identity changed')
    require(sha(exe_path.read_bytes()) == EXE_SHA, 'Skyrim executable identity changed')
    pe = pefile.PE(str(exe_path))
    require(any(e.struct.BeginAddress == CREATE_RVA and e.struct.EndAddress == CREATE_END
                for e in pe.DIRECTORY_ENTRY_EXCEPTION), 'Creation unwind range changed')
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)

    def instructions(begin, end):
        require(SECTION_RVA <= begin < end <= SECTION_RVA + len(code), 'Code read outside archive')
        return list(md.disasm_lite(code[begin - SECTION_RVA:end - SECTION_RVA], begin))

    receipts = []
    for rva, mnemonic, operands, purpose in ANCHORS:
        found = instructions(rva, rva + 16)
        require(found and found[0][2:] == (mnemonic, operands), f'Instruction mismatch at {rva:x}')
        _, size, _, _ = found[0]
        receipts.append(dict(rva=hex(rva), bytes=code[rva - SECTION_RVA:rva - SECTION_RVA + size].hex(),
                             instruction=f'{mnemonic} {operands}', purpose=purpose))

    shader_files = sorted(shader_dir.rglob('*.hlsl')) + sorted(shader_dir.rglob('*.hlsli'))
    require(shader_files, 'No installed shader sources')
    source_evidence = []
    queries = {
        'Common/VR.hlsli': [r'uv\.x = .*a_eyeIndex.* / 2', r'uv\.x = 2 \* uv\.x',
                           r'texCoord\.x >= 0\.5', r'placementStereo = 1\.0f',
                           r'return AFWEngineEyeControl\.z', r'xPositionBase \* 0\.5f'],
        'Common/FrameBuffer.hlsli': [r'CameraProj\[2\].*packoffset\(c8\)',
                                   r'FrameParams.*packoffset\(c84\)', r'bool isRight = .* >= 0\.5'],
        'ISFullScreenVR.hlsl': [r'ConvertUVToNormalizedScreenSpace', r'uvScaled = min'],
    }
    for relative, patterns in queries.items():
        path = shader_dir / relative
        lines = path.read_text(encoding='utf-8-sig').splitlines()
        for pattern in patterns:
            matches = [{'line': n, 'text': line.strip()} for n, line in enumerate(lines, 1)
                       if re.search(pattern, line)]
            require(matches, f'Shader-domain evidence changed: {relative}: {pattern}')
            source_evidence.append(dict(path=str(path), sha256=sha(path.read_bytes()),
                                        pattern=pattern, matches=matches))

    cpp_evidence = []
    for relative, pattern in (
        ('src/Hooks.cpp', r'detour_thunk<BSShaderRenderTargets_Create>'),
        ('src/Hooks.cpp', r'100458.*0x548'),
        ('src/Hooks.cpp', r'globals::state->Setup\(\)'),
        ('src/State.cpp', r'kMAIN\].texture->GetDesc'),
        ('src/State.cpp', r'screenSize = .*texDesc.Width'),
        ('src/ShaderCache.cpp', r'defines\[lastIndex\+\+\] = \{ "VR"'),
    ):
        path = cs_repo / relative
        matches = [{'line': n, 'text': line.strip()}
                   for n, line in enumerate(path.read_text(encoding='utf-8-sig').splitlines(), 1)
                   if re.search(pattern, line)]
        require(matches, f'Community Shaders evidence changed: {relative}: {pattern}')
        cpp_evidence.append(dict(path=str(path), sha256=sha(path.read_bytes()), pattern=pattern, matches=matches))

    block = instructions(CREATE_RVA, CREATE_END)
    require(block[0][2] == 'jmp', 'Expected previously captured Community Shaders entry detour')
    external_calls = [{'rva': hex(a), 'target': o} for a, _, m, o in block
                      if m == 'call' and o.startswith('0x') and not (0x1000 <= int(o, 16) < 0x1580000)]
    report = dict(
        version='V125 offline domain investigation', complete=True, deployed=False,
        code=dict(path=str(code_path), sha256=CODE_SHA, sectionRva=hex(SECTION_RVA)),
        exe=dict(path=str(exe_path), sha256=EXE_SHA, packed=True),
        creationRange=[hex(CREATE_RVA), hex(CREATE_END)], anchors=receipts,
        existingCommunityShadersDetour=True, externalCallSites=external_calls,
        allocatorWorkers=dict(colorRVA='0xdbc440', depthRVA='0xdbc860',
                              opaqueColorPropertyBytes=40, opaqueDepthPropertyBytes=28,
                              colorTextureOffset='0xa60', colorTargetStride='0x30',
                              depthTextureOffset='0x21d0', depthTargetStride='0x98',
                              colorPrefix=code[0xdbc440-SECTION_RVA:0xdbc440-SECTION_RVA+20].hex(),
                              depthPrefix=code[0xdbc860-SECTION_RVA:0xdbc860-SECTION_RVA+15].hex(),
                              managerEntryAlreadyDetoured=True),
        shaderEvidence=source_evidence, communityShadersEvidence=cpp_evidence,
        shaderManifest={str(p.relative_to(shader_dir)): sha(p.read_bytes()) for p in shader_files},
        conclusions=dict(
            explicitWidthDoubling=True, drawingFlagIsNotStorageLayout=True,
            compactWorldAllocationCandidate=True, vrConstantBufferABIStillRequired=True,
            independentUIAndShadowSizes=True, communityShadersUsesActualMainDimensions=True),
        runtimeSingleEyePipelineProven=False, performanceSavingsMeasured=False,
        limits='Reviewed static instruction/source evidence only. The creation entry and some calls were already '
               'detoured in this archived session. Their destination code is outside this archive; it is not '
               'emulated or treated as native. Does not prove all targets, shaders, camera/temporal ownership, '
               'UI boundaries, reload lifecycle, or submission compatibility. No game/shader/state mutations.')
    output.mkdir(parents=True, exist_ok=True)
    (output / 'domain-audit.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    (output / 'render-target-create.txt').write_text(
        '\n'.join(f'{a:x}: {m} {o}' for a, _, m, o in block) + '\n', encoding='utf-8')
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--code', type=Path, required=True)
    parser.add_argument('--exe', type=Path, required=True)
    parser.add_argument('--shaders', type=Path, required=True)
    parser.add_argument('--cs-repo', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    result = audit(args.code, args.exe, args.shaders, args.cs_repo, args.output)
    print(json.dumps(dict(complete=result['complete'], anchors=len(result['anchors']),
                         shaders=len(result['shaderManifest']), deployed=False)))


if __name__ == '__main__':
    main()
