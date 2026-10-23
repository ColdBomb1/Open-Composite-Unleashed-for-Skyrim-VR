#include "../src/AFWNativeCatalogReplay.h"
#include <atomic>
#include <iostream>
#include <thread>
#include <mutex>

int main(int argc, char** argv) try {
    using namespace afw_native_replay;
    if (argc != 4) throw std::runtime_error("usage: replay frozenRoot jobJSON outputJSONL");
    std::ifstream jobFile(argv[2]); const auto job = JSON::parse(jobFile);
    std::array<wchar_t, 32768> compilerPath{}; const auto compiler = GetModuleHandleW(L"D3DCompiler_47.dll");
    const auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
    // &D3DCompile may identify this executable's import thunk. Resolve and call
    // the actual loaded DLL export whose bytes are checked against the capture.
    if (!compile || !GetModuleFileNameW(compiler, compilerPath.data(), DWORD(compilerPath.size())))
        throw std::runtime_error("compiler identity path");
    std::ifstream compilerFile(std::filesystem::path(compilerPath.data()), std::ios::binary);
    Bytes compilerBytes((std::istreambuf_iterator<char>(compilerFile)), {});
    if (Hash(compilerBytes) != job.at("compilerSHA256").get<std::string>()) {
        std::cerr << "compiler path=" << std::filesystem::path(compilerPath.data()).string() << " SHA256=" << Hash(compilerBytes) << '\n';
        throw std::runtime_error("compiler identity mismatch");
    }
    const FrozenSources sources(std::filesystem::absolute(argv[1]), job.at("sources"));
    const auto& requests = job.at("requests");
    std::ofstream output(afw_compact_shader::LongPath(std::filesystem::absolute(argv[3])), std::ios::binary | std::ios::trunc);
    if (!output) throw std::runtime_error("replay output");
    std::atomic<size_t> next{}, matched{}, failed{}, compiled{}; std::mutex write;
    std::vector<std::thread> workers;
    for (unsigned i = 0; i < (std::min)(8u, (std::max)(1u, std::thread::hardware_concurrency())); ++i) workers.emplace_back([&] {
        for (;;) {
            const auto index = next.fetch_add(1); if (index >= requests.size()) return;
            JSON result;
            try { result = sources.Reproduce(requests[index], compile); }
            catch (const std::exception& e) { result = {{"ordinal", requests[index].at("ordinal")}, {"matched", false}, {"compiled", false}, {"error", e.what()}}; }
            if (result.at("compiled")) ++compiled;
            if (result.at("matched")) ++matched; else ++failed;
            std::lock_guard lock(write); output << result.dump(-1, ' ', false, JSON::error_handler_t::replace) << '\n'; output.flush();
        }
    });
    for (auto& worker : workers) worker.join();
    if (!output) throw std::runtime_error("replay output write");
    std::cout << "NATIVE REPLAY requests=" << requests.size() << " compiled=" << compiled << " matched=" << matched
              << " rejected=" << failed << " compactAllocated=0 gameLaunched=0\n";
    // Mismatches are data about unqualified cache recipes, not an executable
    // failure. Callers must inspect each result before granting qualification.
    return 0;
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
