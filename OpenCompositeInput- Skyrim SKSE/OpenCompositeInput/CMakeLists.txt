cmake_minimum_required(VERSION 3.21)

project(
    OpenCompositeInput
    VERSION 5.0.3
    DESCRIPTION "SKSE VR plugin for OpenComposite - bridges keyboard input to Scaleform"
    LANGUAGES CXX C
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(OCUAFWDirectStereoDrawTests EXCLUDE_FROM_ALL tests/AFWDirectStereoDrawTests.cpp)
target_link_libraries(OCUAFWDirectStereoDrawTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWDirectStereoRuntimeTests EXCLUDE_FROM_ALL tests/AFWDirectStereoRuntimeTests.cpp)
target_link_libraries(OCUAFWDirectStereoRuntimeTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWDirectStereoWarpTests EXCLUDE_FROM_ALL tests/AFWDirectStereoWarpTests.cpp)
target_link_libraries(OCUAFWDirectStereoWarpTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWDirectStereoRegressionTests EXCLUDE_FROM_ALL tests/AFWDirectStereoRegressionTests.cpp)
target_link_libraries(OCUAFWDirectStereoRegressionTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)

# Force VR-only build for CommonLibSSE (no SE/AE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_SE OFF CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE OFF CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR ON CACHE BOOL "" FORCE)

# Locate CommonLibVR without embedding a developer-specific absolute path.
set(COMMONLIBSSE_ROOT "" CACHE PATH "Path to the CommonLibSSE-NG/CommonLibVR source tree")
if(NOT COMMONLIBSSE_ROOT AND DEFINED ENV{COMMONLIBSSE_ROOT})
    set(COMMONLIBSSE_ROOT "$ENV{COMMONLIBSSE_ROOT}")
endif()
if(NOT COMMONLIBSSE_ROOT)
    get_filename_component(
        COMMONLIBSSE_ROOT
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../VR-Project-Staging/external/commonlibsse-ng"
        ABSOLUTE
    )
endif()
if(NOT EXISTS "${COMMONLIBSSE_ROOT}/CMakeLists.txt")
    message(FATAL_ERROR
        "CommonLibSSE-NG/CommonLibVR was not found. Set COMMONLIBSSE_ROOT "
        "with -DCOMMONLIBSSE_ROOT=<path> or the COMMONLIBSSE_ROOT environment variable."
    )
endif()

# Add CommonLibVR as a subdirectory
add_subdirectory(
    "${COMMONLIBSSE_ROOT}"
    CommonLibSSE
    EXCLUDE_FROM_ALL
)

# Include the plugin helper macro from CommonLibVR
include("${COMMONLIBSSE_ROOT}/cmake/CommonLibSSE.cmake")

# MinHook for the standalone existing-inline-hook compatibility test.
set(MINHOOK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../OpenCompositeSkyrimVR/libs/minhook")
add_library(minhook_skse STATIC
    ${MINHOOK_DIR}/src/buffer.c
    ${MINHOOK_DIR}/src/hook.c
    ${MINHOOK_DIR}/src/trampoline.c
    ${MINHOOK_DIR}/src/hde/hde64.c
)
target_include_directories(minhook_skse PUBLIC ${MINHOOK_DIR}/include)

# Plugin source files
set(SOURCES
    src/Main.cpp
    src/SkyrimMenuTargets.cpp
    src/DapaHiggs.cpp
    src/DapaSpellWheel.cpp
    src/DapaCrossbow.cpp
)

# Create the SKSE plugin DLL
add_commonlibsse_plugin(${PROJECT_NAME}
    SOURCES ${SOURCES}
    NAME "OpenCompositeInput"
    AUTHOR "Wondernuttz"
    VERSION ${PROJECT_VERSION}
    USE_ADDRESS_LIBRARY
)

# Use our wrapper PCH (includes CommonLibVR's PCH + global using declarations)
target_precompile_headers(${PROJECT_NAME}
    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/PCH.h"
)

# MSVC-specific options for the plugin
if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE
        /permissive-
        /Zc:preprocessor
        /EHsc
        /W4
        /bigobj
    )
endif()

# Explicitly invoked diagnostic; never shipped as part of the plugin.
add_executable(DapaHookStartupTest EXCLUDE_FROM_ALL tests/DapaHookStartupTest.cpp)
target_link_libraries(DapaHookStartupTest PRIVATE minhook_skse d3d11 dxgi)
add_executable(DapaEngineDrawTest EXCLUDE_FROM_ALL tests/DapaEngineDrawTest.cpp)
add_executable(DapaHiggsTest EXCLUDE_FROM_ALL tests/DapaHiggsTest.cpp)
add_executable(DapaSpellWheelTest EXCLUDE_FROM_ALL tests/DapaSpellWheelTest.cpp)
add_executable(DapaGeometryOwnershipTest EXCLUDE_FROM_ALL tests/DapaGeometryOwnershipTest.cpp)
add_executable(DapaCsxDrawTest EXCLUDE_FROM_ALL tests/DapaCsxDrawTest.cpp)
add_executable(DapaCsxApiTest EXCLUDE_FROM_ALL tests/DapaCsxApiTest.cpp)
add_executable(RaceMenuKeyboardRecoveryTest EXCLUDE_FROM_ALL tests/RaceMenuKeyboardRecoveryTest.cpp)
add_executable(MCMLaserTest EXCLUDE_FROM_ALL tests/MCMLaserTest.cpp)
add_executable(LaserMenuHitTest EXCLUDE_FROM_ALL tests/LaserMenuHitTest.cpp)
add_executable(RaceMenuNativeInputTest EXCLUDE_FROM_ALL tests/RaceMenuNativeInputTest.cpp)
target_link_libraries(RaceMenuNativeInputTest PRIVATE CommonLibSSE::CommonLibSSE)
target_precompile_headers(RaceMenuNativeInputTest PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/PCH.h")

# Exercise the actual producer helpers with instrumented engine/COM fixtures.
# Python is needed only when explicitly building these diagnostics.
foreach(diagnostic IN ITEMS BridgeRefresh MenuActivity BridgeMaintenance BridgeStartup JournalFocus)
    set(extractor "${CMAKE_CURRENT_SOURCE_DIR}/tests/Extract${diagnostic}Test.py")
    if(diagnostic STREQUAL "BridgeMaintenance")
        set(extractor "${CMAKE_CURRENT_SOURCE_DIR}/tests/ExtractBridgeMaintenance.py")
    endif()
    set(extracted "${CMAKE_CURRENT_BINARY_DIR}/tests/${diagnostic}Production.inl")
    add_custom_command(OUTPUT "${extracted}"
        COMMAND ${CMAKE_COMMAND}
            -DEXTRACTOR=${extractor}
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/Main.cpp
            -DOUTPUT=${extracted}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/RunProductionExtractor.cmake
        DEPENDS src/Main.cpp "${extractor}" tests/RunProductionExtractor.cmake
        VERBATIM)
    add_executable(${diagnostic}Test EXCLUDE_FROM_ALL "tests/${diagnostic}Test.cpp" "${extracted}")
    target_include_directories(${diagnostic}Test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/tests")
endforeach()
target_link_libraries(DapaCsxDrawTest PRIVATE bcrypt d3d11 d3dcompiler dxgi)


# Standalone D3D11 ownership checks; this target does not link CommonLib.
set(menu_target_extractor "${CMAKE_CURRENT_SOURCE_DIR}/tests/ExtractSkyrimMenuTargetsTest.py")
set(menu_target_extracted "${CMAKE_CURRENT_BINARY_DIR}/tests/SkyrimMenuTargetsProduction.inl")
add_custom_command(OUTPUT "${menu_target_extracted}"
    COMMAND ${CMAKE_COMMAND}
        -DEXTRACTOR=${menu_target_extractor}
        -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/SkyrimMenuTargets.cpp
        -DOUTPUT=${menu_target_extracted}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/RunProductionExtractor.cmake
    DEPENDS src/SkyrimMenuTargets.cpp "${menu_target_extractor}"
    VERBATIM)
add_executable(SkyrimMenuTargetsTest EXCLUDE_FROM_ALL
    tests/SkyrimMenuTargetsTest.cpp "${menu_target_extracted}")
target_include_directories(SkyrimMenuTargetsTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/tests")
target_link_libraries(SkyrimMenuTargetsTest PRIVATE d3d11)

target_link_libraries(${PROJECT_NAME} PRIVATE bcrypt minhook_skse d3d11 d3dcompiler dxgi)

set_target_properties(${PROJECT_NAME} PROPERTIES
    OUTPUT_NAME "OpenCompositeInput"
    SUFFIX ".dll"
)

# Optional standalone WARP check; excluded from normal plugin builds.
add_executable(OCUAFWCopyLedgerTests EXCLUDE_FROM_ALL tests/AFWCopyLedgerTests.cpp)
add_executable(OCUAFWDrawDetailTests EXCLUDE_FROM_ALL tests/AFWDrawDetailTests.cpp)
target_link_libraries(OCUAFWDrawDetailTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWDirectCoverageTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWDirectCoverageTests.cpp")
target_link_libraries(OCUAFWDirectCoverageTests PRIVATE d3d11 d3dcompiler dxgi)
add_executable(OCUAFWBurleyInPlaceTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWBurleyInPlaceTests.cpp")
target_link_libraries(OCUAFWBurleyInPlaceTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWLateColorStencilTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWLateColorStencilTests.cpp")
target_link_libraries(OCUAFWLateColorStencilTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWLateColorReplay EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWLateColorReplay.cpp")
target_link_libraries(OCUAFWLateColorReplay PRIVATE d3d11 dxgi)
add_executable(OCUAFWStereoGatherReplay EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWStereoGatherReplay.cpp")
target_link_libraries(OCUAFWStereoGatherReplay PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWMonoDepthReplay EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWMonoDepthReplay.cpp")
target_link_libraries(OCUAFWMonoDepthReplay PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWFinishedEyeReplay EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWFinishedEyeReplay.cpp")
target_link_libraries(OCUAFWFinishedEyeReplay PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWFinishedEyeWorldTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWFinishedEyeWorldTests.cpp")
target_link_libraries(OCUAFWFinishedEyeWorldTests PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWFinishedEyePlayerTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWFinishedEyePlayerTests.cpp")
target_link_libraries(OCUAFWFinishedEyePlayerTests PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWFinishedEyeFrustumTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWFinishedEyeFrustumTests.cpp")
add_executable(OCUAFWSourceVisibilityTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWSourceVisibilityTests.cpp")
add_executable(OCUAFWSourceCanvasCaptureTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWSourceCanvasCaptureTests.cpp")
target_link_libraries(OCUAFWSourceCanvasCaptureTests PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWWorldSnapshotTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWWorldSnapshotTests.cpp")
target_link_libraries(OCUAFWWorldSnapshotTests PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWStateQueryBenchmark EXCLUDE_FROM_ALL tests/AFWStateQueryBenchmark.cpp)
target_link_libraries(OCUAFWStateQueryBenchmark PRIVATE d3d11 dxgi d3dcompiler minhook_skse)
# Standalone benchmarks share the production shader contract header.
target_link_libraries(OCUAFWCopyLedgerTests PRIVATE d3d11 dxgi minhook_skse)
add_executable(OCUAFWEngineEyeTests EXCLUDE_FROM_ALL tests/AFWEngineEyeTests.cpp)
target_link_libraries(OCUAFWEngineEyeTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWSceneBindingTests EXCLUDE_FROM_ALL tests/AFWSceneBindingTests.cpp)
target_link_libraries(OCUAFWSceneBindingTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWBindingReadinessSmoke EXCLUDE_FROM_ALL tests/AFWBindingReadinessSmoke.cpp)
target_link_libraries(OCUAFWBindingReadinessSmoke PRIVATE d3d11)
add_library(OCUAFWForeignBindings SHARED EXCLUDE_FROM_ALL tests/AFWForeignBindings.cpp)
target_link_libraries(OCUAFWForeignBindings PRIVATE minhook_skse)
add_dependencies(OCUAFWSceneBindingTests OCUAFWForeignBindings)
add_executable(OCUAFWGeometryShaderTests EXCLUDE_FROM_ALL tests/AFWGeometryShaderTests.cpp)
target_link_libraries(OCUAFWGeometryShaderTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWDeferredEyeTests EXCLUDE_FROM_ALL tests/AFWDeferredEyeTests.cpp)
target_link_libraries(OCUAFWDeferredEyeTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWBurleyEyeTests EXCLUDE_FROM_ALL tests/AFWBurleyEyeTests.cpp)
add_executable(OCUAFWBurleySparseTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWBurleySparseTests.cpp")
target_link_libraries(OCUAFWBurleySparseTests PRIVATE d3d11 dxgi d3dcompiler minhook_skse)
add_executable(OCUAFWBurleyCommitTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWBurleyCommitTests.cpp")
target_link_libraries(OCUAFWBurleyCommitTests PRIVATE d3d11 dxgi d3dcompiler minhook_skse)
add_executable(OCUAFWDepthHandsTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWDepthHandsTests.cpp")
target_link_libraries(OCUAFWDepthHandsTests PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWDepthHandsCompiler EXCLUDE_FROM_ALL tests/CompileAFWDepthHands.cpp)
target_link_libraries(OCUAFWDepthHandsCompiler PRIVATE d3dcompiler)
set(AFW_DEPTH_HANDS_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/AFWDepthHandsBytecode.h")
add_custom_command(OUTPUT "${AFW_DEPTH_HANDS_HEADER}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
    COMMAND OCUAFWDepthHandsCompiler "${AFW_DEPTH_HANDS_HEADER}"
    DEPENDS OCUAFWDepthHandsCompiler "../../OpenCompositeSkyrimVR/OpenOVR/Compositor/AFWNativeHands.h"
    VERBATIM)
add_custom_target(OCUAFWDepthHandsBytecode DEPENDS "${AFW_DEPTH_HANDS_HEADER}")
foreach(hands_target OpenCompositeInput OCUAFWDepthHandsTests)
    add_dependencies(${hands_target} OCUAFWDepthHandsBytecode)
    target_include_directories(${hands_target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_compile_definitions(${hands_target} PRIVATE OCU_AFW_DEPTH_HANDS_BYTECODE=1)
endforeach()
target_link_libraries(OCUAFWBurleyEyeTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWShadowEyeTests EXCLUDE_FROM_ALL tests/AFWShadowEyeTests.cpp)
target_link_libraries(OCUAFWShadowEyeTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)

add_executable(OCUAFWBodyProbeTests EXCLUDE_FROM_ALL tests/AFWBodyProbeTests.cpp)
target_link_libraries(OCUAFWBodyProbeTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)

add_executable(OCUAFWNativePlayerProbeTests EXCLUDE_FROM_ALL tests/AFWNativePlayerProbeTests.cpp)
target_link_libraries(OCUAFWNativePlayerProbeTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)

add_executable(OCUAFWNativeSceneDepthTests EXCLUDE_FROM_ALL tests/AFWNativeSceneDepthTests.cpp)
target_link_libraries(OCUAFWNativeSceneDepthTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)

add_executable(OCUAFWMaterialOracleTests EXCLUDE_FROM_ALL tests/AFWMaterialOracleTests.cpp)
target_link_libraries(OCUAFWMaterialOracleTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWMenuBoundaryTests EXCLUDE_FROM_ALL tests/AFWMenuBoundaryTests.cpp)
target_link_libraries(OCUAFWMenuBoundaryTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWUIProducerReplay EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWUIProducerReplay.cpp")
target_link_libraries(OCUAFWUIProducerReplay PRIVATE d3d11 d3dcompiler dxgi bcrypt)
add_executable(OCUAFWPlayerHistoryMeshReplay EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWPlayerHistoryMeshReplay.cpp")
target_link_libraries(OCUAFWPlayerHistoryMeshReplay PRIVATE d3d11 d3dcompiler dxgi)
add_executable(OCUAFWHandGeometryCaptureTests EXCLUDE_FROM_ALL tests/AFWHandGeometryCaptureTests.cpp)
target_link_libraries(OCUAFWHandGeometryCaptureTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWHandGeometryReplay EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWHandGeometryReplay.cpp")
target_link_libraries(OCUAFWHandGeometryReplay PRIVATE d3d11 d3dcompiler dxgi)
add_executable(OCUAFWGeometryGapRepairTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWGeometryGapRepairTests.cpp")
target_link_libraries(OCUAFWGeometryGapRepairTests PRIVATE d3d11 d3dcompiler dxgi)
add_executable(OCUAFWGeometryStreamTests EXCLUDE_FROM_ALL tests/AFWGeometryStreamTests.cpp)
target_link_libraries(OCUAFWGeometryStreamTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWFinishedEyeMonoTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWFinishedEyeMonoTests.cpp")
target_link_libraries(OCUAFWFinishedEyeMonoTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWGeometryStreamExport EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWGeometryStreamExport.cpp")
target_link_libraries(OCUAFWGeometryStreamExport PRIVATE d3d11 d3dcompiler dxgi)

add_executable(OCUAFWNativeMaterialTests EXCLUDE_FROM_ALL tests/AFWNativeMaterialTests.cpp)
target_link_libraries(OCUAFWNativeMaterialTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWNativeImageSpaceTests EXCLUDE_FROM_ALL tests/AFWNativeImageSpaceTests.cpp)
target_link_libraries(OCUAFWNativeImageSpaceTests PRIVATE d3d11 d3dcompiler dxgi)
add_executable(OCUAFWNativeHandsRuntimeTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWNativeHandsRuntimeTests.cpp")
target_link_libraries(OCUAFWNativeHandsRuntimeTests PRIVATE d3d11 d3dcompiler dxgi)

add_executable(OCUAFWFinalColorHooksTests EXCLUDE_FROM_ALL tests/AFWFinalColorHooksTests.cpp)
target_link_libraries(OCUAFWFinalColorHooksTests PRIVATE CommonLibSSE::CommonLibSSE)
add_executable(OCUAFWTechniqueProbeTests EXCLUDE_FROM_ALL tests/AFWTechniqueProbeTests.cpp)
target_link_libraries(OCUAFWTechniqueProbeTests PRIVATE CommonLibSSE::CommonLibSSE d3d11 d3dcompiler minhook_skse)
add_executable(OCUAFWCallSiteProbeTests EXCLUDE_FROM_ALL tests/AFWCallSiteProbeTests.cpp)
add_executable(OCUAFWFogTechniqueLeaseTests EXCLUDE_FROM_ALL tests/AFWFogTechniqueLeaseTests.cpp)
target_link_libraries(OCUAFWFogTechniqueLeaseTests PRIVATE d3d11 d3dcompiler)
add_executable(OCUAFWNativeRuntimeLifecycleTests EXCLUDE_FROM_ALL tests/AFWNativeRuntimeLifecycleTests.cpp)
add_executable(OCUAFWNativeRuntimeContractTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWNativeRuntimeContractTests.cpp")
add_executable(OCUAFWMenuGateTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWMenuGateTests.cpp")
add_executable(OCUAFWRuntimeGpuTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWRuntimeGpuTests.cpp")
add_executable(OCUAFWTransferObserverTests EXCLUDE_FROM_ALL tests/AFWTransferObserverTests.cpp)
target_link_libraries(OCUAFWTransferObserverTests PRIVATE d3d11 dxgi minhook_skse)
add_executable(OCUAFWCurrentWorldGatherTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWCurrentWorldGatherTests.cpp")
target_link_libraries(OCUAFWCurrentWorldGatherTests PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWMovingHistoryTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWMovingHistoryTests.cpp")
target_link_libraries(OCUAFWMovingHistoryTests PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWViewEdgeTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWViewEdgeTests.cpp")
target_link_libraries(OCUAFWViewEdgeTests PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWPeripheralColorTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWPeripheralColorTests.cpp")
target_link_libraries(OCUAFWPeripheralColorTests PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWEdgeReplay EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWEdgeReplay.cpp")
target_link_libraries(OCUAFWEdgeReplay PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWThreadGroupBenchmark EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWThreadGroupBenchmark.cpp")
target_link_libraries(OCUAFWThreadGroupBenchmark PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWCurrentEyeCopyTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWCurrentEyeCopyTests.cpp")
add_executable(OCUAFWTurnRegressionTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWTurnRegressionTests.cpp")
target_link_libraries(OCUAFWTurnRegressionTests PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWDepthExtractTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWDepthExtractTests.cpp")
target_link_libraries(OCUAFWDepthExtractTests PRIVATE d3d11 dxgi d3dcompiler)
target_link_libraries(OCUAFWCurrentEyeCopyTests PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWStageCaptureTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWHandTrailCaptureTests.cpp")
target_link_libraries(OCUAFWStageCaptureTests PRIVATE d3d11 dxgi)
target_link_libraries(OCUAFWRuntimeGpuTests PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWUILayerTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWUILayerTests.cpp")
target_link_libraries(OCUAFWUILayerTests PRIVATE d3d11 d3dcompiler dxgi)
add_executable(OCUAFWNativeRuntimeIntegrationTests EXCLUDE_FROM_ALL tests/AFWNativeRuntimeIntegrationTests.cpp)
target_link_libraries(OCUAFWNativeRuntimeIntegrationTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
if(MSVC)
    target_compile_options(OCUAFWFinalColorHooksTests PRIVATE /utf-8 /bigobj)
    target_compile_options(OCUAFWTechniqueProbeTests PRIVATE /utf-8 /bigobj)
endif()

add_executable(OCUAFWDepthShaderTests EXCLUDE_FROM_ALL tests/AFWDepthShaderTests.cpp)
target_link_libraries(OCUAFWDepthShaderTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_executable(OCUAFWFinishedEyeDepthTests EXCLUDE_FROM_ALL tests/AFWFinishedEyeDepthTests.cpp)
target_link_libraries(OCUAFWFinishedEyeDepthTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)
add_dependencies(OCUAFWFinishedEyeDepthTests OCUAFWBlurBytecode)
target_include_directories(OCUAFWFinishedEyeDepthTests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
add_executable(OCUAFWFinishedEyePipelineTests EXCLUDE_FROM_ALL tests/AFWFinishedEyePipelineTests.cpp)
target_link_libraries(OCUAFWFinishedEyePipelineTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)

add_executable(OCUAFWRenderOnlyTests EXCLUDE_FROM_ALL tests/AFWRenderOnlyTests.cpp)
target_link_libraries(OCUAFWRenderOnlyTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)

add_executable(OCUAFWVegetationShaderTests EXCLUDE_FROM_ALL tests/AFWVegetationShaderTests.cpp)
target_link_libraries(OCUAFWVegetationShaderTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)

add_executable(OCUAFWWorldWorkAuditTests EXCLUDE_FROM_ALL tests/AFWWorldWorkAuditTests.cpp)
target_link_libraries(OCUAFWWorldWorkAuditTests PRIVATE d3d11 d3dcompiler dxgi)

add_executable(OCUAFWVolumetricBlurTests EXCLUDE_FROM_ALL tests/AFWVolumetricBlurTests.cpp)
target_link_libraries(OCUAFWVolumetricBlurTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)

add_executable(OCUAFWBlurCompiler EXCLUDE_FROM_ALL tests/CompileAFWBlur.cpp)
target_link_libraries(OCUAFWBlurCompiler PRIVATE d3dcompiler)
set(AFW_BLUR_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/AFWVolumetricBlurBytecode.h")
add_custom_command(OUTPUT "${AFW_BLUR_HEADER}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
    COMMAND OCUAFWBlurCompiler "${CMAKE_CURRENT_SOURCE_DIR}/src/AFWVolumetricBlur.hlsl"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/vl-blur" "${AFW_BLUR_HEADER}"
    DEPENDS OCUAFWBlurCompiler src/AFWVolumetricBlur.hlsl tests/fixtures/vl-blur/native-h.dxbc tests/fixtures/vl-blur/native-v.dxbc
    VERBATIM)
add_custom_target(OCUAFWBlurBytecode DEPENDS "${AFW_BLUR_HEADER}")
foreach(blur_target OpenCompositeInput OCUAFWVolumetricBlurTests OCUAFWEngineEyeTests OCUAFWGeometryShaderTests OCUAFWDepthShaderTests OCUAFWVegetationShaderTests OCUAFWDirectStereoRuntimeTests OCUAFWDirectStereoWarpTests)
    add_dependencies(${blur_target} OCUAFWBlurBytecode)
    target_include_directories(${blur_target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
endforeach()

add_executable(OCUAFWLateColorCaptureTests EXCLUDE_FROM_ALL tests/AFWLateColorCaptureTests.cpp)
target_link_libraries(OCUAFWLateColorCaptureTests PRIVATE d3d11 dxgi)

add_executable(OCUAFWRepairQueueTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWRepairQueueTests.cpp")
target_link_libraries(OCUAFWRepairQueueTests PRIVATE d3d11 dxgi d3dcompiler)
add_executable(OCUAFWWorkQueueTests EXCLUDE_FROM_ALL "../../OpenCompositeSkyrimVR/tests/AFWWorkQueueTests.cpp")
target_link_libraries(OCUAFWWorkQueueTests PRIVATE d3d11 dxgi d3dcompiler)

add_executable(OCUAFWPostAuditTests EXCLUDE_FROM_ALL tests/AFWPostAuditTests.cpp)
target_link_libraries(OCUAFWPostAuditTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)

add_executable(OCUAFWPendingToneTests EXCLUDE_FROM_ALL tests/AFWPendingToneTests.cpp)
target_link_libraries(OCUAFWPendingToneTests PRIVATE d3d11 d3dcompiler dxgi minhook_skse)

add_executable(OCUAFWCompactDomainTests EXCLUDE_FROM_ALL tests/AFWCompactDomainTests.cpp)
target_link_libraries(OCUAFWCompactDomainTests PRIVATE d3d11 d3dcompiler dxgi bcrypt)
add_executable(OCUAFWCompactCreationTests EXCLUDE_FROM_ALL tests/AFWCompactCreationTests.cpp)
target_link_libraries(OCUAFWCompactCreationTests PRIVATE d3d11 dxgi)
add_executable(OCUAFWCompactPresentationTests EXCLUDE_FROM_ALL tests/AFWCompactPresentationTests.cpp)
target_link_libraries(OCUAFWCompactPresentationTests PRIVATE d3d11 d3dcompiler dxgi)
add_executable(OCUAFWCompactFeatureTests EXCLUDE_FROM_ALL tests/AFWCompactFeatureTests.cpp)
target_link_libraries(OCUAFWCompactFeatureTests PRIVATE d3d11 d3dcompiler dxgi bcrypt)
add_executable(OCUAFWCompactTemporalTests EXCLUDE_FROM_ALL tests/AFWCompactTemporalTests.cpp)
target_link_libraries(OCUAFWCompactTemporalTests PRIVATE d3d11 d3dcompiler dxgi bcrypt)
find_package(nlohmann_json CONFIG REQUIRED)
add_executable(OCUAFWCompactInactiveInputTests EXCLUDE_FROM_ALL tests/AFWCompactInactiveInputTests.cpp)
target_link_libraries(OCUAFWCompactInactiveInputTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWShaderDeclarationTests EXCLUDE_FROM_ALL tests/AFWShaderDeclarationTests.cpp)
target_link_libraries(OCUAFWShaderDeclarationTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWNativeResourceTests EXCLUDE_FROM_ALL tests/AFWNativeResourceTests.cpp)
target_link_libraries(OCUAFWNativeResourceTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWNativeCompactPostTests EXCLUDE_FROM_ALL tests/AFWNativeCompactPostTests.cpp)
target_link_libraries(OCUAFWNativeCompactPostTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWNativePostLeaseTests EXCLUDE_FROM_ALL tests/AFWNativePostLeaseTests.cpp)
target_link_libraries(OCUAFWNativePostLeaseTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactStereoInstanceTests EXCLUDE_FROM_ALL tests/AFWCompactStereoInstanceTests.cpp)
target_link_libraries(OCUAFWCompactStereoInstanceTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWWorldCameraBankTests EXCLUDE_FROM_ALL tests/AFWWorldCameraBankTests.cpp)
target_link_libraries(OCUAFWWorldCameraBankTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactPipelineTests EXCLUDE_FROM_ALL tests/AFWCompactPipelineTests.cpp)
target_link_libraries(OCUAFWCompactPipelineTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactTargetRegistryTests EXCLUDE_FROM_ALL tests/AFWCompactTargetRegistryTests.cpp)
target_link_libraries(OCUAFWCompactTargetRegistryTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWNativeTargetWitnessTests EXCLUDE_FROM_ALL tests/AFWNativeTargetWitnessTests.cpp)
target_link_libraries(OCUAFWNativeTargetWitnessTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWObservedStereoInstancesTests EXCLUDE_FROM_ALL tests/AFWObservedStereoInstancesTests.cpp)
target_link_libraries(OCUAFWObservedStereoInstancesTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
  add_executable(OCUAFWObservedSceneConstantsTests EXCLUDE_FROM_ALL tests/AFWObservedSceneConstantsTests.cpp)
  target_link_libraries(OCUAFWObservedSceneConstantsTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWMaterialNoisePrefixTests EXCLUDE_FROM_ALL tests/AFWMaterialNoisePrefixTests.cpp)
target_link_libraries(OCUAFWMaterialNoisePrefixTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactShadowEdgeTests EXCLUDE_FROM_ALL tests/AFWCompactShadowEdgeTests.cpp)
target_link_libraries(OCUAFWCompactShadowEdgeTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWCommandConstantTests EXCLUDE_FROM_ALL tests/AFWCommandConstantTests.cpp)
target_link_libraries(OCUAFWCommandConstantTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
target_link_libraries(OpenCompositeInput PRIVATE d3d11 d3dcompiler bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWNativeExecutionTests EXCLUDE_FROM_ALL tests/AFWNativeExecutionTests.cpp)
target_link_libraries(OCUAFWNativeExecutionTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
set(AFW_NATIVE_EXECUTION_REPLAY_HEADER "" CACHE FILEPATH "Archived execution capture header for a regression replay")
if(EXISTS "${AFW_NATIVE_EXECUTION_REPLAY_HEADER}")
    add_executable(OCUAFWNativeExecutionReplayTests EXCLUDE_FROM_ALL tests/AFWNativeExecutionTests.cpp)
    target_compile_definitions(OCUAFWNativeExecutionReplayTests PRIVATE AFW_NATIVE_EXECUTION_HEADER="${AFW_NATIVE_EXECUTION_REPLAY_HEADER}")
    target_include_directories(OCUAFWNativeExecutionReplayTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(OCUAFWNativeExecutionReplayTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
endif()
set(AFW_CS_SOURCE_ROOT "" CACHE PATH "Community Shaders source for actual compact producer tests")
set(AFW_CS_CATALOG_SOURCE_ROOT "" CACHE PATH "CS 1.7.2 source for actual native catalog writer tests")
if(EXISTS "${AFW_CS_CATALOG_SOURCE_ROOT}/src/AFW/NativeCatalogCore.h")
    add_executable(OCUAFWNativeCatalogReplay EXCLUDE_FROM_ALL tests/AFWNativeCatalogReplay.cpp)
    target_link_libraries(OCUAFWNativeCatalogReplay PRIVATE d3dcompiler bcrypt nlohmann_json::nlohmann_json)
    add_executable(OCUAFWCompactCatalogReplay EXCLUDE_FROM_ALL tests/AFWCompactCatalogReplay.cpp)
    target_link_libraries(OCUAFWCompactCatalogReplay PRIVATE d3dcompiler bcrypt nlohmann_json::nlohmann_json)
    add_executable(OCUAFWCSMonoCompatibilityTests EXCLUDE_FROM_ALL tests/AFWCSMonoCompatibilityTests.cpp)
    target_link_libraries(OCUAFWCSMonoCompatibilityTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
    add_executable(OCUAFWNativeCatalogTests EXCLUDE_FROM_ALL tests/AFWNativeCatalogTests.cpp)
    target_include_directories(OCUAFWNativeCatalogTests PRIVATE "${AFW_CS_CATALOG_SOURCE_ROOT}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(OCUAFWNativeCatalogTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
endif()
if(EXISTS "${AFW_CS_SOURCE_ROOT}/src/AFW/CompactProducer.h")
    add_executable(OCUAFWCompactProducerTests EXCLUDE_FROM_ALL tests/AFWCompactProducerTests.cpp)
    target_include_directories(OCUAFWCompactProducerTests PRIVATE "${AFW_CS_SOURCE_ROOT}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(OCUAFWCompactProducerTests PRIVATE d3d11 d3dcompiler dxgi bcrypt)
    add_executable(OCUAFWCompactBindingsTests EXCLUDE_FROM_ALL tests/AFWCompactBindingsTests.cpp)
    target_include_directories(OCUAFWCompactBindingsTests PRIVATE "${AFW_CS_SOURCE_ROOT}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(OCUAFWCompactBindingsTests PRIVATE d3d11 d3dcompiler dxgi bcrypt)
    add_executable(OCUAFWCompactTerrainTests EXCLUDE_FROM_ALL tests/AFWCompactTerrainTests.cpp)
    target_include_directories(OCUAFWCompactTerrainTests PRIVATE "${AFW_CS_SOURCE_ROOT}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(OCUAFWCompactTerrainTests PRIVATE d3d11 d3dcompiler dxgi bcrypt)
endif()
add_executable(OCUAFWTargetAllocationAuditTests EXCLUDE_FROM_ALL tests/AFWTargetAllocationAuditTests.cpp)
target_link_libraries(OCUAFWTargetAllocationAuditTests PRIVATE d3d11 dxgi minhook_skse)
add_commonlibsse_plugin(AFWTargetDomainAudit
    SOURCES tests/AFWTargetDomainAuditPlugin.cpp
    NAME "AFWTargetDomainAudit" AUTHOR "AFW investigation" VERSION 1.0.0
    STRUCT_DEPENDENT COMPATIBLE_RUNTIMES 1.4.15.0)
target_precompile_headers(AFWTargetDomainAudit PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/PCH.h")
target_link_libraries(AFWTargetDomainAudit PRIVATE d3d11 minhook_skse)
set_target_properties(AFWTargetDomainAudit PROPERTIES EXCLUDE_FROM_ALL TRUE)

add_executable(OCUAFWCompactShadowDispatchTests EXCLUDE_FROM_ALL tests/AFWCompactShadowDispatchTests.cpp)
target_link_libraries(OCUAFWCompactShadowDispatchTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWResourceCreationTests EXCLUDE_FROM_ALL tests/AFWResourceCreationTests.cpp)
target_link_libraries(OCUAFWResourceCreationTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactDerivedTargetTests EXCLUDE_FROM_ALL tests/AFWCompactDerivedTargetTests.cpp)
target_link_libraries(OCUAFWCompactDerivedTargetTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactCopyTargetTests EXCLUDE_FROM_ALL tests/AFWCompactCopyTargetTests.cpp)
target_link_libraries(OCUAFWCompactCopyTargetTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWStaticPostTests EXCLUDE_FROM_ALL tests/AFWStaticPostTests.cpp)
target_link_libraries(OCUAFWStaticPostTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWNativeRasterPostTests EXCLUDE_FROM_ALL tests/AFWNativeRasterPostTests.cpp)
target_link_libraries(OCUAFWNativeRasterPostTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWNativeSSRTests EXCLUDE_FROM_ALL tests/AFWNativeSSRTests.cpp)
target_link_libraries(OCUAFWNativeSSRTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWNativeDepthTests EXCLUDE_FROM_ALL tests/AFWNativeDepthTests.cpp)
target_link_libraries(OCUAFWNativeDepthTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWNativeOcclusionTests EXCLUDE_FROM_ALL tests/AFWNativeOcclusionTests.cpp)
target_link_libraries(OCUAFWNativeOcclusionTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactResourceMapTests EXCLUDE_FROM_ALL tests/AFWCompactResourceMapTests.cpp)
target_link_libraries(OCUAFWCompactResourceMapTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)

add_executable(OCUAFWNativeMirrorTests EXCLUDE_FROM_ALL tests/AFWNativeMirrorTests.cpp)
target_link_libraries(OCUAFWNativeMirrorTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWNativeShadowRepeatTests EXCLUDE_FROM_ALL tests/AFWNativeShadowRepeatTests.cpp)
target_link_libraries(OCUAFWNativeShadowRepeatTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)

add_executable(OCUAFWCompactSceneTrialTests EXCLUDE_FROM_ALL tests/AFWCompactSceneTrialTests.cpp)
target_link_libraries(OCUAFWCompactSceneTrialTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactVertexCaptureTests EXCLUDE_FROM_ALL tests/AFWCompactVertexCaptureTests.cpp)
target_link_libraries(OCUAFWCompactVertexCaptureTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactVertexRasterReplay EXCLUDE_FROM_ALL tests/AFWCompactVertexRasterReplay.cpp)
target_link_libraries(OCUAFWCompactVertexRasterReplay PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactNativeStoreTests EXCLUDE_FROM_ALL tests/AFWCompactNativeStoreTests.cpp)
target_link_libraries(OCUAFWCompactNativeStoreTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactManifestTests EXCLUDE_FROM_ALL tests/AFWCompactManifestTests.cpp)
target_link_libraries(OCUAFWCompactManifestTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactVolumetricTests EXCLUDE_FROM_ALL tests/AFWCompactVolumetricTests.cpp)
target_link_libraries(OCUAFWCompactVolumetricTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactDepthChainTests EXCLUDE_FROM_ALL tests/AFWCompactDepthChainTests.cpp)
target_link_libraries(OCUAFWCompactDepthChainTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactColorTraceTests EXCLUDE_FROM_ALL tests/AFWCompactColorTraceTests.cpp)
target_link_libraries(OCUAFWCompactColorTraceTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactComputeChainTests EXCLUDE_FROM_ALL tests/AFWCompactComputeChainTests.cpp)
target_link_libraries(OCUAFWCompactComputeChainTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactPostChainTests EXCLUDE_FROM_ALL tests/AFWCompactPostChainTests.cpp)
target_link_libraries(OCUAFWCompactPostChainTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactNoiseTests EXCLUDE_FROM_ALL tests/AFWCompactNoiseTests.cpp)
target_link_libraries(OCUAFWCompactNoiseTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactShadowUVTests EXCLUDE_FROM_ALL tests/AFWCompactShadowUVTests.cpp)
target_link_libraries(OCUAFWCompactShadowUVTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactRasterGridTests EXCLUDE_FROM_ALL tests/AFWCompactRasterGridTests.cpp)
target_link_libraries(OCUAFWCompactRasterGridTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)

add_executable(OCUAFWCompactHDRTests EXCLUDE_FROM_ALL tests/AFWCompactHDRTests.cpp)
target_link_libraries(OCUAFWCompactHDRTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWCompactReflectionTests EXCLUDE_FROM_ALL tests/AFWCompactReflectionTests.cpp)
target_link_libraries(OCUAFWCompactReflectionTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)

add_executable(OCUAFWCompactWaterInputTests EXCLUDE_FROM_ALL tests/AFWCompactWaterInputTests.cpp)
target_link_libraries(OCUAFWCompactWaterInputTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)

add_executable(OCUAFWCompactWaterSamplingTests EXCLUDE_FROM_ALL tests/AFWCompactWaterSamplingTests.cpp)
target_link_libraries(OCUAFWCompactWaterSamplingTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)

add_executable(OCUAFWSelectedGeometryReplay EXCLUDE_FROM_ALL tests/AFWSelectedGeometryReplay.cpp)
target_link_libraries(OCUAFWSelectedGeometryReplay PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWTemporalEyeTests EXCLUDE_FROM_ALL tests/AFWTemporalEyeTests.cpp)
target_link_libraries(OCUAFWTemporalEyeTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWFinishedFrameTests EXCLUDE_FROM_ALL tests/AFWFinishedFrameTests.cpp)
target_link_libraries(OCUAFWFinishedFrameTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWUtilityDepthTests EXCLUDE_FROM_ALL tests/AFWUtilityDepthTests.cpp)
target_link_libraries(OCUAFWUtilityDepthTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWFinishedWarpTests EXCLUDE_FROM_ALL tests/AFWFinishedWarpTests.cpp)
target_link_libraries(OCUAFWFinishedWarpTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWFinishedWaterTests EXCLUDE_FROM_ALL tests/AFWFinishedWaterTests.cpp)
target_link_libraries(OCUAFWFinishedWaterTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWFinishedWorldTests EXCLUDE_FROM_ALL ../../OpenCompositeSkyrimVR/tests/AFWFinishedEyeWorldTests.cpp)
target_link_libraries(OCUAFWFinishedWorldTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWFinishedGeometryTests EXCLUDE_FROM_ALL tests/AFWFinishedGeometryTests.cpp)
target_link_libraries(OCUAFWFinishedGeometryTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWFinishedPlayerTests EXCLUDE_FROM_ALL tests/AFWFinishedPlayerTests.cpp)
target_link_libraries(OCUAFWFinishedPlayerTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWFinishedUITests EXCLUDE_FROM_ALL tests/AFWFinishedUITests.cpp)
target_link_libraries(OCUAFWFinishedUITests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)

add_executable(OCUAFWQuerySwapTests EXCLUDE_FROM_ALL tests/AFWQuerySwapTests.cpp)
target_link_libraries(OCUAFWQuerySwapTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)

add_executable(OCUAFWQueryBoundaryProbe EXCLUDE_FROM_ALL tests/AFWQueryBoundaryProbe.cpp)
target_link_libraries(OCUAFWQueryBoundaryProbe PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)

add_executable(OCUAFWZeroTextureTests EXCLUDE_FROM_ALL tests/AFWZeroTextureTests.cpp)
target_link_libraries(OCUAFWZeroTextureTests PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)

add_executable(OCUAFWGpuWorkReplayTests EXCLUDE_FROM_ALL tests/AFWGpuWorkReplayTests.cpp)
target_link_libraries(OCUAFWGpuWorkReplayTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWProducerStateTests EXCLUDE_FROM_ALL tests/AFWProducerStateTests.cpp)
add_executable(OCUAFWCommandReplacementTests EXCLUDE_FROM_ALL tests/AFWCommandReplacementTests.cpp)
add_executable(OCUAFWSelectedCubemapTests EXCLUDE_FROM_ALL tests/AFWSelectedCubemapTests.cpp)
target_link_libraries(OCUAFWSelectedCubemapTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWReplacementAccessTests EXCLUDE_FROM_ALL tests/AFWReplacementAccessTests.cpp)
add_executable(OCUAFWProducerReadAuditTests EXCLUDE_FROM_ALL tests/AFWProducerReadAuditTests.cpp)
target_link_libraries(OCUAFWProducerReadAuditTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
target_link_libraries(OCUAFWReplacementAccessTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
target_link_libraries(OCUAFWCommandReplacementTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
target_link_libraries(OCUAFWProducerStateTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
add_executable(OCUAFWFinishedCost EXCLUDE_FROM_ALL tests/AFWFinishedCost.cpp)
target_link_libraries(OCUAFWFinishedCost PRIVATE d3d11 d3dcompiler dxgi bcrypt nlohmann_json::nlohmann_json)
add_executable(OCUAFWScreenAtlasTests EXCLUDE_FROM_ALL tests/AFWScreenAtlasTests.cpp)
target_link_libraries(OCUAFWScreenAtlasTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)

add_executable(OCUAFWCSXShaderTests EXCLUDE_FROM_ALL tests/AFWCSXShaderTests.cpp)
target_link_libraries(OCUAFWCSXShaderTests PRIVATE d3d11 d3dcompiler dxgi bcrypt minhook_skse nlohmann_json::nlohmann_json)
target_include_directories(OCUAFWCSXShaderTests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
