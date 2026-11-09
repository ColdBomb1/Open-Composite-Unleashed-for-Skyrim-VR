#pragma once
// Only the game's config, logger and diagnostic sink are substituted. The GPU
// test compiles the production wrapper and uses the real D3D11/NGX implementation.
#ifndef OCU_DLSS_SELF_TEST
#error Test support must not enter the runtime build
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <cstdint>
#include <cstdio>

#define OOVR_LOG(message) std::printf("%s\n", message)
#define OOVR_LOGF(...) do { std::printf(__VA_ARGS__); std::printf("\n"); } while (0)
struct DlssTestConfig {
    float fsrShadingChangeScale=1, fsrAccumulation=.333f, fsrMinDisocclusion=-.333f;
    float Fsr3ShadingChangeScale() const { return fsrShadingChangeScale; }
    float Fsr3ReactivenessScale() const { return 1; }
    float Fsr3AccumulationPerFrame() const { return fsrAccumulation; }
    float Fsr3MinDisocclusionAccumulation() const { return fsrMinDisocclusion; }
    float fsrVelocityFactor=1;
    float Fsr3VelocityFactor() const { return fsrVelocityFactor; }
    int quality = 1, model = 11, mode = 3;
    bool outputResolutionMotion = false; // Test-only SDK contract experiment.
    float legacySharpness = -1; // Test-only reproduction of the original out-of-range value.
    int DlssPreset() const { return quality; }
    int DlssRenderPreset() const { return model; }
    int DlssModeOverride() const { return mode; }
    bool DlssNgxVerboseLogging() const { return false; }
};
inline DlssTestConfig oovr_global_configuration;
struct ASWProvider {
    struct CaptureUpscaleParams {
        int kind = 0, handleIndex = 0, preset = 0, model = 0;
        uint32_t featureFlags = 0, renderW = 0, renderH = 0, outputW = 0, outputH = 0;
        float jitter[2] = {}, mvScale[2] = {}, deltaTimeMs = 0;
        float nearZ = 0, farZ = 0, sharpness = 0;
        bool reset = false, temporalAFW = false, dispatchOK = false;
    } last;
    unsigned evaluations = 0;
    ID3D11Texture2D* lastDepth = nullptr; // borrowed until the next dispatch/shutdown
    bool NativeCaptureArmed() const { return true; }
    void CaptureUpscalerDispatch(int, ID3D11DeviceContext*, const CaptureUpscaleParams& p,
        ID3D11Texture2D** inputs) { last = p; lastDepth = inputs[2]; ++evaluations; }
};
inline ASWProvider dlssTestRecorder;
inline ASWProvider* g_aswProvider = &dlssTestRecorder;
