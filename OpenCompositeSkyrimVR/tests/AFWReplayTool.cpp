// Deterministic GPU replay tool for one AFWCaptures/Capture-* bundle.
//
// Build from a Visual Studio x64 developer prompt:
//   cl /nologo /EHsc /O2 /std:c++17 /Fe:gpu_afw_replay.exe AFWReplayTool.cpp /link d3d11.lib d3dcompiler.lib dxgi.lib
//
// Usage:
//   gpu_afw_replay.exe <capture-folder> [options]
// Options:
//   --mv-scale <n>             Override captured AFW motion-vector scale.
//   --mv-scale-x <n>           Override only horizontal MV scale in the shader.
//   --mv-scale-y <n>           Override only vertical MV scale in the shader.
//   --rotation-scale <n>       Scale captured rotation away from identity.
//   --pose-yaw-radians <n>     Replace captured pose rotation with direct Y-axis yaw.
//   --translation-scale <n>    Multiply the captured matrix translation.
//   --transpose-matrix         Transpose the captured pose matrix.
//   --invert-matrix            Invert the captured pose matrix.
//   --z-conjugate              Apply F*M*F with F=diag(1,1,-1,1).
//   --no-confidence-blend      Use warped color whenever reprojection is valid.
//   --forward-splat            Overlay a source-to-target depth-tested forward warp.
//   --forward-splat-other-eye  Overlay current other-eye color/depth in target-eye space.
//   --splat-radius <0|1>       Forward-warp footprint radius (default: 0).
//   --target-motion-vectors    Diagnostic oracle: use the real target frame's MV.
//   --source-motion-vectors    Force previous same-eye MV on guide-layout captures.
//   --other-eye-motion-vectors Use current authoritative other-eye MV guidance.
//   --other-eye-fov-remap      Sample other-eye MV at the matching tangent-space ray.
//   --other-eye-depth-remap    Include stereo pose and source depth in that remap.
//   --other-eye-vector-transform  Convert the other-eye MV endpoint into source-eye UV.
//   --other-eye-translation-scale <n>  Metres-to-depth units for stereo remap.
//   --history-mv-weight <n>     Blend previous same-eye MV into other-eye guidance.
//   --history-mv-reject <n>     Use same-eye MV when guide disagreement exceeds n UV.
//   --guide-reject <n>           Override a captured runtime guide rejection threshold.
//   --camera-residual-threshold <n>  Relative squared threshold for temporal object residuals.
//   --camera-residual-scale <n>   Scale temporal object residuals after exact camera reprojection.
//   --point-sampling             Use nearest-neighbour sampling instead of bilinear.
//   --mv-iterations <1..4>     Fixed-point iterations for temporal MV advection.
//   --mv-advection <n>         Fraction of the predicted displacement used to advect MV.
//   --capture-fit-mv           Diagnostic affine fit from source MV to this capture's target MV.
//   --tag <name>               Output filename stem (default: offline_replay).

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <DirectXMath.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

namespace fs = std::filesystem;

struct TextureHeader {
    char magic[8];
    uint32_t version;
    uint32_t headerBytes;
    uint32_t width;
    uint32_t height;
    uint32_t dxgiFormat;
    uint32_t bytesPerPixel;
    uint32_t packedRowBytes;
};
static_assert(sizeof(TextureHeader) == 36);

struct TextureDump {
    TextureHeader header = {};
    std::vector<uint8_t> pixels;
};

struct ReplayOptions {
    fs::path captureFolder;
    std::string tag = "offline_replay";
    bool overrideMvScale = false;
    float mvScale = 0.0f;
    bool overrideMvScaleX = false;
    bool overrideMvScaleY = false;
    float mvScaleX = 0.0f;
    float mvScaleY = 0.0f;
    float rotationScale = 1.0f;
    bool overridePoseYaw = false;
    float poseYawRadians = 0.0f;
    float translationScale = 1.0f;
    bool transposeMatrix = false;
    bool invertMatrix = false;
    bool zConjugate = false;
    bool noConfidenceBlend = false;
    bool forwardSplat = false;
    bool forwardSplatOtherEye = false;
    int splatRadius = 0;
    bool targetMotionVectors = false;
    bool sourceMotionVectors = false;
    bool otherEyeMotionVectors = false;
    bool otherEyeFovRemap = false;
    bool otherEyeDepthRemap = false;
    bool otherEyeVectorTransform = false;
    float otherEyeTranslationScale = 72.0f;
    float historyMvWeight = 0.0f;
    float historyMvReject = 0.0f;
    bool overrideGuideReject = false;
    float guideReject = 0.0f;
    bool overrideCameraResidualThreshold = false;
    float cameraResidualThreshold = 0.0025f;
    bool overrideCameraResidualScale = false;
    float cameraResidualScale = 1.0f;
    bool pointSampling = false;
    int mvIterations = 1;
    float mvAdvection = 1.0f;
    bool captureFitMv = false;
};

static const char* kForwardScatterHLSL = R"(
Texture2D<float4> prevColor     : register(t0);
Texture2D<float2> motionVectors : register(t1);
Texture2D<float>  depthTex      : register(t2);
RWTexture2D<float4> output      : register(u0);
RWTexture2D<uint> atomicDepth   : register(u1);
SamplerState linearClamp        : register(s0);

cbuffer WarpParams : register(b0) {
    row_major float4x4 poseDeltaMatrix; // SOURCE view -> TARGET view in this pass
    float2 resolution;
    float nearZ, farZ;
    float targetFovTanLeft, targetFovTanRight, targetFovTanUp, targetFovTanDown;
    float sourceFovTanLeft, sourceFovTanRight, sourceFovTanUp, sourceFovTanDown;
    float depthScale;
    float edgeFadeWidth;
    float nearFadeDepth;
    float debugMode;
    float2 depthResolution;
    float2 sourceFlip;
    float2 targetFlip;
    float mvScale;
    float temporalMode;
};

float LinearizeDepth(float d) {
    float denom = farZ - d * (farZ - nearZ);
    return (abs(denom) > 0.0001) ? (nearZ * farZ / denom) : farZ;
}

bool ProjectSourceToTarget(float2 sourceUV, float linearDepth,
    out float2 targetUV, out float targetDepth) {
    float scaledDepth = max(linearDepth * depthScale, 0.001);
    float tanX = lerp(sourceFovTanLeft, sourceFovTanRight, sourceUV.x);
    float tanY = lerp(sourceFovTanUp, sourceFovTanDown, sourceUV.y);
    float3 sourceViewPos = float3(tanX * scaledDepth, tanY * scaledDepth, -scaledDepth);
    float3 targetViewPos = mul(poseDeltaMatrix, float4(sourceViewPos, 1.0)).xyz;
    targetDepth = -targetViewPos.z;
    if (targetDepth <= 0.001) {
        targetUV = float2(-2.0, -2.0);
        return false;
    }
    float targetTanX = targetViewPos.x / targetDepth;
    float targetTanY = targetViewPos.y / targetDepth;
    targetUV = float2(
        (targetTanX - targetFovTanLeft) / (targetFovTanRight - targetFovTanLeft),
        (targetTanY - targetFovTanUp) / (targetFovTanDown - targetFovTanUp));
    return true;
}

bool GetForwardSample(uint2 sourcePixel, out float2 targetUV,
    out float targetDepth, out float4 color) {
    float2 textureUV = ((float2)sourcePixel + 0.5) / resolution;
    float2 sourceUV = lerp(textureUV, 1.0 - textureUV, sourceFlip);
    float2 depthTextureUV = lerp(sourceUV, 1.0 - sourceUV, sourceFlip);
    int2 depthMax = int2((int)depthResolution.x - 1, (int)depthResolution.y - 1);
    int2 depthPixel = clamp((int2)(depthTextureUV * depthResolution), int2(0, 0), depthMax);
    float linearDepth = LinearizeDepth(depthTex[depthPixel]);
    if (!ProjectSourceToTarget(sourceUV, linearDepth, targetUV, targetDepth))
        return false;

    float2 mv = motionVectors[sourcePixel];
    if (sourceFlip.y > 0.5)
        mv.y = -mv.y;
    // The captured backward shader uses sourceUV = poseBackward(targetUV) -
    // mv*mvScale. Its first-order inverse is targetUV = poseForward(sourceUV)
    // + mv*mvScale. A captured override of -0.45 therefore moves the forward
    // sample in the same direction as the validated +0.45 backward candidate.
    targetUV += mv * mvScale;
    color = prevColor[sourcePixel];
    return !any(targetUV < 0.0) && !any(targetUV >= 1.0);
}

[numthreads(8, 8, 1)]
void CSClearDepth(uint3 tid : SV_DispatchThreadID) {
    if (tid.x < (uint)resolution.x && tid.y < (uint)resolution.y)
        atomicDepth[tid.xy] = 0xffffffffu;
}

[numthreads(8, 8, 1)]
void CSForwardDepth(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
    float2 targetUV;
    float targetDepth;
    float4 color;
    if (!GetForwardSample(tid.xy, targetUV, targetDepth, color))
        return;
    uint packedDepth = asuint(max(targetDepth, 0.001));
    int2 center = int2(floor(targetUV * resolution));
    const int radius = __SPLAT_RADIUS__;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            int2 pixel = center + int2(x, y);
            if (all(pixel >= 0) && pixel.x < (int)resolution.x && pixel.y < (int)resolution.y)
                InterlockedMin(atomicDepth[pixel], packedDepth);
        }
    }
}

[numthreads(8, 8, 1)]
void CSForwardColor(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= (uint)resolution.x || tid.y >= (uint)resolution.y)
        return;
    float2 targetUV;
    float targetDepth;
    float4 color;
    if (!GetForwardSample(tid.xy, targetUV, targetDepth, color))
        return;
    uint packedDepth = asuint(max(targetDepth, 0.001));
    int2 center = int2(floor(targetUV * resolution));
    const int radius = __SPLAT_RADIUS__;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            int2 pixel = center + int2(x, y);
            if (all(pixel >= 0) && pixel.x < (int)resolution.x && pixel.y < (int)resolution.y
                && atomicDepth[pixel] == packedDepth)
                output[pixel] = color;
        }
    }
}
)";

template <typename T>
void Release(T*& object)
{
    if (object) {
        object->Release();
        object = nullptr;
    }
}

bool ReadBinary(const fs::path& path, std::vector<uint8_t>& bytes)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
        return false;
    const std::streamsize size = file.tellg();
    if (size < 0)
        return false;
    bytes.resize(static_cast<size_t>(size));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), size);
    return file.good();
}

bool ReadManifestFloat4(const fs::path& path, const char* key, float values[4])
{
    std::vector<uint8_t> bytes;
    if (!ReadBinary(path, bytes))
        return false;
    const std::string json(bytes.begin(), bytes.end());
    const std::string needle = std::string("\"") + key + "\"";
    size_t position = json.find(needle);
    if (position == std::string::npos)
        return false;
    position = json.find('[', position + needle.size());
    if (position == std::string::npos)
        return false;
    const char* cursor = json.c_str() + position + 1;
    for (int i = 0; i < 4; ++i) {
        char* end = nullptr;
        values[i] = std::strtof(cursor, &end);
        if (end == cursor)
            return false;
        cursor = end;
        if (i < 3) {
            while (*cursor && *cursor != ',')
                ++cursor;
            if (*cursor != ',')
                return false;
            ++cursor;
        }
    }
    return true;
}

bool ParseJsonFloatArray(const std::string& json, size_t start,
    float* values, int count, size_t* endPosition = nullptr)
{
    size_t position = json.find('[', start);
    if (position == std::string::npos)
        return false;
    const char* cursor = json.c_str() + position + 1;
    for (int i = 0; i < count; ++i) {
        char* end = nullptr;
        values[i] = std::strtof(cursor, &end);
        if (end == cursor)
            return false;
        cursor = end;
        if (i < count - 1) {
            while (*cursor && *cursor != ',')
                ++cursor;
            if (*cursor != ',')
                return false;
            ++cursor;
        }
    }
    if (endPosition)
        *endPosition = static_cast<size_t>(cursor - json.c_str());
    return true;
}

bool ReadManifestPose(const fs::path& path, const char* key, float pose[7])
{
    std::vector<uint8_t> bytes;
    if (!ReadBinary(path, bytes))
        return false;
    const std::string json(bytes.begin(), bytes.end());
    size_t position = json.find(std::string("\"") + key + "\"");
    if (position == std::string::npos)
        return false;
    position = json.find("\"orientation\"", position);
    size_t afterOrientation = 0;
    if (position == std::string::npos
        || !ParseJsonFloatArray(json, position, pose, 4, &afterOrientation))
        return false;
    position = json.find("\"position\"", afterOrientation);
    return position != std::string::npos
        && ParseJsonFloatArray(json, position, pose + 4, 3);
}

void BuildPoseDeltaMatrix(const float oldPose[7], const float newPose[7],
    float translationScale, float matrix[16])
{
    const float inverseNew[4] = {
        -newPose[0], -newPose[1], -newPose[2], newPose[3]
    };
    auto multiplyQuaternion = [](const float a[4], const float b[4], float out[4]) {
        out[3] = a[3] * b[3] - a[0] * b[0]
            - a[1] * b[1] - a[2] * b[2];
        out[0] = a[3] * b[0] + a[0] * b[3]
            + a[1] * b[2] - a[2] * b[1];
        out[1] = a[3] * b[1] - a[0] * b[2]
            + a[1] * b[3] + a[2] * b[0];
        out[2] = a[3] * b[2] + a[0] * b[1]
            - a[1] * b[0] + a[2] * b[3];
    };
    float rotation[4];
    multiplyQuaternion(inverseNew, oldPose, rotation);

    const float difference[3] = {
        oldPose[4] - newPose[4],
        oldPose[5] - newPose[5],
        oldPose[6] - newPose[6]
    };
    const float qx = inverseNew[0], qy = inverseNew[1];
    const float qz = inverseNew[2], qw = inverseNew[3];
    const float cx = qy * difference[2] - qz * difference[1] + qw * difference[0];
    const float cy = qz * difference[0] - qx * difference[2] + qw * difference[1];
    const float cz = qx * difference[1] - qy * difference[0] + qw * difference[2];
    const float translation[3] = {
        difference[0] + 2.0f * (qy * cz - qz * cy),
        difference[1] + 2.0f * (qz * cx - qx * cz),
        difference[2] + 2.0f * (qx * cy - qy * cx)
    };

    const float rx = rotation[0], ry = rotation[1];
    const float rz = rotation[2], rw = rotation[3];
    matrix[0] = 1 - 2 * (ry * ry + rz * rz);
    matrix[1] = 2 * (rx * ry - rw * rz);
    matrix[2] = 2 * (rx * rz + rw * ry);
    matrix[3] = translation[0] * translationScale;
    matrix[4] = 2 * (rx * ry + rw * rz);
    matrix[5] = 1 - 2 * (rx * rx + rz * rz);
    matrix[6] = 2 * (ry * rz - rw * rx);
    matrix[7] = translation[1] * translationScale;
    matrix[8] = 2 * (rx * rz - rw * ry);
    matrix[9] = 2 * (ry * rz + rw * rx);
    matrix[10] = 1 - 2 * (rx * rx + ry * ry);
    matrix[11] = translation[2] * translationScale;
    matrix[12] = matrix[13] = matrix[14] = 0.0f;
    matrix[15] = 1.0f;
}

void RotateVector(const float quaternion[4], const float input[3], float output[3])
{
    const float qx = quaternion[0], qy = quaternion[1];
    const float qz = quaternion[2], qw = quaternion[3];
    const float cx = qy * input[2] - qz * input[1] + qw * input[0];
    const float cy = qz * input[0] - qx * input[2] + qw * input[1];
    const float cz = qx * input[1] - qy * input[0] + qw * input[2];
    output[0] = input[0] + 2.0f * (qy * cz - qz * cy);
    output[1] = input[1] + 2.0f * (qz * cx - qx * cz);
    output[2] = input[2] + 2.0f * (qx * cy - qy * cx);
}

bool LoadTexture(const fs::path& path, TextureDump& texture)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::fprintf(stderr, "ERROR: cannot open %s\n", path.string().c_str());
        return false;
    }
    file.read(reinterpret_cast<char*>(&texture.header), sizeof(texture.header));
    if (!file || std::memcmp(texture.header.magic, "AFWTEX1", 7) != 0
        || texture.header.version != 1
        || texture.header.headerBytes < sizeof(TextureHeader)
        || texture.header.packedRowBytes
            != texture.header.width * texture.header.bytesPerPixel) {
        std::fprintf(stderr, "ERROR: invalid AFWTEX1 header in %s\n", path.string().c_str());
        return false;
    }
    file.seekg(texture.header.headerBytes);
    const size_t size = static_cast<size_t>(texture.header.packedRowBytes)
        * texture.header.height;
    texture.pixels.resize(size);
    file.read(reinterpret_cast<char*>(texture.pixels.data()),
        static_cast<std::streamsize>(size));
    if (!file) {
        std::fprintf(stderr, "ERROR: truncated texture %s\n", path.string().c_str());
        return false;
    }
    return true;
}

bool WriteBitmap(const fs::path& path, const uint8_t* rgba, uint32_t width,
    uint32_t height, uint32_t stride)
{
    const uint32_t rowBytes = width * 3;
    const uint32_t paddedRowBytes = (rowBytes + 3) & ~3u;
    const uint32_t imageBytes = paddedRowBytes * height;
    uint8_t header[54] = {};
    header[0] = 'B';
    header[1] = 'M';
    const uint32_t fileBytes = sizeof(header) + imageBytes;
    const uint32_t pixelOffset = sizeof(header);
    const uint32_t dibBytes = 40;
    const int32_t signedWidth = static_cast<int32_t>(width);
    const int32_t signedHeight = -static_cast<int32_t>(height);
    const uint16_t planes = 1;
    const uint16_t bits = 24;
    std::memcpy(header + 2, &fileBytes, 4);
    std::memcpy(header + 10, &pixelOffset, 4);
    std::memcpy(header + 14, &dibBytes, 4);
    std::memcpy(header + 18, &signedWidth, 4);
    std::memcpy(header + 22, &signedHeight, 4);
    std::memcpy(header + 26, &planes, 2);
    std::memcpy(header + 28, &bits, 2);
    std::memcpy(header + 34, &imageBytes, 4);

    std::ofstream file(path, std::ios::binary);
    if (!file)
        return false;
    file.write(reinterpret_cast<const char*>(header), sizeof(header));
    std::vector<uint8_t> row(paddedRowBytes, 0);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* source = rgba + static_cast<size_t>(y) * stride;
        for (uint32_t x = 0; x < width; ++x) {
            row[x * 3 + 0] = source[x * 4 + 2];
            row[x * 3 + 1] = source[x * 4 + 1];
            row[x * 3 + 2] = source[x * 4 + 0];
        }
        file.write(reinterpret_cast<const char*>(row.data()), paddedRowBytes);
    }
    return file.good();
}

bool CreateTextureAndSRV(ID3D11Device* device, const TextureDump& dump,
    ID3D11Texture2D** texture, ID3D11ShaderResourceView** view)
{
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = dump.header.width;
    desc.Height = dump.header.height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = static_cast<DXGI_FORMAT>(dump.header.dxgiFormat);
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data = {};
    data.pSysMem = dump.pixels.data();
    data.SysMemPitch = dump.header.packedRowBytes;
    HRESULT hr = device->CreateTexture2D(&desc, &data, texture);
    if (FAILED(hr))
        return false;
    hr = device->CreateShaderResourceView(*texture, nullptr, view);
    return SUCCEEDED(hr);
}

void PrintComparison(const char* label, const std::vector<uint8_t>& actual,
    const std::vector<uint8_t>& reference)
{
    if (actual.size() != reference.size()) {
        std::printf("%s: size mismatch\n", label);
        return;
    }
    double absoluteSum = 0.0;
    double squaredSum = 0.0;
    uint64_t differing = 0;
    for (size_t i = 0; i < actual.size(); ++i) {
        const int difference = static_cast<int>(actual[i]) - reference[i];
        absoluteSum += std::abs(difference);
        squaredSum += static_cast<double>(difference) * difference;
        differing += difference != 0;
    }
    const double mae = absoluteSum / actual.size();
    const double mse = squaredSum / actual.size();
    const double psnr = mse > 0.0
        ? 10.0 * std::log10((255.0 * 255.0) / mse)
        : std::numeric_limits<double>::infinity();
    std::printf("%s: MAE=%.6f bytes, PSNR=%.3f dB, differing=%llu/%zu\n",
        label, mae, psnr, static_cast<unsigned long long>(differing), actual.size());
}

bool ParseOptions(int argc, char** argv, ReplayOptions& options)
{
    if (argc < 2)
        return false;
    options.captureFolder = argv[1];
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&](float& output) {
            if (++i >= argc)
                return false;
            output = std::strtof(argv[i], nullptr);
            return true;
        };
        if (arg == "--mv-scale") {
            if (!value(options.mvScale)) return false;
            options.overrideMvScale = true;
        } else if (arg == "--mv-scale-x") {
            if (!value(options.mvScaleX)) return false;
            options.overrideMvScaleX = true;
        } else if (arg == "--mv-scale-y") {
            if (!value(options.mvScaleY)) return false;
            options.overrideMvScaleY = true;
        } else if (arg == "--rotation-scale") {
            if (!value(options.rotationScale)) return false;
        } else if (arg == "--pose-yaw-radians") {
            if (!value(options.poseYawRadians)) return false;
            options.overridePoseYaw = true;
        } else if (arg == "--translation-scale") {
            if (!value(options.translationScale)) return false;
        } else if (arg == "--transpose-matrix") {
            options.transposeMatrix = true;
        } else if (arg == "--invert-matrix") {
            options.invertMatrix = true;
        } else if (arg == "--z-conjugate") {
            options.zConjugate = true;
        } else if (arg == "--no-confidence-blend") {
            options.noConfidenceBlend = true;
        } else if (arg == "--forward-splat") {
            options.forwardSplat = true;
        } else if (arg == "--forward-splat-other-eye") {
            options.forwardSplat = true;
            options.forwardSplatOtherEye = true;
        } else if (arg == "--splat-radius") {
            if (++i >= argc) return false;
            options.splatRadius = std::atoi(argv[i]);
            if (options.splatRadius < 0 || options.splatRadius > 1)
                return false;
        } else if (arg == "--target-motion-vectors") {
            options.targetMotionVectors = true;
        } else if (arg == "--source-motion-vectors") {
            options.sourceMotionVectors = true;
        } else if (arg == "--other-eye-motion-vectors") {
            options.otherEyeMotionVectors = true;
        } else if (arg == "--other-eye-fov-remap") {
            options.otherEyeFovRemap = true;
        } else if (arg == "--other-eye-depth-remap") {
            options.otherEyeDepthRemap = true;
            options.otherEyeFovRemap = true;
        } else if (arg == "--other-eye-vector-transform") {
            options.otherEyeVectorTransform = true;
            options.otherEyeFovRemap = true;
        } else if (arg == "--other-eye-translation-scale") {
            if (!value(options.otherEyeTranslationScale)) return false;
        } else if (arg == "--history-mv-weight") {
            if (!value(options.historyMvWeight)) return false;
        } else if (arg == "--history-mv-reject") {
            if (!value(options.historyMvReject)) return false;
        } else if (arg == "--guide-reject") {
            if (!value(options.guideReject)) return false;
            options.overrideGuideReject = true;
        } else if (arg == "--camera-residual-threshold") {
            if (!value(options.cameraResidualThreshold)) return false;
            options.overrideCameraResidualThreshold = true;
        } else if (arg == "--camera-residual-scale") {
            if (!value(options.cameraResidualScale)) return false;
            options.overrideCameraResidualScale = true;
        } else if (arg == "--point-sampling") {
            options.pointSampling = true;
        } else if (arg == "--mv-iterations") {
            if (++i >= argc) return false;
            options.mvIterations = std::atoi(argv[i]);
            if (options.mvIterations < 1 || options.mvIterations > 4)
                return false;
        } else if (arg == "--mv-advection") {
            if (!value(options.mvAdvection)) return false;
        } else if (arg == "--capture-fit-mv") {
            options.captureFitMv = true;
        } else if (arg == "--tag") {
            if (++i >= argc) return false;
            options.tag = argv[i];
        } else {
            std::fprintf(stderr, "ERROR: unknown option %s\n", arg.c_str());
            return false;
        }
    }
    return true;
}

int main(int argc, char** argv)
{
    ReplayOptions options;
    if (!ParseOptions(argc, argv, options)) {
        std::fprintf(stderr,
            "Usage: gpu_afw_replay.exe <capture-folder> [--mv-scale n] "
            "[--mv-scale-x n] [--mv-scale-y n] [--rotation-scale n] "
            "[--pose-yaw-radians n] "
            "[--translation-scale n] [--transpose-matrix] [--invert-matrix] "
            "[--z-conjugate] [--no-confidence-blend] [--forward-splat] "
            "[--forward-splat-other-eye] "
            "[--splat-radius 0|1] [--target-motion-vectors] [--source-motion-vectors] "
            "[--other-eye-motion-vectors] [--other-eye-fov-remap] "
            "[--other-eye-depth-remap] [--other-eye-vector-transform] "
            "[--other-eye-translation-scale n] "
            "[--history-mv-weight n] [--history-mv-reject n] "
            "[--guide-reject n] [--camera-residual-threshold n] "
            "[--camera-residual-scale n] "
            "[--point-sampling] "
            "[--mv-iterations 1..4] "
            "[--mv-advection n] [--capture-fit-mv] "
            "[--tag name]\n");
        return 2;
    }
    const bool useHistoryMvExperiment = std::abs(options.historyMvWeight) > 0.000001f
        || options.historyMvReject > 0.0f;
    std::error_code constantsSizeError;
    const uintmax_t capturedConstantsBytes = fs::file_size(
        options.captureFolder / "warp_constants.bin", constantsSizeError);
    const bool capturedGuideLayout = !constantsSizeError
        && (capturedConstantsBytes == 192 || capturedConstantsBytes == 208
            || capturedConstantsBytes == 336);
    const bool replayCapturedGuide = capturedGuideLayout
        && !options.targetMotionVectors && !options.sourceMotionVectors
        && !options.otherEyeMotionVectors;
    const bool bindHistoryMv = useHistoryMvExperiment || replayCapturedGuide;

    TextureDump sourceColor, sourceDepth, sourceMv, historyMv, targetColor, capturedWarp;
    TextureDump forwardColor, forwardDepth;
    if (!LoadTexture(options.captureFolder / "source_color.afwtex", sourceColor)
        || !LoadTexture(options.captureFolder / "source_depth.afwtex", sourceDepth)
        || !LoadTexture(options.captureFolder / "native_target_color.afwtex", targetColor)
        || !LoadTexture(options.captureFolder / "warped_output.afwtex", capturedWarp))
        return 1;
    if (options.forwardSplatOtherEye
        && (!LoadTexture(options.captureFolder / "current_other_eye_color.afwtex",
                forwardColor)
            || !LoadTexture(options.captureFolder / "current_other_eye_depth.afwtex",
                forwardDepth)))
        return 1;

    const int selectedMvSources = (options.targetMotionVectors ? 1 : 0)
        + (options.sourceMotionVectors ? 1 : 0)
        + (options.otherEyeMotionVectors ? 1 : 0);
    if (selectedMvSources > 1) {
        std::fprintf(stderr,
            "ERROR: select only one alternate motion-vector source\n");
        return 1;
    }
    if (options.otherEyeFovRemap && !options.otherEyeMotionVectors) {
        std::fprintf(stderr,
            "ERROR: --other-eye-fov-remap requires --other-eye-motion-vectors\n");
        return 1;
    }
    if (useHistoryMvExperiment && !options.otherEyeMotionVectors) {
        std::fprintf(stderr,
            "ERROR: history MV options require --other-eye-motion-vectors\n");
        return 1;
    }
    const char* mvFilename = options.targetMotionVectors
        ? "native_target_motion_vectors.afwtex"
        : ((options.otherEyeMotionVectors || replayCapturedGuide)
            ? "current_other_eye_motion_vectors.afwtex"
            : "source_motion_vectors.afwtex");
    const fs::path mvPath = options.captureFolder / mvFilename;
    if (!LoadTexture(mvPath, sourceMv)) {
        sourceMv.header = sourceColor.header;
        sourceMv.header.dxgiFormat = DXGI_FORMAT_R16G16_FLOAT;
        sourceMv.header.bytesPerPixel = 4;
        sourceMv.header.packedRowBytes = sourceMv.header.width * 4;
        sourceMv.pixels.assign(static_cast<size_t>(sourceMv.header.packedRowBytes)
            * sourceMv.header.height, 0);
        std::printf("Motion-vector capture absent; replaying with a zero texture.\n");
    }
    if (bindHistoryMv
        && !LoadTexture(options.captureFolder / "source_motion_vectors.afwtex",
            historyMv))
        return 1;

    std::vector<uint8_t> constantsBytes;
    if (!ReadBinary(options.captureFolder / "warp_constants.bin", constantsBytes)
        || (constantsBytes.size() != 160 && constantsBytes.size() != 192
            && constantsBytes.size() != 208 && constantsBytes.size() != 336)) {
        std::fprintf(stderr,
            "ERROR: warp_constants.bin must be exactly 160, 192, 208, or 336 bytes\n");
        return 1;
    }
    float* constants = reinterpret_cast<float*>(constantsBytes.data());
    if (capturedGuideLayout
        && (options.targetMotionVectors || options.sourceMotionVectors))
        constants[47] = 0.0f;
    if (capturedGuideLayout && options.overrideGuideReject)
        constants[46] = options.guideReject;
    if (options.overrideMvScale)
        constants[38] = options.mvScale;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            const int index = row * 4 + column;
            const float identity = row == column ? 1.0f : 0.0f;
            constants[index] = identity
                + (constants[index] - identity) * options.rotationScale;
        }
    }
    if (options.overridePoseYaw) {
        const float c = std::cos(options.poseYawRadians);
        const float s = std::sin(options.poseYawRadians);
        for (int row = 0; row < 4; ++row)
            for (int column = 0; column < 4; ++column)
                constants[row * 4 + column] = row == column ? 1.0f : 0.0f;
        constants[0] = c;
        constants[2] = s;
        constants[8] = -s;
        constants[10] = c;
    }
    constants[3] *= options.translationScale;
    constants[7] *= options.translationScale;
    constants[11] *= options.translationScale;

    DirectX::XMFLOAT4X4 matrix;
    std::memcpy(&matrix, constants, sizeof(matrix));
    DirectX::XMMATRIX xm = DirectX::XMLoadFloat4x4(&matrix);
    if (options.transposeMatrix)
        xm = DirectX::XMMatrixTranspose(xm);
    if (options.invertMatrix)
        xm = DirectX::XMMatrixInverse(nullptr, xm);
    DirectX::XMStoreFloat4x4(&matrix, xm);
    std::memcpy(constants, &matrix, sizeof(matrix));
    if (options.zConjugate) {
        constants[2] = -constants[2];
        constants[6] = -constants[6];
        constants[8] = -constants[8];
        constants[9] = -constants[9];
        constants[11] = -constants[11];
    }

    std::vector<uint8_t> shaderBytes;
    if (!ReadBinary(options.captureFolder / "warp_shader.hlsl", shaderBytes)) {
        std::fprintf(stderr, "ERROR: cannot read warp_shader.hlsl\n");
        return 1;
    }
    std::string shaderSource(shaderBytes.begin(), shaderBytes.end());
    if (useHistoryMvExperiment) {
        const std::string textureAnchor =
            "Texture2D<float4> targetColor  : register(t3);";
        const std::string textureReplacement = textureAnchor
            + "\nTexture2D<float2> historyMotionVectors : register(t4);";
        size_t position = shaderSource.find(textureAnchor);
        if (position == std::string::npos) {
            std::fprintf(stderr,
                "ERROR: target texture declaration not found for history MV\n");
            return 1;
        }
        shaderSource.replace(position, textureAnchor.size(), textureReplacement);
    }
    if (options.overrideCameraResidualThreshold) {
        const std::string original = "sourceCameraMag2 * 0.0025";
        const std::string replacement = "sourceCameraMag2 * "
            + std::to_string(options.cameraResidualThreshold);
        const size_t position = shaderSource.find(original);
        if (position == std::string::npos) {
            std::fprintf(stderr, "ERROR: camera residual threshold not found\n");
            return 1;
        }
        shaderSource.replace(position, original.size(), replacement);
    }
    if (options.overrideCameraResidualScale) {
        const std::string original = "parallaxUV += objectResidual * mvScale;";
        const std::string replacement = "parallaxUV += objectResidual * (mvScale * "
            + std::to_string(options.cameraResidualScale) + ");";
        const size_t position = shaderSource.find(original);
        if (position == std::string::npos) {
            std::fprintf(stderr, "ERROR: camera residual scale expression not found\n");
            return 1;
        }
        shaderSource.replace(position, original.size(), replacement);
    }
    if (options.otherEyeFovRemap) {
        float otherFovRadians[4] = {};
        if (!ReadManifestFloat4(options.captureFolder / "manifest.json",
                "currentOtherEyeRenderFovRadians", otherFovRadians)) {
            std::fprintf(stderr,
                "ERROR: currentOtherEyeRenderFovRadians missing from manifest\n");
            return 1;
        }
        const float otherTanLeft = std::tan(otherFovRadians[0]);
        const float otherTanRight = std::tan(otherFovRadians[1]);
        const float otherTanUp = std::tan(otherFovRadians[2]);
        const float otherTanDown = std::tan(otherFovRadians[3]);
        const std::string original =
            "float2 mvCanonicalUV = saturate(parallaxUV);";
        std::string replacement =
            "float2 missingEyeMVUV = saturate(parallaxUV);\n"
            "        float missingEyeMVTanX = lerp(sourceFovTanLeft, "
            "sourceFovTanRight, missingEyeMVUV.x);\n"
            "        float missingEyeMVTanY = lerp(sourceFovTanUp, "
            "sourceFovTanDown, missingEyeMVUV.y);\n";
        if (options.otherEyeDepthRemap) {
            float targetPose[7] = {};
            float otherPose[7] = {};
            float targetToOther[16] = {};
            if (!ReadManifestPose(options.captureFolder / "manifest.json",
                    "nativeTargetRenderPose", targetPose)
                || !ReadManifestPose(options.captureFolder / "manifest.json",
                    "currentOtherEyeRenderPose", otherPose)) {
                std::fprintf(stderr,
                    "ERROR: current stereo poses missing from manifest\n");
                return 1;
            }
            BuildPoseDeltaMatrix(targetPose, otherPose,
                options.otherEyeTranslationScale, targetToOther);
            auto row = [&](int index) {
                return "float4(" + std::to_string(targetToOther[index]) + ","
                    + std::to_string(targetToOther[index + 1]) + ","
                    + std::to_string(targetToOther[index + 2]) + ","
                    + std::to_string(targetToOther[index + 3]) + ")";
            };
            replacement +=
                "        float2 missingEyeDepthUV = lerp(missingEyeMVUV, "
                "1.0 - missingEyeMVUV, sourceFlip);\n"
                "        int2 missingEyeDepthMax = int2((int)depthResolution.x - 1, "
                "(int)depthResolution.y - 1);\n"
                "        int2 missingEyeDepthPixel = clamp((int2)(missingEyeDepthUV "
                "* depthResolution), int2(0,0), missingEyeDepthMax);\n"
                "        float missingEyeGuideDepth = LinearizeDepth("
                "depthTex[missingEyeDepthPixel], nearZ, farZ) * depthScale;\n"
                "        float3 missingEyeGuidePos = float3(missingEyeMVTanX * "
                "missingEyeGuideDepth, missingEyeMVTanY * missingEyeGuideDepth, "
                "-missingEyeGuideDepth);\n"
                "        float4 missingEyeGuidePos4 = float4(missingEyeGuidePos, 1.0);\n"
                "        float3 otherEyeGuidePos = float3(dot(" + row(0)
                + ", missingEyeGuidePos4), dot(" + row(4)
                + ", missingEyeGuidePos4), dot(" + row(8)
                + ", missingEyeGuidePos4));\n"
                "        float otherEyeGuideTanX = otherEyeGuidePos.x / "
                "max(-otherEyeGuidePos.z, 0.001);\n"
                "        float otherEyeGuideTanY = otherEyeGuidePos.y / "
                "max(-otherEyeGuidePos.z, 0.001);\n"
                "        float2 mvCanonicalUV = float2((otherEyeGuideTanX - "
                + std::to_string(otherTanLeft) + ") / ("
                + std::to_string(otherTanRight - otherTanLeft)
                + "), (otherEyeGuideTanY - " + std::to_string(otherTanUp)
                + ") / (" + std::to_string(otherTanDown - otherTanUp) + "));";
        } else {
            replacement +=
                "        float2 mvCanonicalUV = float2((missingEyeMVTanX - "
                + std::to_string(otherTanLeft) + ") / ("
                + std::to_string(otherTanRight - otherTanLeft)
                + "), (missingEyeMVTanY - " + std::to_string(otherTanUp)
                + ") / (" + std::to_string(otherTanDown - otherTanUp) + "));";
        }
        const size_t position = shaderSource.find(original);
        if (position == std::string::npos) {
            std::fprintf(stderr,
                "ERROR: MV coordinate expression not found for other-eye remap\n");
            return 1;
        }
        shaderSource.replace(position, original.size(), replacement);
        if (options.otherEyeVectorTransform) {
            float targetPose[7] = {};
            float otherPose[7] = {};
            float sourcePose[7] = {};
            if (!ReadManifestPose(options.captureFolder / "manifest.json",
                    "nativeTargetRenderPose", targetPose)
                || !ReadManifestPose(options.captureFolder / "manifest.json",
                    "currentOtherEyeRenderPose", otherPose)
                || !ReadManifestPose(options.captureFolder / "manifest.json",
                    "sourcePose", sourcePose)) {
                std::fprintf(stderr,
                    "ERROR: stereo/source poses missing for vector transform\n");
                return 1;
            }

            const float currentEyeDelta[3] = {
                otherPose[4] - targetPose[4],
                otherPose[5] - targetPose[5],
                otherPose[6] - targetPose[6]
            };
            const float inverseTargetOrientation[4] = {
                -targetPose[0], -targetPose[1], -targetPose[2], targetPose[3]
            };
            float localEyeDelta[3] = {};
            float previousEyeDelta[3] = {};
            RotateVector(inverseTargetOrientation, currentEyeDelta, localEyeDelta);
            RotateVector(sourcePose, localEyeDelta, previousEyeDelta);
            float previousOtherPose[7] = {
                sourcePose[0], sourcePose[1], sourcePose[2], sourcePose[3],
                sourcePose[4] + previousEyeDelta[0],
                sourcePose[5] + previousEyeDelta[1],
                sourcePose[6] + previousEyeDelta[2]
            };
            float previousOtherToMissing[16] = {};
            BuildPoseDeltaMatrix(previousOtherPose, sourcePose,
                options.otherEyeTranslationScale, previousOtherToMissing);
            auto previousRow = [&](int index) {
                return "float4(" + std::to_string(previousOtherToMissing[index]) + ","
                    + std::to_string(previousOtherToMissing[index + 1]) + ","
                    + std::to_string(previousOtherToMissing[index + 2]) + ","
                    + std::to_string(previousOtherToMissing[index + 3]) + ")";
            };
            const std::string motionExpression = "parallaxUV += mv * mvScale;";
            const std::string motionReplacement = R"(
        float2 preliminarySourceUV = saturate(missingEyeMVUV + mv);
        float2 preliminaryDepthUV = lerp(preliminarySourceUV,
            1.0 - preliminarySourceUV, sourceFlip);
        int2 preliminaryDepthMax = int2((int)depthResolution.x - 1,
            (int)depthResolution.y - 1);
        int2 preliminaryDepthPixel = clamp((int2)(preliminaryDepthUV * depthResolution),
            int2(0,0), preliminaryDepthMax);
        float previousGuideDepth = LinearizeDepth(depthTex[preliminaryDepthPixel],
            nearZ, farZ) * depthScale;
        float2 previousOtherUV = mvCanonicalUV + mv;
        float previousOtherTanX = lerp(__OTHER_LEFT__, __OTHER_RIGHT__, previousOtherUV.x);
        float previousOtherTanY = lerp(__OTHER_UP__, __OTHER_DOWN__, previousOtherUV.y);
        float4 previousOtherPos = float4(previousOtherTanX * previousGuideDepth,
            previousOtherTanY * previousGuideDepth, -previousGuideDepth, 1.0);
        float3 previousMissingPos = float3(
            dot(__PREVIOUS_ROW0__, previousOtherPos),
            dot(__PREVIOUS_ROW1__, previousOtherPos),
            dot(__PREVIOUS_ROW2__, previousOtherPos));
        float2 convertedSourceUV = float2(
            (previousMissingPos.x / max(-previousMissingPos.z, 0.001)
                - sourceFovTanLeft) / (sourceFovTanRight - sourceFovTanLeft),
            (previousMissingPos.y / max(-previousMissingPos.z, 0.001)
                - sourceFovTanUp) / (sourceFovTanDown - sourceFovTanUp));
        mv = convertedSourceUV - missingEyeMVUV;
        parallaxUV += mv * mvScale;)";
            std::string transformed = motionReplacement;
            auto replaceAll = [&](const std::string& marker, const std::string& value) {
                const size_t markerPosition = transformed.find(marker);
                transformed.replace(markerPosition, marker.size(), value);
            };
            replaceAll("__OTHER_LEFT__", std::to_string(otherTanLeft));
            replaceAll("__OTHER_RIGHT__", std::to_string(otherTanRight));
            replaceAll("__OTHER_UP__", std::to_string(otherTanUp));
            replaceAll("__OTHER_DOWN__", std::to_string(otherTanDown));
            replaceAll("__PREVIOUS_ROW0__", previousRow(0));
            replaceAll("__PREVIOUS_ROW1__", previousRow(4));
            replaceAll("__PREVIOUS_ROW2__", previousRow(8));
            const size_t motionPosition = shaderSource.find(motionExpression);
            if (motionPosition == std::string::npos) {
                std::fprintf(stderr,
                    "ERROR: current MV expression not found for vector transform\n");
                return 1;
            }
            shaderSource.replace(motionPosition, motionExpression.size(), transformed);
        }
    }
    if (useHistoryMvExperiment) {
        const std::string original = "float2 mv = motionVectors[mvPix];";
        const std::string replacement = original + R"(
        float2 historyCanonicalUV = saturate(parallaxUV);
        float2 historyTextureUV = lerp(historyCanonicalUV,
            1.0 - historyCanonicalUV, sourceFlip);
        int2 historyPixel = clamp((int2)(historyTextureUV * resolution),
            int2(0,0), int2((int)resolution.x - 1, (int)resolution.y - 1));
        float2 historyMV = historyMotionVectors[historyPixel];
        if (sourceFlip.y > 0.5)
            historyMV.y = -historyMV.y;
        if (length(mv - historyMV) > __HISTORY_MV_REJECT__)
            mv = historyMV;
        mv = lerp(mv, historyMV, __HISTORY_MV_WEIGHT__);)";
        const size_t position = shaderSource.find(original);
        if (position == std::string::npos) {
            std::fprintf(stderr,
                "ERROR: MV load not found for history blend\n");
            return 1;
        }
        shaderSource.replace(position, original.size(), replacement);
        const std::string marker = "__HISTORY_MV_WEIGHT__";
        const size_t markerPosition = shaderSource.find(marker);
        shaderSource.replace(markerPosition, marker.size(),
            std::to_string(options.historyMvWeight));
        const std::string rejectMarker = "__HISTORY_MV_REJECT__";
        const size_t rejectPosition = shaderSource.find(rejectMarker);
        shaderSource.replace(rejectPosition, rejectMarker.size(),
            std::to_string(options.historyMvReject));
    }
    if (options.mvIterations > 1
        && (options.overrideMvScaleX || options.overrideMvScaleY)) {
        std::fprintf(stderr,
            "ERROR: --mv-iterations cannot yet be combined with axis MV overrides\n");
        return 1;
    }
    if (options.overrideMvScaleX || options.overrideMvScaleY) {
        const float mvScaleX = options.overrideMvScaleX ? options.mvScaleX : constants[38];
        const float mvScaleY = options.overrideMvScaleY ? options.mvScaleY : constants[38];
        const std::string original = "parallaxUV -= mv * mvScale;";
        const std::string replacement = "parallaxUV -= mv * float2("
            + std::to_string(mvScaleX) + "," + std::to_string(mvScaleY) + ");";
        const size_t position = shaderSource.find(original);
        if (position == std::string::npos) {
            std::fprintf(stderr, "ERROR: MV expression not found in captured shader\n");
            return 1;
        }
        shaderSource.replace(position, original.size(), replacement);
        // The captured build had mvScale=0, which would compile out the entire branch.
        constants[38] = 1.0f;
    }
    if (options.noConfidenceBlend) {
        const std::string currentOriginal =
            "&& (warpConfidence > 0.0 || exactCameraSampleValid))";
        const std::string currentReplacement =
            "&& (!sourceRayOOB && !firstProjectionOOB && !sourceOOB))";
        const size_t currentPosition = shaderSource.find(currentOriginal);
        if (currentPosition != std::string::npos) {
            shaderSource.replace(currentPosition, currentOriginal.size(),
                currentReplacement);
        } else {
            const std::string legacyOriginal =
                "float4 color = lerp(fallbackColor, warpedColor, warpConfidence);";
            const std::string legacyReplacement =
                "float4 color = (temporalMode > 0.5 && warpConfidence > 0.0) "
                "? warpedColor : lerp(fallbackColor, warpedColor, warpConfidence);";
            const size_t legacyPosition = shaderSource.find(legacyOriginal);
            if (legacyPosition == std::string::npos) {
                std::fprintf(stderr,
                    "ERROR: confidence expression not found in captured shader\n");
                return 1;
            }
            shaderSource.replace(legacyPosition, legacyOriginal.size(),
                legacyReplacement);
        }
    }
    if (options.captureFitMv) {
        // Deliberately diagnostic: these coefficients were least-squares fitted
        // from this capture's source and real target vector fields. They establish
        // how much of the remaining image error is predictable by a compact field
        // correction; they are not suitable runtime constants.
        const std::string original =
            "float2 mv = motionVectors[mvPix];";
        const std::string replacement = R"(
        float2 rawCapturedMV = motionVectors[mvPix];
        float2 centeredMVUV = mvCanonicalUV - 0.5;
        float2 mv = float2(
            0.957385208 * rawCapturedMV.x + 0.031802226 * rawCapturedMV.y
                + 0.003039861 * centeredMVUV.x - 0.000053839 * centeredMVUV.y
                + 0.001836044,
            0.054204006 * rawCapturedMV.x + 1.02600216 * rawCapturedMV.y
                + 0.000721476 * centeredMVUV.x + 0.002262800 * centeredMVUV.y
                - 0.000501786);)";
        const size_t position = shaderSource.find(original);
        if (position == std::string::npos) {
            std::fprintf(stderr, "ERROR: MV load not found for capture fit\n");
            return 1;
        }
        shaderSource.replace(position, original.size(), replacement);
    }
    if (options.mvIterations > 1) {
        const std::string original = "parallaxUV -= mv * mvScale;";
        const std::string replacement = R"(
        float2 mvBaseUV = parallaxUV;
        parallaxUV = mvBaseUV - mv * mvScale;
        [loop] for (int mvIteration = 1; mvIteration < __MV_ITERATIONS__; ++mvIteration) {
            float2 advectedCanonicalUV = saturate(lerp(
                mvBaseUV, parallaxUV, __MV_ADVECTION__));
            float2 advectedTextureUV = lerp(advectedCanonicalUV,
                1.0 - advectedCanonicalUV, sourceFlip);
            int2 advectedPixel = clamp((int2)(advectedTextureUV * resolution),
                int2(0,0), int2((int)resolution.x - 1, (int)resolution.y - 1));
            float2 advectedMV = motionVectors[advectedPixel];
            if (sourceFlip.y > 0.5)
                advectedMV.y = -advectedMV.y;
            parallaxUV = mvBaseUV - advectedMV * mvScale;
        })";
        const size_t position = shaderSource.find(original);
        if (position == std::string::npos) {
            std::fprintf(stderr, "ERROR: MV expression not found for advection\n");
            return 1;
        }
        shaderSource.replace(position, original.size(), replacement);
        const std::string marker = "__MV_ITERATIONS__";
        const size_t markerPosition = shaderSource.find(marker);
        shaderSource.replace(markerPosition, marker.size(),
            std::to_string(options.mvIterations));
        const std::string advectionMarker = "__MV_ADVECTION__";
        const size_t advectionPosition = shaderSource.find(advectionMarker);
        shaderSource.replace(advectionPosition, advectionMarker.size(),
            std::to_string(options.mvAdvection));
        if (options.captureFitMv) {
            const std::string advectedOriginal =
                "float2 advectedMV = motionVectors[advectedPixel];";
            const std::string advectedReplacement = R"(
            float2 rawAdvectedMV = motionVectors[advectedPixel];
            float2 centeredAdvectedUV = advectedCanonicalUV - 0.5;
            float2 advectedMV = float2(
                0.957385208 * rawAdvectedMV.x + 0.031802226 * rawAdvectedMV.y
                    + 0.003039861 * centeredAdvectedUV.x
                    - 0.000053839 * centeredAdvectedUV.y + 0.001836044,
                0.054204006 * rawAdvectedMV.x + 1.02600216 * rawAdvectedMV.y
                    + 0.000721476 * centeredAdvectedUV.x
                    + 0.002262800 * centeredAdvectedUV.y - 0.000501786);)";
            const size_t advectedLoadPosition = shaderSource.find(advectedOriginal);
            if (advectedLoadPosition == std::string::npos) {
                std::fprintf(stderr,
                    "ERROR: advected MV load not found for capture fit\n");
                return 1;
            }
            shaderSource.replace(advectedLoadPosition, advectedOriginal.size(),
                advectedReplacement);
        }
    }

    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = {};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        nullptr, 0, D3D11_SDK_VERSION, &device, &level, &context);
    if (FAILED(hr)) {
        std::fprintf(stderr, "ERROR: D3D11CreateDevice failed 0x%08X\n", unsigned(hr));
        return 1;
    }

    const UINT compileFlags = D3DCOMPILE_PACK_MATRIX_ROW_MAJOR
        | D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;
    auto compileShader = [&](const std::string& source, const char* sourceName,
                             const char* entryPoint) -> ID3D11ComputeShader* {
        ID3DBlob* shaderBlob = nullptr;
        ID3DBlob* errors = nullptr;
        HRESULT compileHr = D3DCompile(source.data(), source.size(), sourceName,
            nullptr, nullptr, entryPoint, "cs_5_0", compileFlags, 0,
            &shaderBlob, &errors);
        if (FAILED(compileHr)) {
            std::fprintf(stderr, "ERROR: compiling %s/%s failed 0x%08X\n",
                sourceName, entryPoint, unsigned(compileHr));
            if (errors)
                std::fprintf(stderr, "%s\n",
                    static_cast<const char*>(errors->GetBufferPointer()));
            Release(errors);
            Release(shaderBlob);
            return nullptr;
        }
        Release(errors);
        ID3D11ComputeShader* result = nullptr;
        compileHr = device->CreateComputeShader(shaderBlob->GetBufferPointer(),
            shaderBlob->GetBufferSize(), nullptr, &result);
        Release(shaderBlob);
        if (FAILED(compileHr)) {
            std::fprintf(stderr, "ERROR: creating %s/%s failed 0x%08X\n",
                sourceName, entryPoint, unsigned(compileHr));
            return nullptr;
        }
        return result;
    };

    ID3D11ComputeShader* shader = compileShader(shaderSource,
        "warp_shader.hlsl", "CSMain");
    ID3D11ComputeShader* forwardClearShader = nullptr;
    ID3D11ComputeShader* forwardDepthShader = nullptr;
    ID3D11ComputeShader* forwardColorShader = nullptr;
    if (options.forwardSplat) {
        std::string forwardSource = kForwardScatterHLSL;
        const std::string marker = "__SPLAT_RADIUS__";
        size_t markerPosition = 0;
        while ((markerPosition = forwardSource.find(marker, markerPosition))
            != std::string::npos) {
            const std::string replacement = std::to_string(options.splatRadius);
            forwardSource.replace(markerPosition, marker.size(), replacement);
            markerPosition += replacement.size();
        }
        forwardClearShader = compileShader(forwardSource,
            "forward_scatter.hlsl", "CSClearDepth");
        forwardDepthShader = compileShader(forwardSource,
            "forward_scatter.hlsl", "CSForwardDepth");
        forwardColorShader = compileShader(forwardSource,
            "forward_scatter.hlsl", "CSForwardColor");
    }
    if (!shader || (options.forwardSplat
        && (!forwardClearShader || !forwardDepthShader || !forwardColorShader))) {
        Release(forwardColorShader);
        Release(forwardDepthShader);
        Release(forwardClearShader);
        Release(shader);
        Release(context);
        Release(device);
        return 1;
    }

    ID3D11Texture2D* inputTextures[5] = {};
    ID3D11ShaderResourceView* inputViews[5] = {};
    ID3D11Texture2D* forwardInputTextures[2] = {};
    ID3D11ShaderResourceView* forwardInputViews[2] = {};
    if (!CreateTextureAndSRV(device, sourceColor, &inputTextures[0], &inputViews[0])
        || !CreateTextureAndSRV(device, sourceMv, &inputTextures[1], &inputViews[1])
        || !CreateTextureAndSRV(device, sourceDepth, &inputTextures[2], &inputViews[2])
        || !CreateTextureAndSRV(device, targetColor, &inputTextures[3], &inputViews[3])
        || (bindHistoryMv
            && !CreateTextureAndSRV(device, historyMv,
                &inputTextures[4], &inputViews[4]))) {
        std::fprintf(stderr, "ERROR: failed to create one or more input textures\n");
        return 1;
    }
    if (options.forwardSplatOtherEye
        && (!CreateTextureAndSRV(device, forwardColor,
                &forwardInputTextures[0], &forwardInputViews[0])
            || !CreateTextureAndSRV(device, forwardDepth,
                &forwardInputTextures[1], &forwardInputViews[1]))) {
        std::fprintf(stderr,
            "ERROR: failed to create current-other-eye forward inputs\n");
        return 1;
    }

    D3D11_TEXTURE2D_DESC outputDesc = {};
    outputDesc.Width = sourceColor.header.width;
    outputDesc.Height = sourceColor.header.height;
    outputDesc.MipLevels = 1;
    outputDesc.ArraySize = 1;
    outputDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    outputDesc.SampleDesc.Count = 1;
    outputDesc.Usage = D3D11_USAGE_DEFAULT;
    outputDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* outputTexture = nullptr;
    ID3D11UnorderedAccessView* outputView = nullptr;
    hr = device->CreateTexture2D(&outputDesc, nullptr, &outputTexture);
    if (SUCCEEDED(hr))
        hr = device->CreateUnorderedAccessView(outputTexture, nullptr, &outputView);
    if (FAILED(hr)) {
        std::fprintf(stderr, "ERROR: failed to create output texture 0x%08X\n", unsigned(hr));
        return 1;
    }

    ID3D11Texture2D* atomicDepthTexture = nullptr;
    ID3D11UnorderedAccessView* atomicDepthView = nullptr;
    if (options.forwardSplat) {
        D3D11_TEXTURE2D_DESC atomicDesc = outputDesc;
        atomicDesc.Format = DXGI_FORMAT_R32_UINT;
        hr = device->CreateTexture2D(&atomicDesc, nullptr, &atomicDepthTexture);
        if (SUCCEEDED(hr))
            hr = device->CreateUnorderedAccessView(atomicDepthTexture, nullptr,
                &atomicDepthView);
        if (FAILED(hr)) {
            std::fprintf(stderr,
                "ERROR: failed to create forward atomic-depth texture 0x%08X\n",
                unsigned(hr));
            return 1;
        }
    }

    D3D11_BUFFER_DESC bufferDesc = {};
    bufferDesc.ByteWidth = static_cast<UINT>(constantsBytes.size());
    bufferDesc.Usage = D3D11_USAGE_DEFAULT;
    bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA bufferData = {};
    bufferData.pSysMem = constantsBytes.data();
    ID3D11Buffer* constantBuffer = nullptr;
    hr = device->CreateBuffer(&bufferDesc, &bufferData, &constantBuffer);
    if (FAILED(hr)) {
        std::fprintf(stderr, "ERROR: CreateBuffer failed 0x%08X\n", unsigned(hr));
        return 1;
    }

    D3D11_SAMPLER_DESC samplerDesc = {};
    samplerDesc.Filter = options.pointSampling
        ? D3D11_FILTER_MIN_MAG_MIP_POINT
        : D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW
        = D3D11_TEXTURE_ADDRESS_CLAMP;
    ID3D11SamplerState* sampler = nullptr;
    hr = device->CreateSamplerState(&samplerDesc, &sampler);
    if (FAILED(hr)) {
        std::fprintf(stderr, "ERROR: CreateSamplerState failed 0x%08X\n", unsigned(hr));
        return 1;
    }

    context->CSSetShader(shader, nullptr, 0);
    context->CSSetShaderResources(0, 5, inputViews);
    context->CSSetUnorderedAccessViews(0, 1, &outputView, nullptr);
    context->CSSetConstantBuffers(0, 1, &constantBuffer);
    context->CSSetSamplers(0, 1, &sampler);
    context->Dispatch((outputDesc.Width + 7) / 8, (outputDesc.Height + 7) / 8, 1);

    if (options.forwardSplat) {
        if (options.forwardSplatOtherEye) {
            float targetPose[7] = {};
            float otherPose[7] = {};
            float targetFov[4] = {};
            float otherFov[4] = {};
            if (!ReadManifestPose(options.captureFolder / "manifest.json",
                    "nativeTargetRenderPose", targetPose)
                || !ReadManifestPose(options.captureFolder / "manifest.json",
                    "currentOtherEyeRenderPose", otherPose)
                || !ReadManifestFloat4(options.captureFolder / "manifest.json",
                    "nativeTargetRenderFovRadians", targetFov)
                || !ReadManifestFloat4(options.captureFolder / "manifest.json",
                    "currentOtherEyeRenderFovRadians", otherFov)) {
                std::fprintf(stderr,
                    "ERROR: current stereo pose/FOV missing for forward splat\n");
                return 1;
            }
            // Transform current authoritative eye view space into current
            // missing-eye view space. Skyrim depth is in game units while XR
            // eye positions are metres.
            BuildPoseDeltaMatrix(otherPose, targetPose, 72.0f, constants);
            for (int i = 0; i < 4; ++i) {
                constants[20 + i] = std::tan(targetFov[i]);
                constants[24 + i] = std::tan(otherFov[i]);
            }
            constants[34] = 0.0f;
            constants[35] = 0.0f;
            constants[38] = 0.0f; // same-time stereo reprojection needs no temporal MV
        } else {
            // The captured matrix is target->source for backward gathering.
            // Forward scatter needs its exact inverse.
            DirectX::XMFLOAT4X4 backwardMatrix;
            std::memcpy(&backwardMatrix, constants, sizeof(backwardMatrix));
            DirectX::XMMATRIX forwardMatrix = DirectX::XMMatrixInverse(nullptr,
                DirectX::XMLoadFloat4x4(&backwardMatrix));
            DirectX::XMStoreFloat4x4(&backwardMatrix, forwardMatrix);
            std::memcpy(constants, &backwardMatrix, sizeof(backwardMatrix));
        }
        context->UpdateSubresource(constantBuffer, 0, nullptr,
            constantsBytes.data(), 0, 0);

        ID3D11ShaderResourceView* forwardInputs[3] = {
            options.forwardSplatOtherEye ? forwardInputViews[0] : inputViews[0],
            inputViews[1],
            options.forwardSplatOtherEye ? forwardInputViews[1] : inputViews[2]
        };
        context->CSSetShaderResources(0, 3, forwardInputs);

        ID3D11UnorderedAccessView* forwardViews[2] = {
            outputView, atomicDepthView
        };
        context->CSSetUnorderedAccessViews(0, 2, forwardViews, nullptr);
        context->CSSetShader(forwardClearShader, nullptr, 0);
        context->Dispatch((outputDesc.Width + 7) / 8,
            (outputDesc.Height + 7) / 8, 1);
        context->CSSetShader(forwardDepthShader, nullptr, 0);
        context->Dispatch((outputDesc.Width + 7) / 8,
            (outputDesc.Height + 7) / 8, 1);
        context->CSSetShader(forwardColorShader, nullptr, 0);
        context->Dispatch((outputDesc.Width + 7) / 8,
            (outputDesc.Height + 7) / 8, 1);
    }

    D3D11_TEXTURE2D_DESC stagingDesc = outputDesc;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging = nullptr;
    hr = device->CreateTexture2D(&stagingDesc, nullptr, &staging);
    if (FAILED(hr))
        return 1;
    context->CopyResource(staging, outputTexture);
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr))
        return 1;
    const uint32_t packedStride = outputDesc.Width * 4;
    std::vector<uint8_t> replay(static_cast<size_t>(packedStride) * outputDesc.Height);
    for (uint32_t y = 0; y < outputDesc.Height; ++y) {
        std::memcpy(replay.data() + static_cast<size_t>(y) * packedStride,
            static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
            packedStride);
    }
    context->Unmap(staging, 0);

    const fs::path outputPath = options.captureFolder / (options.tag + ".bmp");
    WriteBitmap(outputPath, replay.data(), outputDesc.Width, outputDesc.Height, packedStride);
    PrintComparison("offline replay vs captured GPU warp", replay, capturedWarp.pixels);

    std::vector<uint8_t> canonicalTarget(targetColor.pixels.size());
    const bool flipX = constants[36] > 0.5f;
    const bool flipY = constants[37] > 0.5f;
    for (uint32_t y = 0; y < outputDesc.Height; ++y) {
        const uint32_t sourceY = flipY ? outputDesc.Height - 1 - y : y;
        for (uint32_t x = 0; x < outputDesc.Width; ++x) {
            const uint32_t sourceX = flipX ? outputDesc.Width - 1 - x : x;
            std::memcpy(canonicalTarget.data() + (static_cast<size_t>(y) * outputDesc.Width + x) * 4,
                targetColor.pixels.data() + (static_cast<size_t>(sourceY) * outputDesc.Width + sourceX) * 4, 4);
        }
    }
    PrintComparison("offline replay vs native target", replay, canonicalTarget);

    std::vector<uint8_t> difference(replay.size(), 255);
    for (size_t pixel = 0; pixel < replay.size() / 4; ++pixel) {
        for (size_t channel = 0; channel < 3; ++channel) {
            const int delta = std::abs(static_cast<int>(replay[pixel * 4 + channel])
                - canonicalTarget[pixel * 4 + channel]);
            difference[pixel * 4 + channel] = static_cast<uint8_t>(std::min(255, delta * 4));
        }
    }
    WriteBitmap(options.captureFolder / (options.tag + "_error_x4.bmp"), difference.data(),
        outputDesc.Width, outputDesc.Height, packedStride);
    std::printf("Wrote %s and amplified target error image.\n", outputPath.string().c_str());

    Release(staging);
    Release(sampler);
    Release(constantBuffer);
    Release(atomicDepthView);
    Release(atomicDepthTexture);
    Release(outputView);
    Release(outputTexture);
    for (int i = 0; i < 5; ++i) {
        Release(inputViews[i]);
        Release(inputTextures[i]);
    }
    for (int i = 0; i < 2; ++i) {
        Release(forwardInputViews[i]);
        Release(forwardInputTextures[i]);
    }
    Release(forwardColorShader);
    Release(forwardDepthShader);
    Release(forwardClearShader);
    Release(shader);
    Release(context);
    Release(device);
    return 0;
}
