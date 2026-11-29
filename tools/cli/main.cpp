// nowave-cli: renders audio files through the NoWave processor (phase-3 plan 3.5).
// Scaffold (P3-01): only --version works; render, batch, list-presets, list-devices and --help
// follow in P3-10. Every other call is a usage error (exit 1, plan 3.5).

#include <nowave/version.h>

#include <cstdio>
#include <cstring>

int main(int argc, char* argv[])
{
    if (argc == 2 && std::strcmp(argv[1], "--version") == 0)
    {
        std::printf("%s\n", NOWAVE_VERSION_STRING);
        return 0;
    }

    std::fprintf(stderr, "usage: nowave-cli --version\n");
    return 1;
}
