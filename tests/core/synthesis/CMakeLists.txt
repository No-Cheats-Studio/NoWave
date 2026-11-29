# nowave_tests_synthesis: IR synthesis, filter bank, normalisation and IR length. Links only the
# synthesis module; the include path to core/src gives white-box access to OctaveFilterBank.

nowave_add_test(nowave_tests_synthesis
    SOURCES
        SynthesisTests.cpp
    LIBS
        nowave_synthesis
)
target_include_directories(nowave_tests_synthesis PRIVATE "${NoWave_SOURCE_DIR}/core/src")
