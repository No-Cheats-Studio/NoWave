# NoWave roadmap

Current version: **1.0.0**. This file is short on purpose; the README describes what NoWave
does today, including *Known limitations*.

## Done in 1.0

- **Simulation**: raytracing on a Vulkan GPU or the CPU, six octave bands, level-neutral impulse
  responses, up to 8 sources and 8 receivers, late reverb continued with the Eyring decay of the
  room.
- **Convolution**: zero latency, level-compensated crossfade when the impulse response changes
  (200 ms in the plugin), up to three sidechain inputs.
- **Rooms and materials**: six preset scenes, a room generator with seeds, 24 built-in materials
  with a JSON format and a user folder, own `.obj` and `.fbx` rooms, scene files (`.json`),
  textures and furniture models in the 3D view, furniture editing including adding pieces.
- **Editor**: the No Cheats look, free window size, Generator and Material editor panels, a new
  start screen, Standalone with routing matrix, meters and an input-muted banner.
- **Delivery**: plugin (VST3, Audio Unit), Standalone, `nowave-cli`, a C API and an installable
  CMake SDK; versioned plugin state; CI and release workflow for Windows, Linux and macOS.

## Before relying on it

- Run CI on Linux and macOS and try the packages there (not done yet).
- Try the sidechain inputs, the Standalone's live audio and a monitor move at another DPI on real
  systems and in real DAWs (not done yet).

## After 1.0

- A fix for the single late echo at high bounce counts.
- A shorter crossfade for follow-up impulse responses of moving sources, and separate input
  routing per kernel set (the remaining stereo error is below 0.21 dB).
- A lower memory peak when loading very large room files.
- Delete and *open folder* for user materials, and the PBR import in the Material editor.
- Scattering of textiles from measurements or a macro-geometry allowance.
- ASIO in the Standalone (needs a licence decision).
