cmake_minimum_required(VERSION 3.26)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
project(MGPU-Voxels LANGUAGES CXX RC)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Select a Visual Studio x64 toolchain in CLion (MSVC and Windows SDK).")
endif()

get_filename_component(repo "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(VOXEL_ENGINE_ROOT "${repo}" CACHE PATH "Root of the shared DX12 engine and packages")
set(repo "${VOXEL_ENGINE_ROOT}")
option(VOXEL_PROFILER "Build the optional in-game CPU / GPU profiler" ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_definitions(UNICODE _UNICODE NOMINMAX)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS packages.config)
file(STRINGS packages.config packages REGEX "<package id=")
foreach(package IN LISTS packages)
    string(REGEX MATCH "id=\"([^\"]+)\" version=\"([^\"]+)\"" match "${package}")
    set(folder "${repo}/packages/${CMAKE_MATCH_1}.${CMAKE_MATCH_2}")
    if(NOT IS_DIRECTORY "${folder}")
        message(FATAL_ERROR "Missing ${folder}. Restore packages.config with NuGet into ${repo}/packages.")
    endif()
    set(${CMAKE_MATCH_1} "${folder}")
endforeach()

set(assimp "${assimp-v143}/build/native")
set(assimp_name "assimp-vc143-mt$<$<CONFIG:Debug>:d>")
set(dx_config "$<IF:$<CONFIG:Debug>,Debug,Release>")
add_library(DirectXDependencies INTERFACE)
target_include_directories(DirectXDependencies INTERFACE
    "${assimp}/include"
    "${WinPixEventRuntime}/Include/WinPixEventRuntime"
    "${directxmesh_uwp}/include"
    "${directxtex_uwp}/include"
    "${directxtk12_uwp}/include"
)
target_compile_definitions(DirectXDependencies INTERFACE
    HAS_DIRECTXMESH HAS_DIRECTXTEX HAS_DIRECTXTK12 USING_WINDOWS_GAMING_INPUT
)
target_link_libraries(DirectXDependencies INTERFACE
    "${assimp}/x64/v143/lib/${assimp_name}.lib"
    "${WinPixEventRuntime}/bin/x64/WinPixEventRuntime.lib"
    "${directxmesh_uwp}/native/lib/x64/${dx_config}/DirectXMesh.lib"
    "${directxtex_uwp}/native/lib/x64/${dx_config}/DirectXTex.lib"
    "${directxtk12_uwp}/native/lib/x64/${dx_config}/DirectXTK12.lib"
    d3d12 dxgi dxguid d3dcompiler windowscodecs
)

# Keep the renderer, tools and tests fully debuggable. The simulation runs
# on the frame thread and needs inlining even with MSVC's debug STL and CRT.
option(VOXEL_FAST_DEBUG "Optimize VoxelGeometry in Debug (disable for single stepping)" ON)
if(VOXEL_FAST_DEBUG AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    # /RTC1 conflicts with /O2. Route the original flags to all other targets
    # without changing the toolchain cache or the runtime library ABI.
    string(REGEX MATCHALL "[-/](RTC1|Od|Ob0)" voxel_debug_flags "${CMAKE_CXX_FLAGS_DEBUG}")
    foreach(flag IN LISTS voxel_debug_flags)
        string(REPLACE "${flag}" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
    endforeach()
    add_compile_options(
        "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Debug>>:$<IF:$<STREQUAL:$<TARGET_PROPERTY:NAME>,VoxelGeometry>,/O2;/Ob2;/Zo,${voxel_debug_flags}>>"
    )
endif()

# Build the shared engine libraries.
foreach(lib IN ITEMS Allocator Utils Graphics Common)
    # Nested benchmark services are not used by MGPU-Voxels.
    file(GLOB sources CONFIGURE_DEPENDS "${repo}/${lib}/*.cpp")
    add_library(${lib} STATIC ${sources})
    target_include_directories(${lib} PUBLIC "${repo}/${lib}")
endforeach()
target_compile_features(Graphics PRIVATE cxx_std_20)
target_compile_options(Graphics PRIVATE /permissive /fp:fast)
target_link_libraries(Utils PUBLIC DirectXDependencies)
target_link_libraries(Graphics PUBLIC Allocator Utils)
target_link_libraries(Common PUBLIC Graphics)

add_library(VoxelGeometry STATIC
    src/Voxels/WorldSave.h
    src/Voxels/WorldSave.cpp
    src/Voxels/Weather.h
    src/Voxels/Weather.cpp
    src/Assets/BlockTiles.cpp
    src/Assets/BlockTiles.h
    src/Rendering/GpuGenerator.cpp
    src/Rendering/GpuGenerator.h
    src/Rendering/GpuMesher.cpp
    src/Rendering/GpuMesher.h
    src/Voxels/MeshScheduler.cpp
    src/Voxels/MeshScheduler.h
    src/Voxels/GenerationQueue.h
    src/Voxels/GenerationQueue.cpp
    src/Voxels/TerrainStream.h
    src/Voxels/TerrainStream.cpp
    src/Voxels/WaterSimulation.cpp
    src/Rendering/WaterSurface.cpp
    src/Voxels/SurfaceTile.h
    src/Voxels/TerrainFeatures.h
    src/Voxels/TerrainFeatures.cpp
    src/Voxels/BlockRegistry.h
    src/Voxels/WorldSettings.cpp
    src/Voxels/WorldSettings.h
    src/Voxels/StreamBudget.h
    src/Voxels/ChunkLod.cpp
    src/Voxels/ChunkLod.h
    src/Voxels/VoxelChunk.cpp
    src/Voxels/VoxelChunk.h
    src/Voxels/VoxelMesher.cpp
    src/Voxels/VoxelMesher.h
    src/Voxels/VoxelModelBuilder.cpp
    src/Voxels/VoxelModelBuilder.h
        src/Voxels/VoxelRaycast.cpp
        src/Voxels/VoxelRaycast.h
        src/Voxels/ChunkCoord.h
        src/Voxels/ChunkNeighbors.h
        src/Voxels/VoxelWorld.cpp
        src/Voxels/VoxelWorld.h
        src/Voxels/VoxelTerrain.cpp
        src/Voxels/VoxelTerrain.h
)
target_include_directories(VoxelGeometry PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(VoxelGeometry PUBLIC Common)

include(CTest)
if(BUILD_TESTING)
    add_executable(VoxelTests tests/VoxelTests.cpp tests/WorldSaveTests.cpp tests/LodTests.cpp
        src/Controllers/Camera/VoxelCameraController.cpp)
    target_link_libraries(VoxelTests PRIVATE VoxelGeometry)
    # The camera controller pulls in the engine's PIX markers in Debug.
    add_custom_command(TARGET VoxelTests POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${WinPixEventRuntime}/bin/x64/WinPixEventRuntime.dll" "$<TARGET_FILE_DIR:VoxelTests>"
        VERBATIM
    )
    add_executable(VoxelGpuTests tests/GpuMesherTests.cpp)
    target_link_libraries(VoxelGpuTests PRIVATE VoxelGeometry)
    add_dependencies(VoxelTests VoxelGpuTests)
    add_test(NAME VoxelGpuMeshing COMMAND VoxelGpuTests WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(VoxelGpuMeshing PROPERTIES TIMEOUT 90)
    foreach(suite IN ITEMS Palette Materials World Meshing Binary Visibility Camera Streaming Streaming3D Lod Generation Scheduler Settings Biomes Caves Features Water WaterFlow Weather Saves)
        add_test(NAME Voxel${suite} COMMAND VoxelTests ${suite})
    endforeach()
    set_tests_properties(VoxelMaterials PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
endif()

function(add_sample target source_dir runtime resource_target)
    add_executable(${target} WIN32
        "${source_dir}/Source.cpp"
        "${source_dir}/SampleApp.cpp" "${source_dir}/SampleApp.h"
        "${source_dir}/FrameResource.cpp" "${source_dir}/FrameResource.h"
    )
    target_compile_options(${target} PRIVATE /fp:fast)
    target_link_libraries(${target} PRIVATE VoxelGeometry)
    set_target_properties(${target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${runtime}"
        VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:${target}>"
    )

    set(data "${repo}/Data/Common")
    if(IS_DIRECTORY "${source_dir}/Data")
        list(APPEND data "${source_dir}/Data")
    endif()
    file(GLOB_RECURSE data_files CONFIGURE_DEPENDS
        "${repo}/Data/Common/*" "${source_dir}/Data/*")
    add_custom_command(
        OUTPUT "${runtime}/Data/.copied"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different ${data} "${runtime}/Data"
        COMMAND "${CMAKE_COMMAND}" -E touch "${runtime}/Data/.copied"
        DEPENDS ${data_files} "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt"
        VERBATIM
    )
    add_custom_target(${resource_target}
        DEPENDS "${runtime}/Data/.copied"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${assimp}/x64/v143/bin/${assimp_name}.dll"
            "${WinPixEventRuntime}/bin/x64/WinPixEventRuntime.dll" "${runtime}"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
            "${repo}/Shaders/Common" "${source_dir}/Shaders" "${runtime}/Shaders"
        VERBATIM
    )
    add_dependencies(${target} ${resource_target})
endfunction()

add_sample(MGPU-Voxels "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>" VoxelResources)
target_link_libraries(MGPU-Voxels PRIVATE comctl32)
if(VOXEL_PROFILER)
    add_subdirectory(src/Profiling)
    target_link_libraries(MGPU-Voxels PRIVATE VoxelProfiler)
    target_compile_definitions(MGPU-Voxels PRIVATE VOXEL_PROFILER)
endif()
target_sources(MGPU-Voxels PRIVATE
    src/Enums.h
    src/Controllers/Camera/VoxelCameraController.cpp
    src/Controllers/Camera/VoxelCameraController.h
    src/App/VoxelBenchmark.cpp
    src/App/VoxelBenchmark.h
    src/App/VoxelOptions.h
    src/App/WorldDialog.cpp
    src/App/WorldDialog.h
    src/App/WorldDialog.rc
    src/App/WorldDialogIds.h
    src/App/BuildDemoScene.cpp
    src/App/BuildDemoScene.h
    src/Scene/Scene.cpp
    src/Scene/Scene.h
    src/Scene/RenderScene.cpp
    src/Scene/RenderScene.h
    src/Scene/ISceneModule.h
    src/Scene/SceneModules.cpp
    src/Scene/SceneModules.h
    src/Modules/Voxels/VoxelModule.cpp
    src/Modules/Voxels/VoxelModule.h
    src/Modules/Demo/CameraModule.cpp
    src/Modules/Demo/CameraModule.h
    src/Modules/Demo/LightingModule.cpp
    src/Modules/Demo/LightingModule.h
    src/Modules/Demo/SkyModule.cpp
    src/Modules/Demo/SkyModule.h
    src/Modules/Demo/FloorModule.cpp
    src/Modules/Demo/FloorModule.h
    src/Assets/VoxelAssets.cpp
    src/Assets/VoxelAssets.h
    src/Rendering/ChunkVisibility.h
    src/Rendering/WaterSurface.h
    src/Rendering/VoxelRenderer.cpp
    src/Rendering/VoxelRenderer.h
    src/Rendering/VoxelPipelines.cpp
    src/Rendering/VoxelPipelines.h
    src/Rendering/RenderTargets.cpp
    src/Rendering/RenderTargets.h
    src/Rendering/FrameRing.cpp
    src/Rendering/FrameRing.h
)
add_sample(SingleGPU "${repo}/SingleGPU" "${CMAKE_CURRENT_BINARY_DIR}/SingleGPU/$<CONFIG>" SingleGPUResources)
