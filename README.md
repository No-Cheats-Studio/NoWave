# NoWave

[![CI](https://github.com/No-Cheats-Studio/NoWave/actions/workflows/ci.yml/badge.svg)](https://github.com/No-Cheats-Studio/NoWave/actions/workflows/ci.yml)
[![Build and publish release](https://github.com/No-Cheats-Studio/NoWave/actions/workflows/release.yml/badge.svg)](https://github.com/No-Cheats-Studio/NoWave/actions/workflows/release.yml)

NoWave is a room-acoustics effect for audio. You describe a room (geometry, surface
materials, sound sources, microphone positions); NoWave simulates how sound travels through it
with raytracing, builds a room impulse response from the result and convolves your audio with
it, without adding latency. It is a product of [No Cheats](https://no-cheats.de).

It comes in three forms from one code base:

- **Plugin**: VST3 and Standalone application (JUCE).
- **`NoWave::core`**: a C++20 library without any plugin framework (scene, simulation,
  synthesis, convolution, engine).
- **`NoWave::c` / `NoWave::c_shared`**: a C API (`nw_` prefix) over the engine, as a static and
  a shared library.

> **Status: 0.9.x, on the way to 1.0.** The current version is 0.9.1 (end of phase 1 of the
> 1.0 roadmap). Interfaces may still change; the C API makes no ABI or API promise before 2.0.
> Build and tests are verified on Windows. Linux and macOS are set up in CI and in the presets
> but are not yet verified on real systems. Anything not listed under *Features* is not
> implemented yet.

## Features

State of phase 1:

- **Raytracing** of the room on a Vulkan GPU or on the CPU. NoWave has its own CPU raytracer
  that mirrors the compute shader, so it also runs on machines without a usable GPU. Vulkan is
  loaded at runtime (volk) and is optional: without a Vulkan driver the CPU is used.
- **Six octave bands** (125 Hz to 4 kHz) for the energy of the simulation. The impulse response
  is synthesised from the band energies with unbiased energy estimators.
- **Zero-latency convolution** (partitioned FFT with PFFFT) with a lock-free handover of new
  impulse responses and a 25 ms crossfade.
- **Level-neutral output**: the impulse response is normalised per receiver.
- **Up to 8 sources and 8 receivers** in the core and the C API. The plugin works with mono or
  stereo in and out.
- **Impulse-response length** up to 10 s at 44.1 to 192 kHz, limited by a memory budget.
- **Rooms**: six built-in presets (Treated Studio, Concert Hall, Glass Atrium, Living Room,
  Underground Garage, Classroom) and your own `.obj` or `.fbx` files.
- **Materials**: ten built-in acoustic materials with absorption per band and scattering.
- **Device choice**: automatic, a specific GPU or the CPU; a status line shows what ran.
- **Plugin**: 3D room view with optional ray display, ray density and bounce settings,
  per-channel EQ, input and output gain, dry/wet.
- **C API** with a C11 round-trip test.
- **CI** on Windows, Linux and macOS (`.github/workflows/ci.yml`).

## Build

Requirements on every platform:

- CMake 3.25 or newer and Git
- A C++20 compiler (MSVC, GCC or Clang) and a C compiler
- Vulkan headers and the `glslc` shader compiler (Vulkan SDK or system packages). A Vulkan
  driver is **not** needed to build or to run.

All dependencies (JUCE, Catch2, glm, tinyobjloader, ufbx, PFFFT, volk) are downloaded by CMake
(`FetchContent`) on the first configure.

| Platform | Configure | Build |
|---|---|---|
| Windows (Visual Studio, Vulkan SDK with `VK_SDK_PATH`) | `cmake --preset windows-release` | `cmake --build --preset windows-release` |
| Linux | `cmake --preset linux-release` | `cmake --build --preset linux-release --parallel 2` |
| macOS (Apple Silicon, arm64) | `cmake --preset macos-release` | `cmake --build --preset macos-release` |

`build.bat` runs the Windows steps. `test.bat` starts the Standalone and builds it first if
needed. Further presets: `windows-debug`, and `ci-windows`, `ci-linux`, `ci-macos` (plugin, C API
and tests, as used by CI).

Linux needs the development packages for the JUCE audio and GUI back ends (ALSA, JACK, X11 and
its extensions, FreeType, Fontconfig, OpenGL) plus `libvulkan-dev` and `glslc`; the exact list
is in `.github/workflows/ci.yml`. On macOS the CI installs
`molten-vk vulkan-loader vulkan-headers shaderc` with Homebrew and sets `VULKAN_SDK` to the
Homebrew prefix.

Artefacts (Windows, release preset):

- `build/release/NoWave_artefacts/Release/VST3/NoWave.vst3`
- `build/release/NoWave_artefacts/Release/Standalone/NoWave.exe`

CMake options:

| Option | Meaning |
|---|---|
| `NOWAVE_BUILD_PLUGIN` | JUCE plugin (VST3, Standalone). On when NoWave is the top-level project, off as a subproject. |
| `NOWAVE_BUILD_TESTS` | Catch2 test programs, registered with CTest. Same default as the plugin. |
| `NOWAVE_BUILD_C_API` | C API (`NoWave::c`, `NoWave::c_shared`). Always on by default. |

## Tests

Every Catch2 tag becomes a CTest label, for example `convolution`, `synthesis`, `scene`, `sim`,
`engine`, `devices`, `plugin`, `capi`, `level`, `version`, `types`. Tests labelled `gpu` need a
Vulkan device and are reported as skipped without one; `bench` marks benchmarks.

```
cmake --build --preset windows-release
ctest --test-dir build/release -C Release -LE bench --output-on-failure
ctest --test-dir build/release -C Release -L "convolution|synthesis"     # a subset
```

## Use the library

NoWave builds as a CMake subproject. As a subproject it builds only the libraries, without the
plugin and the tests:

```cmake
include(FetchContent)
FetchContent_Declare(NoWave
    GIT_REPOSITORY https://github.com/No-Cheats-Studio/NoWave.git
    GIT_TAG        <tag-or-commit>)
FetchContent_MakeAvailable(NoWave)

add_executable(app main.cpp)
target_link_libraries(app PRIVATE NoWave::core)   # C++20 library
# C consumers: NoWave::c (static) or NoWave::c_shared (shared), header <nowave/nowave.h>
```

### C++

```cpp
#include <nowave/nowave.hpp>

#include <array>
#include <span>
#include <vector>

int main()
{
    nowave::EngineConfig config;
    config.sampleRate = 48000.0;
    config.maxBlockSize = 512;
    config.numSources = 1;
    config.numReceivers = 2;
    config.device = nowave::DeviceId::cpu(); // default: automatic() (GPU if there is one)
    nowave::Engine engine(config);

    engine.setScene(nowave::RoomPresets::createMesh(nowave::RoomPresetId::Studio));

    nowave::Emitter source;
    source.position = { -2.0f, 1.5f, 0.0f };
    source.direction = { 1.0f, 0.0f, 0.0f };
    std::array<nowave::Emitter, 2> ears;
    ears[0].position = { 2.0f, 1.5f, -0.1f };
    ears[1].position = { 2.0f, 1.5f, 0.1f };
    ears[0].direction = ears[1].direction = { -1.0f, 0.0f, 0.0f };
    engine.setEmitters(std::span(&source, 1), ears);

    engine.prepare(48000.0, 512);
    if (engine.simulate().status != nowave::SimulationStatus::Ready) // blocking, one pass
        return 1;

    std::vector<float> in(512, 0.0f), left(512), right(512);
    in[0] = 1.0f; // a unit impulse returns the impulse response
    const float* inputs[] = { in.data() };
    float* outputs[] = { left.data(), right.data() };
    engine.process(inputs, outputs, 512); // real-time safe, no latency
    return 0;
}
```

For a live room call `engine.start()` instead of `simulate()`: a simulation thread watches the
scene, the emitters and the settings and swaps in new impulse responses while `process()` keeps
running.

### C

```c
#include <nowave/nowave.h>

#include <stdio.h>

int main(void)
{
    nw_engine_config config;
    nw_engine* engine = NULL;
    nw_emitter source = { { -2.0f, 1.5f, 0.0f }, { 1.0f, 0.0f, 0.0f }, NW_PATTERN_OMNIDIRECTIONAL };
    nw_emitter ears[2] = {
        { { 2.0f, 1.5f, -0.1f }, { -1.0f, 0.0f, 0.0f }, NW_PATTERN_CARDIOID },
        { { 2.0f, 1.5f, 0.1f }, { -1.0f, 0.0f, 0.0f }, NW_PATTERN_CARDIOID },
    };
    float in[512] = { 1.0f }, left[512], right[512];
    const float* inputs[] = { in };
    float* outputs[] = { left, right };

    nw_engine_config_init(&config);
    config.num_sources = 1;
    config.num_receivers = 2;
    config.device = "cpu";
    if (nw_engine_create(&config, &engine) != NW_OK
        || nw_engine_load_room_preset(engine, "studio") != NW_OK
        || nw_engine_set_emitters(engine, &source, 1, ears, 2) != NW_OK
        || nw_engine_prepare(engine, config.sample_rate, config.max_block_size) != NW_OK
        || nw_engine_simulate(engine) != NW_OK
        || nw_engine_process(engine, inputs, outputs, 512) != NW_OK)
    {
        fprintf(stderr, "NoWave %s: %s\n", nw_version_string(), nw_last_error_message());
        nw_engine_destroy(engine);
        return 1;
    }
    nw_engine_destroy(engine);
    return 0;
}
```

Every `nw_` function returns an `nw_result`; `nw_last_error_message()` describes the last error
of the calling thread. `nw_engine_process()`, `nw_engine_reset()` and
`nw_engine_get_tail_seconds()` are real-time safe. The full interface and the threading rules
are documented in `capi/include/nowave/nowave.h`.

## Using the plugin

- **Room**: choose a preset or drop or browse for a `.obj` or `.fbx` file. The settings of a
  custom room are stored per room in the plugin state.
- **Output / Input**: *Vocal* is a directional single source, *Speaker Box* two sources at
  +/-30 degrees, *PA* two separate stereo speakers. Inputs are a microphone with a selectable
  pattern, two slightly angled ears, or two independent PA microphones.
- **Device**: automatic, a specific GPU or the CPU. The status line shows *Computing*, *Ready*,
  *No room* and so on.
- **Ray density / Max bounces**: more rays and bounces give a smoother simulation and take
  longer to calculate. **Show rays** draws the traced paths in the 3D view.
- **Input / Dry/Wet / Output**: gain before the room, dry/wet mix and output gain. There is no
  limiter, so the output can clip.
- **3D navigation**: hold the left mouse button and use **W/A/S/D** to move, **Space** to go up
  and **Ctrl** to go down.

Without a room, or until the first impulse response is ready, the dry signal passes. Until then
the plugin reports the longest possible tail (10 s) to the host, so hosts that ask only once do
not cut the reverb.

## Releases

*Actions, Build and publish release, Run workflow* builds VST3 and Standalone for Windows and
Linux. The tag (for example `v0.9.1`) must match the project version in `CMakeLists.txt`. The
workflow publishes a ZIP and an installer (`.exe`) for Windows and a TAR.GZ and a Debian package
(`.deb`) for Linux. Every package carries the licence texts of the bundled third-party libraries
in `THIRD_PARTY_LICENSES/`. The Linux packages are not yet verified on a Linux system.

## License

NoWave is licensed under the **GNU Affero General Public License v3.0** (AGPL-3.0), see
[`LICENSE`](LICENSE). The licence texts of the third-party libraries (ufbx, PFFFT, volk, glm,
tinyobjloader) are shipped with the release packages; the texts kept in the repository are in
`packaging/licenses/`.

## About

NoWave is a product of [No Cheats](https://no-cheats.de).

**Development:** The project was developed with the support of **ChatGPT Luna 6**.
