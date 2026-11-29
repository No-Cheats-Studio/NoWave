# nowave_tests_convolution: zero-latency convolution against a double-precision direct
# convolution, crossfade, allocation freedom and kernel handover ([convolution]), plus the
# real-time benchmark ([convolution][bench], excluded by default with -LE bench).

nowave_add_test(nowave_tests_convolution ALLOC_COUNTER
    SOURCES
        ConvolverTests.cpp
        ConvolverBench.cpp
    LIBS
        nowave_convolution
)
