"""One-use, exact-anchor producer integration. No game/deployment operations."""
from pathlib import Path

root = Path('C:/Users/JLWel/Documents/GitHub/cs-pl-vr')
path = root / 'src/ShaderCache.cpp'
source = path.read_text(encoding='utf-8')
source = source.replace('#include "ShaderCache.h"', '#include "ShaderCache.h"\n#include "AFW/CompactPipeline.h"', 1)
start = source.index('\t\t\t// prepare preprocessor defines', source.index('static ID3DBlob* CompileShader'))
end = source.index('\n\t\t\tconst std::wstring path =', start)
definitions = source[start:end]
flags_start = source.index('\t\t\tuint32_t flags =', end)
flags_end = source.index('\n\n\t\t\t// Track includes', flags_start)
flags = source[flags_start:flags_end]
definition_helper = '\t\tstatic std::array<D3D_SHADER_MACRO, 64> CompilerDefines(ShaderClass shaderClass, const RE::BSShader& shader, uint32_t descriptor)\n\t\t{\n' + definitions + '\n\t\t\treturn defines;\n\t\t}\n\n'
flag_helper = '\t\tstatic uint32_t CompilerFlags(bool useDiskCache)\n\t\t{\n' + flags + '\n\t\t\treturn flags;\n\t\t}\n\n'
assert source.count(definitions) == 1 and source.count(flags) == 1
source = source.replace(definitions, '\t\t\tauto defines = preparedDefines ? *preparedDefines : CompilerDefines(shaderClass, shader, descriptor);', 1)
source = source.replace(flags, '\t\t\tconst auto flags = CompilerFlags(useDiskCache);', 1)
signature = 'static ID3DBlob* CompileShader(ShaderClass shaderClass, const RE::BSShader& shader, uint32_t descriptor, bool useDiskCache, ShaderFileDependencyTracker* dependencyTracker)'
assert source.count(signature) == 1
source = source.replace(signature, definition_helper + flag_helper + signature[:-1] + ', AFW::Compact::Recipe* compactRecipe)', 1)
anchor = '\t\t\tauto& cache = ShaderCache::Instance();\n\t\t\tauto key = SShaderCache::GetShaderString(shaderClass, shader, descriptor, true);'
assert source.count(anchor) == 1
source = source.replace(anchor, '''\t\t\tstd::optional<std::array<D3D_SHADER_MACRO, 64>> preparedDefines;
\t\t\tif (compactRecipe) {
\t\t\t\tpreparedDefines = CompilerDefines(shaderClass, shader, descriptor);
\t\t\t\tconst auto path = GetShaderPath(shader.shaderType == RE::BSShader::Type::ImageSpace ?
\t\t\t\t\tstatic_cast<const RE::BSImagespaceShader&>(shader).originalShaderName : shader.fxpFilename);
\t\t\t\t*compactRecipe = AFW::Compact::Recipe::Capture(path.c_str(), "main", GetShaderProfile(shaderClass),
\t\t\t\t\tCompilerFlags(useDiskCache), preparedDefines->data());
\t\t\t}

''' + anchor, 1)
for stage in ('Vertex', 'Pixel', 'Compute'):
    anchor = '\t{\n\t\tif (const auto shaderBlob =\n\t\t\t\tSShaderCache::CompileShader(ShaderClass::' + stage + ', shader, descriptor, isDiskCache, dependencyTracker.get())) {'
    assert source.count(anchor) == 1
    source = source.replace(anchor, '\t{\n\t\tAFW::Compact::Recipe recipe;\n\t\tif (const auto shaderBlob =\n\t\t\t\tSShaderCache::CompileShader(ShaderClass::' + stage + ', shader, descriptor, isDiskCache, dependencyTracker.get(),\n\t\t\t\t\tAFW::Compact::Preparing() ? &recipe : nullptr)) {', 1)
    anchor = '\t\t\t} else {\n\t\t\t\treturn ' + stage.lower() + 'Shaders['
    assert source.count(anchor) == 1
    source = source.replace(anchor, '\t\t\t} else {\n\t\t\t\tAFW::Compact::Observe(reinterpret_cast<ID3D11' + stage + 'Shader*>(newShader->shader), shaderBlob, recipe);\n\t\t\t\treturn ' + stage.lower() + 'Shaders[', 1)
path.write_text(source, encoding='utf-8', newline='\n')

path = root / 'src/Utils/D3D.cpp'
source = path.read_text(encoding='utf-8')
source = source.replace('#include "D3D.h"', '#include "D3D.h"\n#include "AFW/CompactPipeline.h"', 1)
anchor = '\t\tauto nameCompiledShader = [&](ID3D11DeviceChild* shader) {\n'
assert source.count(anchor) == 1
source = source.replace(anchor, anchor + '''\t\t\tif (AFW::Compact::Preparing())
\t\t\t\tAFW::Compact::Observe(shader, shaderBlob,
\t\t\t\t\tAFW::Compact::Recipe::Capture(FilePath, Program, ProgramType, flags, macros.data()));
''', 1)
path.write_text(source, encoding='utf-8', newline='\n')
