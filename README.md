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

> **Status: 0.9.x, on the way to 1.0.** The current version is 0.9.2 (end of phase 2 of the
> 1.0 roadmap). Interfaces may still change; the C API makes no ABI or API promise before 2.0.
> Build and tests are verified on Windows. Linux and macOS are set up in CI and in the presets
> but are not yet verified on real systems. Anything not listed under *Features* is not
> implemented yet.

## Features

State of phase 2:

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
  Underground Garage, Classroom), generated rooms and your own `.obj` or `.fbx` files.
- **Room generator**: a regular polygon with 3 to 32 walls, material shares in percent per
  surface with placement rules, furniture, all reproducible from seeds. The presets are scenes
  of this generator.
- **Scenes**: a JSON format (`nowave-scene`) that stores the parameters of a room, never the
  geometry.
- **Materials**: 24 built-in acoustic materials in 18 classes with absorption and scattering per
  band, a JSON format (`nowave-material`), a user folder for your own materials and an estimate
  of the scattering from height or normal maps (PBR).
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

All dependencies (JUCE, Catch2, glm, nlohmann/json, tinyobjloader, ufbx, PFFFT, volk) are
downloaded by CMake (`FetchContent`) on the first configure.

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
`engine`, `devices`, `plugin`, `capi`, `level`, `version`, `types`, `material`, `generator`. Tests labelled `gpu` need a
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

## Materials

A material has an id (`[a-z0-9][a-z0-9_-]*`, at most 63 characters), a name, one of 18 classes
(`concrete`, `plaster`, `wood_solid`, ...), energy **absorption per octave band** (125 Hz to
4 kHz), **scattering** (one value or one per band), the surfaces it may cover (`wall`, `floor`,
`ceiling`, `furniture`), a placement rule for the room generator, keywords for matching imported
names and a viewport style. The 24 built-in materials are embedded in the library; their values
come from Vorlaender, *Auralization* (2008), through the table of
[pyroomacoustics](https://github.com/LCAV/pyroomacoustics) (MIT, first six bands), and from
documented estimates. Every material lists its sources (`references`) and whether a value is
literature, estimated or from the user (`provenance`).

A material file (`nowave-material`, version 1), shortened (a file of your own needs its own id;
the built-in ids such as `plaster` are reserved):

```json
{
  "format": "nowave-material",
  "version": 1,
  "id": "my_plaster",
  "name": "My plaster",
  "class": "plaster",
  "absorption": [0.02, 0.02, 0.03, 0.03, 0.04, 0.05],
  "scattering": 0.1,
  "surfaces": ["wall", "ceiling"],
  "placement": { "rule": "fill" },
  "provenance": "literature"
}
```

- **User folder**: `<id>.json` files in this folder are loaded as your own materials. Built-in ids
  are reserved and cannot be replaced; a bad file is rejected with a diagnostic and does not stop
  the others. Nothing is written unless you save a material.
  - Windows: `%APPDATA%\NoWave\materials`
  - macOS: `~/Library/Application Support/NoWave/materials`
  - Linux: `$XDG_DATA_HOME/nowave/materials`, else `~/.local/share/nowave/materials`
  - `NOWAVE_USER_DATA_DIR` replaces the base folder on every system (materials go to
    `<NOWAVE_USER_DATA_DIR>/materials`).
- **PBR estimate**: a height map or a normal map (a pixel buffer; NoWave does not decode image
  files) gives the RMS roughness of the surface. A Kirchhoff/Rayleigh model turns it into
  scattering per band; absorption comes from the class. The result is an ordinary material that
  you can edit before you add it. Without a map you get the scattering floor of the class.

## Room generator and scenes

The generator builds the triangle mesh of a room from a few parameters (`nowave::buildScene`,
`nw_scene_build`):

- **Floor plan**: a regular polygon with 3 to 32 walls (4 = rectangle), rotated and scaled to
  exactly *width* x *length*; *height* is the ceiling height. The surface is divided into cells
  of `patchSize` metres.
- **Materials**: a list of shares per surface (walls count as one surface, then floor and
  ceiling). A share is a percentage of the area or `fill` (everything that is left). Its
  **placement rule** decides where it goes: `fill`, `scatter`, `band`, `panels`, `openings`
  (windows, doors), `grid`, `central` or `perimeter`. The material supplies a default rule; a
  share can override it. The shares must not sum to more than 100 %; the build reports the
  target and the achieved share.
- **Seeds**: the room seed drives the distribution, the furnishing seed the furniture. The same
  scene and library give the same mesh on the same platform. Less density keeps a subset of the
  furniture of a higher density.
- **Furnishing**: a catalogue of 23 pieces and 8 styles (`classroom`, `concert`, `garage`,
  `lobby`, `living`, `office`, `studio`, `none`), a density from 0 to 1, and *keep-clear zones*
  (for example around sources and listeners). Pieces are placed without overlap. Generated
  pieces get ids like `bookshelf-1`; you can move or remove them (overrides) and add pieces of
  the catalogue.

A scene (`nowave-scene`, version 1) stores these parameters, the overrides and the materials it
uses that are not built in, so it works without your user folder. It never stores geometry or
file paths. Only `format`, `version`, `name` and `room` are required; everything else has a
default. Shortened:

```json
{
  "format": "nowave-scene",
  "version": 1,
  "name": "Concert Hall",
  "room": {
    "width": 22.0, "length": 36.0, "height": 12.0,
    "floorPlan": { "type": "regular", "walls": 4, "rotationDegrees": 0.0 },
    "patchSize": 1.0,
    "seed": 21,
    "walls": [
      { "material": "limestone", "percent": 16.67,
        "placement": { "rule": "band", "heightFromM": 10.0, "heightToM": 12.0 } },
      { "material": "wood_panel", "fill": true }
    ],
    "floor": [ { "material": "parquet", "fill": true } ],
    "ceiling": [ { "material": "plaster", "fill": true } ]
  },
  "furnishing": { "enabled": true, "style": "concert", "density": 0.4, "seed": 18 }
}
```

The **six room presets are scenes** (`core/resources/scenes/*.json`, embedded in the library),
so you can load one, change it and build it again. Keys: `studio`, `concert_hall`,
`glass_atrium`, `living_room`, `parking_garage`, `classroom` (the old keys `small_room` and
`cathedral` still work). Errors and warnings of reading and building carry a stable code and a
JSON pointer.

### C++: generated room

```cpp
#include <nowave/nowave.hpp>

#include <cstdio>
#include <vector>

int main()
{
    // A user material from a height map (here a synthetic 64 x 64, 8-bit pixel buffer).
    std::vector<unsigned char> pixels(64 * 64);
    for (std::size_t i = 0; i < pixels.size(); ++i)
        pixels[i] = static_cast<unsigned char>((i * 37) % 256);
    nowave::PbrInput pbr;
    pbr.height = nowave::ImageView { pixels.data(), 64, 64, 1, 8, 64 };
    pbr.tileSizeM = 0.5f;
    pbr.displacementDepthM = 0.01f;
    pbr.materialClass = nowave::MaterialClass::Plaster;

    nowave::MaterialLibrary library = nowave::MaterialLibrary::withBuiltIns();
    auto estimate = library.estimateFromPbr(pbr, "rough_plaster", "Rough plaster");
    if (!estimate.ok() || !library.add(estimate.value->material).ok())
        return 1;

    // A preset is a scene document: change it and build it.
    auto preset = nowave::RoomPresets::sceneDocument(nowave::RoomPresetId::Classroom);
    if (!preset.ok())
        return 1;
    nowave::SceneDocument scene = *preset.value;
    scene.room.seed = 7;      // other material distribution
    scene.furnishing.seed = 7; // other furniture
    scene.room.walls = { nowave::MaterialShare { "rough_plaster", 0.0f, true, std::nullopt } };

    auto built = nowave::buildScene(scene, library);
    if (!built.ok())
        return 1;
    for (const nowave::Diagnostic& warning : built.value->warnings)
        std::printf("%s %s: %s\n", warning.code.c_str(), warning.path.c_str(), warning.message.c_str());
    std::printf("%zu triangles\n", built.value->mesh->triangles.size());
    const std::string json = nowave::writeSceneJson(scene, library); // portable scene file

    nowave::EngineConfig config;
    config.numSources = 1;
    config.numReceivers = 1;
    config.device = nowave::DeviceId::cpu();
    nowave::Engine engine(config);
    engine.setScene(built.value->mesh);

    nowave::Emitter source, ear;
    source.position = { -2.0f, 1.2f, -1.0f };
    ear.position = { 2.0f, 1.2f, 1.0f };
    engine.setEmitters(std::span(&source, 1), std::span(&ear, 1));
    engine.prepare(48000.0, 512);
    return engine.simulate().status == nowave::SimulationStatus::Ready && !json.empty() ? 0 : 1;
}
```

### C: materials and scenes

```c
#include <nowave/nowave.h>

#include <stdio.h>

int main(void)
{
    nw_material_library* library = NULL;
    nw_scene* scene = NULL;
    nw_engine* engine = NULL;
    nw_engine_config config;
    nw_material_definition rough;
    nw_room_params room;
    nw_surface_share wall;
    nw_furnishing_params furnishing;
    nw_mesh_counts counts = { sizeof counts, 0, 0, 0 };
    nw_emitter source = { { -2.0f, 1.2f, -1.0f }, { 1.0f, 0.0f, 0.0f }, NW_PATTERN_OMNIDIRECTIONAL };
    nw_emitter ear = { { 2.0f, 1.2f, 1.0f }, { -1.0f, 0.0f, 0.0f }, NW_PATTERN_CARDIOID };
    int32_t index = 0;
    int32_t i = 0;
    int32_t diagnostics = 0;

    /* A material in a copy of the built-in library (built-in ids cannot be replaced). */
    nw_material_definition_init(&rough);
    snprintf(rough.id, sizeof rough.id, "%s", "rough_plaster");
    snprintf(rough.name, sizeof rough.name, "%s", "Rough plaster");
    for (i = 0; i < NW_BAND_COUNT; ++i)
    {
        rough.absorption[i] = 0.05f;
        rough.scattering[i] = 0.3f;
    }

    /* A room from a preset: another size, a wall material, furniture. */
    nw_room_params_init(&room);
    room.width = 8.0f;
    room.length = 6.0f;
    room.walls = 6; /* hexagon */
    room.seed = 7;
    nw_surface_share_init(&wall);
    wall.fill = 1;
    snprintf(wall.material_id, sizeof wall.material_id, "%s", "rough_plaster");
    nw_furnishing_params_init(&furnishing);
    snprintf(furnishing.style, sizeof furnishing.style, "%s", "living");
    furnishing.density = 0.6f;
    furnishing.seed = 3;
    nw_engine_config_init(&config);
    config.num_sources = 1;
    config.num_receivers = 1;
    config.device = "cpu";

    if (nw_material_library_create(1, &library) != NW_OK
        || nw_material_library_add(library, &rough, 0, &index) != NW_OK
        || nw_scene_create(&scene) != NW_OK
        || nw_scene_load_preset(scene, "living_room") != NW_OK
        || nw_scene_set_room(scene, &room) != NW_OK
        || nw_scene_set_surface_mix(scene, NW_SURFACE_WALL, &wall, 1) != NW_OK
        || nw_scene_set_furnishing(scene, &furnishing) != NW_OK
        || nw_scene_build(scene, library) != NW_OK /* warnings: nw_scene_diagnostic_get() */
        || nw_scene_mesh_counts(scene, &counts) != NW_OK
        || nw_engine_create(&config, &engine) != NW_OK
        || nw_engine_set_scene(engine, scene) != NW_OK /* shares the mesh of the build */
        || nw_engine_set_emitters(engine, &source, 1, &ear, 1) != NW_OK
        || nw_engine_prepare(engine, config.sample_rate, config.max_block_size) != NW_OK
        || nw_engine_simulate(engine) != NW_OK)
    {
        fprintf(stderr, "NoWave %s: %s\n", nw_version_string(), nw_last_error_message());
        nw_engine_destroy(engine);
        nw_scene_destroy(scene);
        nw_material_library_destroy(library);
        return 1;
    }
    nw_scene_diagnostic_count(scene, &diagnostics);
    printf("%zu triangles, %d diagnostics\n", counts.num_indices / 3, (int)diagnostics);
    nw_engine_destroy(engine);
    nw_scene_destroy(scene);
    nw_material_library_destroy(library);
    return 0;
}
```

Other material and scene functions are `nw_material_library_add_json`, `_to_json`,
`_load_directory`, `_save` and `nw_material_default_user_directory` for JSON and the user folder,
`nw_material_estimate_pbr` for the PBR estimate, and `nw_scene_load_json`, `nw_scene_to_json`,
`nw_scene_move_furniture`, `nw_scene_remove_furniture`, `nw_scene_add_furniture` for scene files
and manual changes. A scene needs a current build for the mesh, furniture and share queries and
for `nw_engine_set_scene()`; every change makes the build stale. The header
`capi/include/nowave/nowave.h` has the exact rules.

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
Linux. The tag (for example `v0.9.2`) must match the project version in `CMakeLists.txt`. The
workflow publishes a ZIP and an installer (`.exe`) for Windows and a TAR.GZ and a Debian package
(`.deb`) for Linux. Every package carries the licence texts of the bundled third-party libraries
in `THIRD_PARTY_LICENSES/`. The Linux packages are not yet verified on a Linux system.

## License

NoWave is licensed under the **GNU Affero General Public License v3.0** (AGPL-3.0), see
[`LICENSE`](LICENSE). The licence texts of the third-party libraries (ufbx, PFFFT, volk, glm,
tinyobjloader, nlohmann/json) and the notice for the pyroomacoustics data (MIT) behind the
built-in absorption values are shipped with the release packages; the texts kept in the repository are in
`packaging/licenses/`.

## About

NoWave is a product of [No Cheats](https://no-cheats.de).

**Development:** The project was developed with the support of **ChatGPT Luna 6**.
