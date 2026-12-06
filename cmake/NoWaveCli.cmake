# cmake/NoWaveCli.cmake
# nowave-cli, the command-line renderer (phase-3 plan 3.5; P3-10 implements it). A console program
# over the same processor as the plugin: like tests/plugin it links the plugin's shared-code target
# NoWave and takes its include paths and JUCE/plugin definitions. No juce_add_console_app: that would
# compile the JUCE modules a second time.
#
# Artefact: <build>/NoWaveCli_artefacts/<config>/nowave-cli[.exe], beside NoWave_artefacts (the
# generator expression in the output directory stops multi-config generators from adding a second
# <config> subdirectory).

add_executable(NoWaveCli
    tools/cli/main.cpp
    tools/cli/CliOptions.cpp
    tools/cli/CliOptions.h
)
# Texture and font seams (P4-Q1, P5-01; cmake/NoWavePlugin.cmake): the CLI never shows the editor,
# so it gets both stubs and carries no texture and no font data.
target_link_libraries(NoWaveCli PRIVATE NoWave nowave_texture_stub nowave_font_stub nowave_compile_options)
target_include_directories(NoWaveCli PRIVATE "$<TARGET_PROPERTY:NoWave,INCLUDE_DIRECTORIES>")
target_compile_definitions(NoWaveCli PRIVATE "$<TARGET_PROPERTY:NoWave,COMPILE_DEFINITIONS>")
set_target_properties(NoWaveCli PROPERTIES
    OUTPUT_NAME nowave-cli
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/NoWaveCli_artefacts/$<CONFIG>"
)
