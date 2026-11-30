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
