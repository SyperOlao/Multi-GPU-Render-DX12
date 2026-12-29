# Keep ImGui and PIX definitions private to the profiler.
include(FetchContent)
FetchContent_Declare(voxel_imgui
    URL https://codeload.github.com/ocornut/imgui/zip/refs/tags/v1.91.9b
    URL_HASH SHA256=fd37507c8476a6d14cc7c4b352401f31bcbd0f0d995d35390811e968c466f46e
)
FetchContent_MakeAvailable(voxel_imgui)
add_library(VoxelImGui STATIC
    "${voxel_imgui_SOURCE_DIR}/imgui.cpp"
    "${voxel_imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${voxel_imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${voxel_imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${voxel_imgui_SOURCE_DIR}/backends/imgui_impl_dx12.cpp"
)
target_include_directories(VoxelImGui PUBLIC "${voxel_imgui_SOURCE_DIR}")
file(GENERATE OUTPUT "$<TARGET_FILE_DIR:MGPU-Voxels>/LICENSE-ImGui.txt"
     INPUT "${voxel_imgui_SOURCE_DIR}/LICENSE.txt")

add_library(VoxelProfileData STATIC ProfileData.cpp ProfileData.h ProfileLog.cpp ProfileLog.h FrameMetrics.h)
add_library(VoxelProfiler STATIC Profiler.cpp Profiler.h RenderProbe.h Overlay.cpp Overlay.h MemorySampler.h)
target_link_libraries(VoxelProfiler PRIVATE VoxelProfileData VoxelImGui DirectXDependencies psapi)
target_compile_definitions(VoxelProfiler PRIVATE USE_PIX)
if(BUILD_TESTING)
    add_executable(ProfilerTests ../../tests/ProfilerTests.cpp)
    target_link_libraries(ProfilerTests PRIVATE VoxelProfileData)
    # Keep the existing "build VoxelTests, then ctest" workflow.
    add_dependencies(VoxelTests ProfilerTests)
    add_test(NAME ProfilerData COMMAND ProfilerTests)
endif()
