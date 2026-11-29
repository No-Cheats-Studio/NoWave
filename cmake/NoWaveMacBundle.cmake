# cmake/NoWaveMacBundle.cmake
# macOS only: bundles a pinned universal libMoltenVK.dylib into the plugin bundles (Contents/Frameworks)
# and beside nowave-cli, then re-signs ad hoc (phase-3 P3-Q5). Included from the top level under
# APPLE after the plugin and the CLI, so the targets NoWave_AU, NoWave_VST3, NoWave_Standalone and
# NoWaveCli exist when the plugin is built.
#
# Stub (P3-01): P3-04 fills it in.
