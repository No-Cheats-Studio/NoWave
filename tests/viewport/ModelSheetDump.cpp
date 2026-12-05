// Hidden helper test of the model contact sheet (phase-4 P4-06b): writes every catalogue model as
// text so tests/viewport/model_sheet.py can rasterise it without GL. Not a check: it runs only on
// request ("[.modelsheet]") and only if NOWAVE_MODEL_DUMP names the output file.
//
// Format, one record per model: "M <key> <kind> <triangles>", then one line per vertex:
// "x y z nx ny nz r g b a". kind "hull": furniture in the normalised hull (the script scales it
// to the catalogue size). kind "world": an emitter placed at a typical pose (point 1.5 m above a
// floor at y = 0, yaw 0, the front looks along -z), already in metres.

#include "viewport/EmitterModels.h"
#include "viewport/ModelCatalog.h"

#include <nowave/generator/FurnitureCatalog.h>

#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>

#include <cstdlib>
#include <fstream>
#include <set>
#include <string>

namespace
{
using namespace nowave;
using namespace nowave::viewport;

void write(std::ofstream& out, const std::string& key, const char* kind, const std::vector<DrawVertex>& vertices,
           const glm::mat4& transform)
{
    out << "M " << key << ' ' << kind << ' ' << vertices.size() / 3 << '\n';
    for (const DrawVertex& v : vertices)
    {
        const glm::vec3 p = glm::vec3(transform * glm::vec4(v.position, 1.0f));
        const glm::vec3 n = glm::normalize(glm::vec3(glm::transpose(glm::inverse(transform)) * glm::vec4(v.normal, 0.0f)));
        out << p.x << ' ' << p.y << ' ' << p.z << ' ' << n.x << ' ' << n.y << ' ' << n.z << ' ' << v.tint.r << ' '
            << v.tint.g << ' ' << v.tint.b << ' ' << v.tint.a << '\n';
    }
}

std::string environmentValue(const char* name)
{
#if defined(_MSC_VER)
    char* value = nullptr;
    std::size_t size = 0;
    std::string result;
    if (_dupenv_s(&value, &size, name) == 0 && value != nullptr)
        result = value;
    std::free(value);
    return result;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? value : "";
#endif
}
} // namespace

TEST_CASE("Model contact sheet dump", "[viewport][.modelsheet]")
{
    const std::string path = environmentValue("NOWAVE_MODEL_DUMP");
    if (path.empty())
    {
        SKIP("NOWAVE_MODEL_DUMP is not set");
    }
    std::ofstream out(path, std::ios::trunc);
    REQUIRE(out.good());
    out.precision(6);
    for (const std::string_view key : furnitureItemKeys())
    {
        const ModelMesh* mesh = furnitureModel(key);
        REQUIRE(mesh != nullptr);
        write(out, std::string(key), "hull", mesh->vertices, glm::mat4(1.0f));
    }
    std::set<std::string> written; // the PA setups repeat their top and their pair
    for (const auto& [output, input] : { std::pair { OutputType::Vocal, InputType::Microphone },
                                         std::pair { OutputType::SpeakerBox, InputType::Ears },
                                         std::pair { OutputType::PA, InputType::PA } })
    {
        MultiSourceSetup s;
        s.receiverAndMain.outputType = output;
        s.receiverAndMain.inputType = input;
        s.receiverAndMain.source = { { 0.0f, 1.5f, 0.0f }, 0.0f, 0.0f };
        s.receiverAndMain.receiver = { { 0.0f, 1.5f, 0.0f }, 0.0f, 0.0f };
        s.receiverAndMain.paSources[0] = { { 0.0f, 1.5f, 0.0f }, 0.0f, 0.0f };
        s.receiverAndMain.paSources[1] = { { 0.0f, 1.5f, 0.0f }, 0.0f, 0.0f };
        s.receiverAndMain.paReceivers[0] = { { 0.0f, 1.5f, 0.0f }, 0.0f, 0.0f };
        s.receiverAndMain.paReceivers[1] = { { 0.0f, 1.5f, 0.0f }, 0.0f, 0.0f };
        for (const Placement& p : emitterPlacements(s, 0.0f))
        {
            const ModelMesh* mesh = modelForKey(p.model);
            REQUIRE(mesh != nullptr);
            if (written.insert(p.model).second)
                write(out, p.model, "world", mesh->vertices, p.transform);
        }
    }
}
