# nowave_tests_viewport: the JUCE-free viewport modules (nowave_viewport, phase-4 plan 3.1) without
# GL and without a window, in every tree with tests (core-only too). One test file per module;
# the GL adapter is tested in tests/plugin (PluginViewportTest, hidden [.gl]/[.screenshot] tests).

nowave_add_test(nowave_tests_viewport
    SOURCES
        CameraTests.cpp
        TextureAssignmentTests.cpp
        RoomDrawDataTests.cpp
        ModelKitTests.cpp
        ModelCatalogTests.cpp
        EmitterModelsTests.cpp
        PickingTests.cpp
        ModelSheetDump.cpp
    LIBS
        nowave_viewport
)
