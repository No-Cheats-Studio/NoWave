# nowave_tests_engine (phase-1 P09): the engine with its simulation thread and synchronous
# simulate(), callbacks, sample-rate change without a new trace, allocation-free process(),
# kernel handover under stress, the memory budget with 8 x 8 paths ([engine]), level neutrality
# over the plugin's emitter types ([level]), device switch, time slices and device loss on the
# GPU ([engine][gpu]), exceptions injected into a pass, a rate change with the thread running and
# NaN/Inf in the input (reviews R1-W1, R2). White-box access to the GPU raytracer (time slices,
# device-loss hook) and the engine's fault hook (engine/FaultInjection.h): nowave_core_internal.

nowave_add_test(nowave_tests_engine ALLOC_COUNTER
    SOURCES
        EngineTests.cpp
        LevelNeutralityTests.cpp
        Q10Rt60Test.cpp
        Rt60DiagnosisTest.cpp   # [.rt60diag], P5-07
    LIBS
        NoWave::core
        nowave_core_internal
)
target_include_directories(nowave_tests_engine PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../sim")
