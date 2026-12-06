// Viewport memory and load time with 1 000 000 triangles (phase-5 plan P5-06, review R5-N3).
// Hidden case [.gl-bench] (GPU rule of the plan, command 8.5):
//   nowave_tests_plugin "[.gl-bench]" --reporter compact
// An OBJ grid of exactly 1 000 000 triangles (about 28 MiB) is loaded through the editor's room loader,
// handed to the processor, shown in the GL viewport and drawn for 60 frames. It reports the load
// time, the peak working set of the process and the VRAM delta (nvidia-smi before and after, the
// viewport's GL context stays open). Measuring only: the plan's estimate is 600 MB RAM / 310 MB VRAM,
// above 1 GiB RAM or 512 MiB VRAM is a product finding.

#include "MessagePump.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "PluginTestSupport.h"
#include "ui/Palette.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>

#if defined(_WIN32)
 #include <windows.h>
 #include <psapi.h>
#endif

namespace
{
using namespace std::chrono_literals;

constexpr int kQuadsX = 1000;
constexpr int kQuadsZ = 500; // 2 x 1000 x 500 = 1 000 000 triangles

std::filesystem::path writeGridObj()
{
    const auto path = std::filesystem::temp_directory_path() / "nowave_p506_grid_1m.obj";
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "# 1 000 000 triangle grid (P5-06)\n";
    char line[96];
    for (int z = 0; z <= kQuadsZ; ++z)
        for (int x = 0; x <= kQuadsX; ++x)
        {
            const int n = std::snprintf(line, sizeof line, "v %.3f %.3f %.3f\n", 0.01 * x,
                                        0.05 * ((x * 7 + z * 13) % 11) * 0.1, 0.01 * z);
            out.write(line, n);
        }
    const int stride = kQuadsX + 1;
    for (int z = 0; z < kQuadsZ; ++z)
        for (int x = 0; x < kQuadsX; ++x)
        {
            const int a = z * stride + x + 1, b = a + 1, c = a + stride, d = c + 1;
            const int n = std::snprintf(line, sizeof line, "f %d %d %d\nf %d %d %d\n", a, c, b, b, c, d);
            out.write(line, n);
        }
    return path;
}

std::optional<double> vramUsedMiB()
{
    const auto tmp = std::filesystem::temp_directory_path() / "nowave_p506_vram.txt";
    const std::string command = "nvidia-smi --query-gpu=memory.used --format=csv,noheader,nounits > \"" + tmp.string() + "\" 2>nul";
    if (std::system(command.c_str()) != 0)
        return std::nullopt;
    std::ifstream in(tmp);
    double value = 0.0;
    if (!(in >> value))
        return std::nullopt;
    return value;
}

double peakWorkingSetMiB()
{
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counters {};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters))
        return static_cast<double>(counters.PeakWorkingSetSize) / (1024.0 * 1024.0);
#endif
    return -1.0;
}

#if NOWAVE_PLUGIN_TEST_CAN_PUMP
bool captureFrame(nowave::Viewport3DComponent& viewport)
{
    auto done = std::make_shared<bool>(false);
    viewport.requestCapture(8, 8, [done](juce::Image) { *done = true; });
    return nowave::plugintest::pumpMessagesUntil([done] { return *done; }, 20000ms);
}
#endif
} // namespace

TEST_CASE("Viewport GL: a room of 1 000 000 triangles, load time, peak RAM and VRAM delta (hidden benchmark, R5-N3)",
          "[.gl-bench]")
{
#if ! NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no message pump for tests on this system");
#else
    const auto path = writeGridObj();
    const double fileMiB = static_cast<double>(std::filesystem::file_size(path)) / (1024.0 * 1024.0);
    CHECK(fileMiB <= 64.0);

    const auto vramBefore = vramUsedMiB();
    const double peakBefore = peakWorkingSetMiB();

    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());
    nowave::plugintest::setParameter(processor, nowave::ParamIDs::soundView, static_cast<float>(nowave::SoundViewMode::Off));
    nowave::plugintest::setParameter(processor, nowave::ParamIDs::showRayPaths, 0.0f);

    const auto t0 = std::chrono::steady_clock::now();
    const auto loaded = NoWaveAudioProcessorEditor::loadRoomFile(juce::File(juce::String(path.generic_u8string().c_str())));
    const double loadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    REQUIRE(loaded.success);
    REQUIRE(loaded.mesh != nullptr);
    const std::size_t triangles = loaded.mesh->triangles.size();
    processor.setRoomMesh(loaded.mesh, "file", "grid-1m", loaded.warnings);

    {
        auto editor = std::make_unique<NoWaveAudioProcessorEditor>(processor);
        editor->setSize(1280, 800);
        juce::DocumentWindow window("NoWave GL bench", juce::Colour(nowave::token::bg), 0);
        window.setContentNonOwned(editor.get(), true);
        window.setTopLeftPosition(-10000, -10000);
        window.setVisible(true);

        auto& viewport = editor->getViewport3D();
        const auto t1 = std::chrono::steady_clock::now();
        const bool first = captureFrame(viewport);
        const double firstFrameMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
        if (!first)
        {
            window.clearContentComponent();
            std::filesystem::remove(path);
            SKIP("no OpenGL frame within 20 s in a window outside the screen (plan 3.6 K1)");
        }
        const auto t2 = std::chrono::steady_clock::now();
        for (int i = 0; i < 60; ++i)
            REQUIRE(captureFrame(viewport));
        const double frameMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t2).count() / 60.0;
        const auto vramAfter = vramUsedMiB(); // context still open
        const double peakAfter = peakWorkingSetMiB();

        std::printf("N3: %zu triangles, OBJ %.1f MiB, load %.0f ms, first frame %.0f ms, %.1f ms per frame (capture interval)\n",
                    triangles, fileMiB, loadMs, firstFrameMs, frameMs);
        std::printf("N3: peak working set %.0f MiB (before %.0f MiB), VRAM delta %s\n", peakAfter, peakBefore,
                    (vramBefore && vramAfter) ? (std::to_string(std::lround(*vramAfter - *vramBefore)) + " MiB").c_str() : "n/a");
        CHECK(triangles == 1'000'000u);
        // Regression guard, not the plan limit: measured 1401 MiB since 3a00f89 (edge pass in RoomDrawData); accepted
        // as a documented limit (ENTSCHEIDUNGEN "Abschlusslauf-Befunde" B1/A). A leaner edge pass is planned after 1.0.
        CHECK(peakAfter <= 1450.0);
        if (vramBefore && vramAfter)
            CHECK(*vramAfter - *vramBefore <= 512.0);
        window.clearContentComponent();
    }
    std::filesystem::remove(path);
#endif
}
