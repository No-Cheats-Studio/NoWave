# NoWave

[![CI](https://github.com/No-Cheats-Studio/NoWave/actions/workflows/ci.yml/badge.svg)](https://github.com/No-Cheats-Studio/NoWave/actions/workflows/ci.yml)
[![Build and publish release](https://github.com/No-Cheats-Studio/NoWave/actions/workflows/release.yml/badge.svg)](https://github.com/No-Cheats-Studio/NoWave/actions/workflows/release.yml)

NoWave is a room-acoustics effect for audio. You describe a room (geometry, surface
materials, sound sources, microphone positions); NoWave simulates how sound travels through it
with raytracing, builds a room impulse response from the result and convolves your audio with
it, without adding latency. It is a product of [No Cheats](https://no-cheats.de).

It comes in three forms from one code base:

- **Plugin**: VST3, Audio Unit (macOS) and a Standalone application (JUCE), plus the command-line
  renderer `nowave-cli`.
- **`NoWave::core`**: a C++20 library without any plugin framework (scene, simulation,
  synthesis, convolution, engine).
- **`NoWave::c` / `NoWave::c_shared`**: a C API (`nw_` prefix) over the engine, as a static and
  a shared library.

> **Status: version 1.0.0.** Built and tested on Windows. Linux and macOS build and pass the full
> test suite in CI (Linux under Xvfb with a software Vulkan driver, macOS including `auval`), but
> the Linux and macOS packages have not been tried on real systems yet; treat those two platforms
> as untested in practice. The optional sidechain
> inputs have not been tried in real DAWs either (see *Sidechains and hosts*). The C API makes no
> ABI or API promise before 2.0. Anything not listed under *Features* is not implemented; see
> *Known limitations* and [`roadmap.md`](roadmap.md).

## Features


- **Raytracing** of the room on a Vulkan GPU or on the CPU. NoWave has its own CPU raytracer
  that mirrors the compute shader, so it also runs on machines without a usable GPU. Vulkan is
  loaded at runtime (volk) and is optional: without a Vulkan driver the CPU is used.
- **Six octave bands** (125 Hz to 4 kHz) for the energy of the simulation. The impulse response
  is synthesised from the band energies with unbiased energy estimators.
- **Zero-latency convolution** (partitioned FFT with PFFFT) with a lock-free handover of new
  impulse responses. In the plugin, a switch to a new impulse response is a 200 ms crossfade,
  level-compensated, and every kernel set plays with its own receiver routing while it fades.
- **Reverb tail**: the raytracer gives the early part of the impulse response; the late reverb
  continues as a statistical decay with the Eyring decay rate of the room, per band. The maximum
  number of bounces therefore sets the traced part, not the length of the reverb.
- **Level-neutral output**: the impulse response is normalised per receiver.
- **Up to 8 sources and 8 receivers** in the core and the C API. The plugin has a main input
  (mono or stereo) and up to three optional stereo **sidechain inputs**, each a separate source
  group in the room (8 input channels in total), and a stereo output.
- **Impulse-response length** up to 10 s at 44.1 to 192 kHz, limited by a memory budget. The budget
  counts the sources that are actually in the room: with fewer emitters than configured source
  channels (for example `num_sources = 8` in the C API with 2 emitters) the impulse response can be
  longer than in 0.9.2, never shorter.
- **Rooms**: six built-in presets (Treated Studio, Concert Hall, Glass Atrium, Living Room,
  Underground Garage, Classroom), generated rooms and your own `.obj` or `.fbx` files (at most
  64 MiB per file, 4 MiB per `.mtl` file and 1 million triangles).
- **Textures in the 3D view**: 20 of the 24 built-in materials show a texture (1K colour maps from
  ambientCG, CC0, see *License*); the others (glass, linoleum, audience) get a flat colour. Textures
  only change the picture: the simulation uses the acoustic values of the materials.
- **Edit the furniture in the 3D view**: switch the furniture of a preset or scene room on or off,
  add pieces from the catalogue (*Add...*), move, turn and remove single pieces with the mouse,
  reset them to the generator's layout. The
  furniture, the sources and the receivers are drawn as 3D models. A hint line shows warnings
  about the room file (for example that its material file lies on a network share and was not loaded).
- **Room generator**: a regular polygon with 3 to 32 walls, material shares in percent per
  surface with placement rules, furniture, all reproducible from seeds. The presets are scenes
  of this generator.
- **Scenes**: a JSON format (`nowave-scene`) that stores the parameters of a room, never the
  geometry. In the plugin editor you open a scene (`.json`) like a room file: through the Open
  menu, *Browse* or drag and drop on the start screen; the state embeds it.
- **Materials**: 24 built-in acoustic materials in 18 classes with absorption and scattering per
  band, a JSON format (`nowave-material`), a user folder for your own materials and an estimate
  of the scattering from height or normal maps (PBR); the scattering of the 20 textured materials
  was estimated from the height maps of their textures.
- **Device choice**: automatic, a specific GPU or the CPU; a status line shows what ran.
- **Plugin**: 3D room view with optional ray display, ray density and bounce settings,
  per-channel EQ, input and output gain, dry/wet. The editor has its own look (No Cheats design
  system, light-on-dark, Space Grotesk and JetBrains Mono) and a free window size from 880 x 560
  up; the size is part of the plugin state.
- **Side panels** in the editor: a **Generator** panel (room name, seed, size, floor plan, patch
  size, material shares per surface, furniture style, density and seed, *Generate*, *Export
  JSON...*) and a **Material editor** (list of built-in, user and scene materials; create,
  duplicate, import, export, save and apply; built-in materials are read-only).
- **Standalone** with its own audio host, a routing matrix and level meters, see below.
- **`nowave-cli`**: renders audio files through a room without a window, see below.
- **Versioned plugin state** (format 1) that embeds generated rooms, your edits and the editor
  size, and still reads 0.9.2 states.
- **C API** with a C11 round-trip test.
- **Library SDK**: an installable CMake package (`find_package(NoWave)`) for Windows, Linux and
  macOS, see below.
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
| macOS (universal, arm64 and x86_64, target 11.0) | `cmake --preset macos-release` | `cmake --build --preset macos-release` |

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
| `NOWAVE_INSTALL` | Install rules and the CMake package of the SDK (`cmake --install`). On when NoWave is the top-level project, off as a subproject. |
| `NOWAVE_BUNDLE_MOLTENVK` | macOS only: downloads the pinned MoltenVK 1.4.2 (checked by SHA256) and ships `libMoltenVK.dylib` in the bundles, next to `nowave-cli` and in `lib/` of the SDK. Off by default. |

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
// NoWave C++ example: the "studio" room preset, one CPU simulation pass, the IR length.
// Linked against NoWave::core (installed SDK: examples/cpp, FetchContent: examples/fetchcontent).
#include <nowave/nowave.hpp>

#include <cstdio>
#include <exception>

int main()
{
    try
    {
        nowave::EngineConfig config;             // 1 source, 1 receiver, 48 kHz
        config.device = nowave::DeviceId::cpu(); // no GPU needed
        nowave::Engine engine(config);

        const auto preset = nowave::RoomPresets::fromKey("studio");
        if (!preset)
        {
            std::fprintf(stderr, "room preset 'studio' not found\n");
            return 1;
        }
        engine.setScene(nowave::RoomPresets::createMesh(*preset));

        // The plugin's default emitters: a vocal source and a cardioid microphone, 4 m apart.
        const nowave::EmitterLayout layout = nowave::makeEmitterLayout(nowave::EmitterTypeSetup {});
        if (!engine.setEmitters(layout.sources, layout.receivers))
        {
            std::fprintf(stderr, "invalid emitters\n");
            return 1;
        }

        nowave::SimulationSettings settings; // fewer rays than the default: a quick example
        settings.rays = 512;
        settings.bounces = 8;
        engine.setSettings(settings);

        const nowave::SimulationResult result = engine.simulate(); // on the calling thread
        if (result.status != nowave::SimulationStatus::Ready || !result.impulseResponses)
        {
            std::fprintf(stderr, "simulation failed: %s\n", result.error.c_str());
            return 1;
        }

        const nowave::ImpulseResponseSet& irs = *result.impulseResponses;
        std::printf("NoWave %s (C++): ir_length_samples=%d ir_seconds=%.3f\n", NOWAVE_VERSION_STRING,
                    irs.length, irs.durationSeconds());
        return irs.length > 0 ? 0 : 1;
    }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
```

For a live room call `engine.start()` instead of `simulate()`: a simulation thread watches the
scene, the emitters and the settings and swaps in new impulse responses while `process()` keeps
running.

### C

```c
/* NoWave C example: the "studio" room preset, one CPU simulation pass, the IR length.
 * Built twice (examples/c/CMakeLists.txt): against NoWave::c (static) and NoWave::c_shared. */
#include <nowave/nowave.h>

#include <stdio.h>

#ifndef NOWAVE_EXAMPLE_VARIANT
#define NOWAVE_EXAMPLE_VARIANT "C"
#endif

static int fail(const char* what, nw_result result)
{
    fprintf(stderr, "%s: %s (%s)\n", what, nw_result_string(result), nw_last_error_message());
    return 1;
}

int main(void)
{
    nw_engine_config config;
    nw_simulation_settings settings;
    nw_engine* engine = NULL;
    nw_result result;
    size_t length = 0;
    double seconds = 0.0;
    int exit_code = 0;

    /* The plugin's default emitters: a vocal source and a cardioid microphone, 4 m apart and
     * facing each other (positions in metres, directions need not be unit length). */
    const nw_emitter source = { { -2.0f, 1.5f, 0.0f }, { 1.0f, 0.0f, 0.0f }, NW_PATTERN_CARDIOID };
    const nw_emitter receiver = { { 2.0f, 1.5f, 0.0f }, { -1.0f, 0.0f, 0.0f }, NW_PATTERN_CARDIOID };

    nw_engine_config_init(&config); /* 1 source, 1 receiver, 48 kHz */
    config.device = "cpu";          /* no GPU needed */
    result = nw_engine_create(&config, &engine);
    if (result != NW_OK)
        return fail("nw_engine_create", result);

    nw_simulation_settings_init(&settings); /* fewer rays than the default: a quick example */
    settings.rays = 512;
    settings.bounces = 8;

    if ((result = nw_engine_load_room_preset(engine, "studio")) != NW_OK)
        exit_code = fail("nw_engine_load_room_preset", result);
    else if ((result = nw_engine_set_emitters(engine, &source, 1, &receiver, 1)) != NW_OK)
        exit_code = fail("nw_engine_set_emitters", result);
    else if ((result = nw_engine_set_settings(engine, &settings)) != NW_OK)
        exit_code = fail("nw_engine_set_settings", result);
    else if ((result = nw_engine_simulate(engine)) != NW_OK) /* on the calling thread */
        exit_code = fail("nw_engine_simulate", result);
    else if ((result = nw_engine_get_ir(engine, 0, 0, NULL, 0, &length)) != NW_OK)
        exit_code = fail("nw_engine_get_ir", result);
    else
    {
        nw_engine_get_tail_seconds(engine, &seconds);
        printf("NoWave %s (%s): ir_length_samples=%lu ir_seconds=%.3f\n", nw_version_string(),
               NOWAVE_EXAMPLE_VARIANT, (unsigned long)length, seconds);
        exit_code = length > 0 ? 0 : 1;
    }

    nw_engine_destroy(engine);
    return exit_code;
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

- **Room**: choose a preset, or drop or browse for a `.obj`, `.fbx` or scene `.json` file on the
  start screen (the Open menu does the same in the editor). The settings of a custom room are
  stored per room in the plugin state.
- **Side panels**: open the *Generator* or the *Material editor* from the rail of the side-panel
  dock; **Esc** or the close button closes the panel. *Generate* builds the room from the panel and
  makes it the current room; if you moved or removed furniture, you are asked before it is
  regenerated. In the Material editor, *Apply* uses the edited material in the
  current scene and *Save* writes it to your user folder (see *Materials*).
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
- **Furniture** (bar at the top of the 3D view): *Furniture* shows the furniture of a room preset
  or scene or leaves the room empty (this also changes the sound). *Edit* switches to edit mode:
  click a piece to select it, drag it over the floor to move it, **R** turns it by 15 degrees,
  **Del** (or Backspace) removes it, **Esc** or a click on empty space clears the selection.
  *Reset* puts every moved or removed piece back. For a room from an `.obj` or `.fbx` file the three
  controls are off (hover them for the reason). Edits are part of the plugin state.
- **Hint line**: a yellow line below that bar appears when the room file had problems that did not
  stop it from loading (for example its material file lies on a network share and was not used);
  the tooltip lists all hints.
- **Sources and receivers** are drawn as models of their type (person, box, PA top, microphone, dummy
  head, microphone pair) in the colour of their source group; a thin line shows the direction.

Without a room, or until the first impulse response is ready, the dry signal passes. Until then
the plugin reports the longest possible tail (10 s) to the host, so hosts that ask only once do
not cut the reverb.

## Sidechains and hosts

The plugin has a main input and three optional stereo sidechain inputs. Each enabled sidechain
(`sc1_enabled` to `sc3_enabled`, off by default) is a source group of its own with its own pose
in the room, so the main signal and up to three more signals sound in the same room. A sidechain
the host does not enable stays silent.

> **Not tested in real hosts yet.** The bus layouts are tested in-process, and `auval` runs in CI
> on macOS. The optional sidechains have not been tried in real DAWs, so expect to check them
> yourself:
>
> - **Logic Pro (Audio Unit):** Logic offers only one sidechain input to an Audio Unit, so only
>   sidechain 1 can be reached there.
> - **Reaper:** the sidechain channels are channels 3 to 8 of the track; give the track enough
>   channels and route the sources to them.
> - **Cubase and others:** enable the sidechain input of the plugin in the host first; without
>   that the host gives the plugin no signal on that bus.

## Standalone

The Standalone application has its own audio host (not the generic JUCE wrapper) with a menu
bar:

- **Audio**: audio settings, a **routing matrix** (also in the dock) from the device inputs to the plugin's 8 input
  channels (main input and sidechains) and from the plugin to the device outputs, and **level
  meters** at the device inputs, the 8 source channels and the outputs.
- **File**: render an audio file or a batch of files through the current room, save and load
  state files, reset to the default state.
- **Inputs are muted at start** (menu item *Mute Audio Input*, on by default) so that a
  microphone and speakers cannot feed back. Switch it off to hear the live input.
- **ASIO is not supported.** NoWave does not include the ASIO SDK.
- `NoWave --smoke` starts the host without a window or a device and exits (used by the tests).

The editor is the same as in the plugin, with a banner above it while the inputs are muted
(**Unmute** switches them on) and the routing matrix and meters in the side-panel dock. The window
can be resized from 880 x 560 up to 3840 x 2160, and the start size fits your display.

## Command line: `nowave-cli`

`nowave-cli` renders files through a room without a window. It is part of the Windows, Linux and
macOS packages.

```
nowave-cli render --in <main.wav|aiff> [--sc1 <file>] [--sc2 <file>] [--sc3 <file>] --out <file>
                  [--state <file> | --preset <key> | --scene <scene.json>]
                  [--device auto|cpu|gpu:<uuid>]
                  [--tail auto|<seconds>] [--format wav24|wav32f|aiff24]
                  [--timeout <seconds>] [--overwrite]
nowave-cli batch  --in <file>... --out-dir <folder> [same options without --out and --sc1..3]
nowave-cli list-presets | list-devices | --version | --help
```

- Reads and writes WAV and AIFF only. Without `--state`, `--preset` and `--scene` the preset
  `studio` is used; the three exclude each other.
- A `--sc<n>` file switches sidechain *n* on.
- `--device` overrides the device stored in a state file (unless that says `auto`).
- Exit codes: **0** ok, **1** usage error, **2** file or format error, **3** simulation error or
  timeout, **4** cancelled (Ctrl+C).
- Without a usable GPU, and without a display on Linux, it renders on the CPU.

## Library SDK

The release has an SDK package per system (Windows: Release and Debug in one folder; Linux and
macOS: Release, macOS universal) with the headers, the libraries, a CMake package, the examples
and the licence texts. Use it with `find_package`:

```cmake
find_package(NoWave CONFIG REQUIRED)        # -DCMAKE_PREFIX_PATH=<SDK folder>
add_executable(app main.cpp)
target_link_libraries(app PRIVATE NoWave::core)   # or NoWave::c / NoWave::c_shared
```

On Windows the Debug libraries carry a `d` postfix (`nowave_c_sharedd.dll`); CMake picks the
configuration of your project. The ready-made SDK needs no Vulkan SDK. Building NoWave from
source through `FetchContent` (see *Use the library*) **does**: it needs the Vulkan SDK (headers
and `glslc`). The programs in `examples/` build against the SDK (`cpp`, `c`) or as a
`FetchContent` subproject (`fetchcontent`); each prints the length of a simulated impulse response.

On macOS, `NoWave::c_shared` finds `libMoltenVK.dylib` next to `libnowave_c_shared.dylib` in
`<SDK>/lib`. If you link `NoWave::core` or `NoWave::c` statically, copy `libMoltenVK.dylib` from
`<SDK>/lib` next to your program or into `Contents/Frameworks` of your app bundle: NoWave looks for
it relative to the binary it is linked into, and without it (or a Vulkan loader on the system or
from Homebrew) it runs on the CPU.

## Platform notes

- **GPU on macOS 12 and newer, CPU below.** On macOS, Vulkan runs on Metal through MoltenVK
  (1.4.2), which needs macOS 12. NoWave itself targets macOS 11 and uses the CPU raytracer there,
  and whenever no Vulkan driver can be loaded. The plugin, Standalone and CLI packages bring
  MoltenVK with them, and so does the macOS SDK (`libMoltenVK.dylib`, universal). A library you
  build yourself needs a Vulkan loader or MoltenVK it can find (for example from Homebrew),
  otherwise it runs on the CPU: the same simulation, only slower.
- **macOS installation.** The macOS packages are not notarised and carry only an ad-hoc
  signature. After unpacking, remove the quarantine flag; `INSTALL-macOS.txt` in the package has
  the command and the folders.
- **RAM per instance.** The convolution needs about **10 MB at 48 kHz** and **34 MB at
  192 kHz** for a 10 s impulse response with the main input only, plus about **8 MB (48 kHz) or
  31 MB (192 kHz)** for each active sidechain (measured with `Convolver::prepare` and in the
  plugin, MB = 10^6 bytes). The plugin sizes the convolution by the buses the host enables: a
  sidechain counts once its bus has channels, so with all three count about **35 MB at 48 kHz
  and 126 MB at 192 kHz** per instance. Impulse responses and kernels come on top; their size
  depends on the room and is limited by the memory budget.
- **State.** The plugin state has a version (`stateFormat`, now 1) and embeds generated rooms.
  It reads states of NoWave 0.9.2 and later, always saves format 1 and loads a state of a newer
  format as far as it understands it, with a warning in the log. Older versions may not read a
  state you saved with 1.0.0.
- **RAM for large room files.** Opening a room file near the limit of 1 million triangles needs
  about **1.4 GiB** of RAM at the peak (measured: about 1400 MiB for the process, plus about 420 MiB of
  video memory, 5.7 to 6.9 ms per frame in the 3D view).
- **Fonts and textures.** The editor embeds Space Grotesk and JetBrains Mono (SIL Open Font
  License 1.1) and 20 colour maps from ambientCG (CC0 1.0), see *License*. `nowave-cli` carries
  neither.
- **Platforms.** Built and tested on Windows. Linux and macOS builds come from CI, where all tests
  pass; the OpenGL view (textures, furniture models) and the POSIX code paths have not been tried
  on real Linux or macOS machines yet.

## Known limitations

- **Linux and macOS are untested in practice.** CI builds and tests both, but the packages have
  not run on real systems yet, and nobody has tried the plugin in a real DAW. The sidechain inputs and the Standalone's
  live audio I/O are untested on real hardware, as is a window move between monitors with
  different DPI.
- **A single late echo at high bounce counts.** With a high number of bounces (for example 16 in
  the concert hall) a specular path can show up as one echo late in the tail (about 470 ms
  there). Lower *Max bounces* or add rays if you hear it. A fix is planned after 1.0.
- **Level while a source moves.** The next impulse response of a moving source takes effect after
  the crossfade (200 ms in the plugin); a shorter fade per kernel set is planned after 1.0.
- **Large room files.** See *RAM for large room files*; reducing the load peak is planned.
- **Materials.** There is no delete button and no *open folder* button for your own materials
  yet, and importing a material from a height or normal map (PBR) is available in the library and
  the C API but not in the editor. The scattering of textiles is an estimate.
- **Open room files have a much shorter reverb.** The late reverb continues only for a closed,
  consistently wound room surface; a room file with a gap or a flipped wall ends with the traced
  reflections and sounds clearly shorter. The plugin shows a hint under the toolbar for such a
  room.
- **Ear signals are decorrelated per band.** The signals of the receivers of one source (for
  example the two ears) are made uncorrelated in each band; the coherence of a diffuse field in
  the low bands is not modelled yet and follows after 1.0.
- **ASIO** is not supported in the Standalone.
- **Not implemented:** a limiter on the output, and any promise for the C API before 2.0.

## Security notes

A plugin state or a preset from someone else can name a room file (`.obj`, `.fbx`) and its
material and texture files. NoWave opens such files only from **local drives, by absolute
path**. Network paths (`\\server\...`, `//`), `\\?\` and `\\.\` paths, device names (`CON`,
`NUL`, ...), alternate data streams and links that point outside are rejected, so opening a
foreign preset does not start a network connection. A rejected material file leaves the default
material; the hint line of the 3D view says so for the material file of a room file. Room files
are limited to 64 MiB (`.obj`, `.fbx`), 4 MiB (`.mtl`) and 1 million triangles, on every way a
room is loaded; a larger file is rejected with a short message. State files are checked for size
and structure before they are parsed.

## Releases

*Actions, Build and publish release, Run workflow* builds for Windows, Linux and macOS. The tag
(for example `v1.0.0`, also `v1.0.0-rc1`) must match the project version in `CMakeLists.txt`.
The workflow publishes:

- Windows: a ZIP, an installer (`.exe`) and an SDK ZIP.
- Linux: a TAR.GZ, a Debian package (`.deb`) and an SDK TAR.GZ.
- macOS: a ZIP (VST3, Audio Unit, Standalone, CLI, `INSTALL-macOS.txt`) and an SDK TAR.GZ.

Every package carries `LICENSE.txt`, `THIRD_PARTY.txt` and the licence texts of the bundled
third-party libraries (`THIRD_PARTY_LICENSES/`). The tests of the CLI and the packaging check run
before packing. The release run for 1.0.0 has not happened yet, and the Linux and macOS
packages have not been tried on real systems.

## License

NoWave is licensed under the **GNU Affero General Public License v3.0** (AGPL-3.0), see
[`LICENSE`](LICENSE). Every component NoWave contains or ships, with its version, licence and the
packages it is used in, is listed in [`packaging/THIRD_PARTY.txt`](packaging/THIRD_PARTY.txt): JUCE
(AGPL-3.0) with the libraries bundled in it (VST3 SDK, AudioUnitSDK, zlib, libpng, libjpeg, HarfBuzz,
SheenBidi, GLEW with Mesa and Khronos notices), MoltenVK with the components inside it (cereal,
SPIRV-Cross, SPIRV-Tools, SPIRV-Headers), Vulkan-Headers, volk, PFFFT, glm, tinyobjloader, ufbx,
nlohmann/json and the notice for the pyroomacoustics data (MIT) behind the built-in absorption
values. The editor embeds two font families under the **SIL Open Font License 1.1**, **Space
Grotesk** (Medium, Bold) and **JetBrains Mono** (Regular, Medium), unmodified; their licence texts
are `packaging/licenses/SpaceGrotesk-OFL.txt` and `packaging/licenses/JetBrainsMono-OFL.txt`. The 20 textures in the 3D view are colour maps from [ambientCG](https://ambientcg.com)
under **CC0 1.0** (public domain dedication, no attribution required; the legal code is
`packaging/licenses/CC0-1.0.txt`, the list and the download pins are in
`resources/textures/manifest.json`). The 3D models of furniture, sources and receivers are
generated by NoWave's own code. Every release package carries `THIRD_PARTY.txt` and all licence texts; the texts kept in the
repository are in `packaging/licenses/`.

## About

NoWave is a product of [No Cheats](https://no-cheats.de). Maintainer contact:
contact@no-cheats.de.
