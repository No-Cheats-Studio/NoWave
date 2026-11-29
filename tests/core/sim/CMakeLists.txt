# nowave_tests_sim: raytracer validation on the GPU and its CPU port (energy estimators, RT60
# against Eyring per band, ray-count independence, chunking, CPU against GPU parity, thread-count
# independence), device ids and list, std430 layouts against the compiled shader, chunk plan and
# emitter layout. JUCE-free: links only the core and its private module headers (white-box access
# to VulkanRaytracer and CpuRaytracer).

nowave_add_test(nowave_tests_sim
    SOURCES
        ChunkPlanTests.cpp
        CpuRaytracerTests.cpp
        DeviceTests.cpp
        EmitterLayoutTests.cpp
        EstimatorTests.cpp
        LayoutTests.cpp
        ParityTests.cpp
        ReverbTimeTest.cpp
        SimTestScenes.h
    LIBS
        NoWave::core
        nowave_core_internal
        nowave_sim_spirv
)

# The engine without Vulkan (P06): the hidden Catch2 test [.no-vulkan] runs once with the test
# hook (no loader at all) and once with the real loader but all drivers disabled. It fails if
# started without one of the variables.
set(_nowave_no_vulkan_test "Without Vulkan only the CPU is listed and the engine computes on it")
add_test(NAME "sim/devices: ${_nowave_no_vulkan_test} (NOWAVE_FORCE_NO_VULKAN=1)"
         COMMAND nowave_tests_sim "${_nowave_no_vulkan_test}")
set_tests_properties("sim/devices: ${_nowave_no_vulkan_test} (NOWAVE_FORCE_NO_VULKAN=1)"
                     PROPERTIES ENVIRONMENT "NOWAVE_FORCE_NO_VULKAN=1" LABELS "sim;cpu;devices")
add_test(NAME "sim/devices: ${_nowave_no_vulkan_test} (VK_LOADER_DRIVERS_DISABLE=*)"
         COMMAND nowave_tests_sim "${_nowave_no_vulkan_test}")
set_tests_properties("sim/devices: ${_nowave_no_vulkan_test} (VK_LOADER_DRIVERS_DISABLE=*)"
                     PROPERTIES ENVIRONMENT "VK_LOADER_DRIVERS_DISABLE=*" LABELS "sim;cpu;devices")
