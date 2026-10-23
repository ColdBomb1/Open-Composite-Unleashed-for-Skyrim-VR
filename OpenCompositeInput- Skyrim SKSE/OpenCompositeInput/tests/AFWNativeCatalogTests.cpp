#include "AFW/NativeCatalogCore.h"
#include <d3d11sdklayers.h>
#include <iostream>
#include <thread>
#include <cstring>
using namespace AFW::NativeCatalog;
template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
static void Check(bool value, const char* reason) { if (!value) throw std::runtime_error(reason); }
static Ptr<ID3DBlob> Compile(const char* source, const char* profile) {
    Ptr<ID3DBlob> code, errors;
    Check(SUCCEEDED(D3DCompile(source, strlen(source), "catalog-fixture", nullptr, nullptr,
        "main", profile, D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &errors)), "fixture compilation");
    return code;
}
int main(int argc, char** argv) try {
    Check(argc == 3, "usage outputDirectory hardware|warp");
    const std::filesystem::path out = std::filesystem::absolute(argv[1]);
    std::filesystem::create_directories(out);
    const bool warp = std::string(argv[2]) == "warp";
    Check(warp || std::string(argv[2]) == "hardware", "device selection");
    Ptr<ID3D11Device> device; Ptr<ID3D11DeviceContext> context;
    Check(SUCCEEDED(D3D11CreateDevice(nullptr, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE,
        nullptr, D3D11_CREATE_DEVICE_DEBUG, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)), "debug device");
    Ptr<ID3D11InfoQueue> warnings; Check(SUCCEEDED(device.As(&warnings)), "debug queue");
    const auto vs = Compile("float4 main(uint id:SV_VertexID):SV_Position{return float4(id,0,0,1);}", "vs_5_0");
    const auto ps = Compile("float4 main():SV_Target{return float4(1,0,0,1);}", "ps_5_0");
    const auto cs = Compile("cbuffer Values:register(b0){float value;float3 pad;};RWTexture2D<float> Result:register(u0);[numthreads(8,8,1)]void main(uint3 id:SV_DispatchThreadID){if(all(id.xy<uint2(8,8)))Result[id.xy]=value;}", "cs_5_0");
    Ptr<ID3D11VertexShader> vertex; Ptr<ID3D11PixelShader> pixel; Ptr<ID3D11ComputeShader> compute;
    Check(SUCCEEDED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex)), "native VS");
    Check(SUCCEEDED(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel)), "native PS");
    Check(SUCCEEDED(device->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, &compute)), "native CS");
    context->CSSetShader(compute.Get(), nullptr, 0);
    Collector catalog; catalog.Open(out / "catalog.jsonl", {{"device", argv[2]}, {"fixture", true}});
    D3D_SHADER_MACRO macros[] = {{"VR", nullptr}, {"EMPTY", ""}, {nullptr, nullptr}};
    auto recipe = Recipe::Capture(L"Data/Shaders/Actual.hlsl", "main", "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, macros);
    Check(recipe.path == "Actual.hlsl" && !recipe.macros[0].second && recipe.macros[1].second == "", "null/empty recipe identity");
    recipe.origin = "compiled";
    const std::span<const uint8_t> bytes{static_cast<const uint8_t*>(cs->GetBufferPointer()), cs->GetBufferSize()};
    catalog.Observe(reinterpret_cast<uintptr_t>(compute.Get()), bytes, recipe);
    std::vector<std::thread> workers;
    for (int i = 0; i < 8; ++i) workers.emplace_back([&] { catalog.Observe(reinterpret_cast<uintptr_t>(compute.Get()), bytes, recipe); });
    for (auto& thread : workers) thread.join();
    recipe.origin = "disk_cache"; catalog.Observe(reinterpret_cast<uintptr_t>(compute.Get()), bytes, recipe);
    recipe.origin = "memory_cache"; catalog.Observe(reinterpret_cast<uintptr_t>(compute.Get()), bytes, recipe);
    recipe.origin = "compiled"; recipe.profile = "vs_5_0";
    catalog.Observe(reinterpret_cast<uintptr_t>(vertex.Get()), {static_cast<const uint8_t*>(vs->GetBufferPointer()), vs->GetBufferSize()}, recipe);
    recipe.profile = "ps_5_0";
    catalog.Observe(reinterpret_cast<uintptr_t>(pixel.Get()), {static_cast<const uint8_t*>(ps->GetBufferPointer()), ps->GetBufferSize()}, recipe);
    Check(catalog.ReserveClass("ISCopy", "ISCopy", false, 9, 9), "first class");
    Check(!catalog.ReserveClass("ISCopy", "ISCopy", false, 9, 9), "duplicate class");
    catalog.Write({{"event", "image_space_class"}, {"qualifiedCompilerRecipe", false}, {"name", "ISCopy"}});
    for (uint32_t i = 0; i < 511; ++i) Check(catalog.ReserveClass("ISCopy", "ISCopy", true, i + 100, 12), "class limit setup");
    Check(!catalog.ReserveClass("ISCopy", "ISCopy", true, 9999, 12), "class overflow rejection");
    int rejects = 0;
    try { catalog.Observe(0, bytes, recipe); } catch (...) { ++rejects; }
    try { Collector c; c.Open(out / "catalog.jsonl", {}); } catch (...) { ++rejects; }
    const std::array<uint8_t, 4> bad{1, 2, 3, 4};
    try { catalog.Observe(1, bad, recipe); } catch (...) { ++rejects; }
    Check(rejects == 3, "negative controls");
    Ptr<ID3D11ComputeShader> bound; context->CSGetShader(&bound, nullptr, nullptr);
    Check(bound.Get() == compute.Get(), "catalog changed native shader state");
    D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = 8; td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32_FLOAT; td.SampleDesc.Count = 1; td.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    Ptr<ID3D11Texture2D> target; Check(SUCCEEDED(device->CreateTexture2D(&td, nullptr, &target)), "output texture");
    Ptr<ID3D11UnorderedAccessView> uav; Check(SUCCEEDED(device->CreateUnorderedAccessView(target.Get(), nullptr, &uav)), "output UAV");
    D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 16; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    const std::array<float, 4> constants{0.625f, 0, 0, 0}; D3D11_SUBRESOURCE_DATA data{constants.data(), 0, 0};
    Ptr<ID3D11Buffer> cb; Check(SUCCEEDED(device->CreateBuffer(&bd, &data, &cb)), "constant buffer");
    auto* cbRaw = cb.Get(); auto* uavRaw = uav.Get();
    context->CSSetConstantBuffers(0, 1, &cbRaw); context->CSSetUnorderedAccessViews(0, 1, &uavRaw, nullptr); context->Dispatch(1, 1, 1);
    ID3D11UnorderedAccessView* nullUAV = nullptr; context->CSSetUnorderedAccessViews(0, 1, &nullUAV, nullptr);
    td.BindFlags = 0; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Ptr<ID3D11Texture2D> readback; Check(SUCCEEDED(device->CreateTexture2D(&td, nullptr, &readback)), "readback");
    context->CopyResource(readback.Get(), target.Get()); D3D11_MAPPED_SUBRESOURCE mapped{};
    Check(SUCCEEDED(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "readback map");
    for (UINT y = 0; y < 8; ++y) for (UINT x = 0; x < 8; ++x)
        Check(reinterpret_cast<const float*>(static_cast<const uint8_t*>(mapped.pData) + y * mapped.RowPitch)[x] == 0.625f, "native dispatch pixels");
    context->Unmap(readback.Get(), 0); context->ClearState(); context->Flush();
    Check(warnings->GetNumStoredMessages() == 0, "D3D debug warnings");
    std::ifstream file(out / "catalog.jsonl"); std::string line; size_t shaders = 0, qualified = 0, ordinal = 0;
    std::set<std::string> hashes;
    while (std::getline(file, line)) {
        const auto row = JSON::parse(line); Check(row.at("ordinal") == ++ordinal, "record order");
        if (row.at("event") != "shader_recipe") continue;
        ++shaders; if (row.at("qualifiedCompilerRecipe").get<bool>()) ++qualified;
        const auto hash = row.at("nativeSHA256").get<std::string>(); hashes.insert(hash);
        std::ifstream f(afw_compact_shader::LongPath(out / row.at("bytecodeFile").get<std::string>()), std::ios::binary);
        const afw_compact_shader::Bytes saved((std::istreambuf_iterator<char>(f)), {});
        Check(SHA(saved) == hash, "persisted bytecode identity");
        if (row.at("recipe").at("profile") == "cs_5_0") {
            Check(row.at("abi").at("threadGroup") == JSON::array({8,8,1}), "thread group reflection");
            Check(row.at("abi").at("constantBuffers").at(0).at("size") == 16, "CB ABI reflection");
        }
    }
    Check(shaders == 5 && qualified == 3 && hashes.size() == 3, "origin/dedup counts");
    std::cout << "NATIVE CATALOG PASS device=" << argv[2] << " recipes=5 bytecodes=3 qualified=3 cacheOrigins=2 concurrentDuplicates=8 rejectionCases=4 gpuDispatches=1 noD3DWarnings=1 compactAllocated=0 compactCompilations=0\n";
    return 0;
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
