#include "viewport/RoomDrawData.h"

namespace nowave::viewport
{
DrawBatch buildRoomDrawData(const RoomMesh& mesh, std::span<const FurnitureInstance> hidden,
                            TextureAssignment& textures)
{
    // Stub (P4-01): P4-04 converts the mesh.
    static_cast<void>(mesh);
    static_cast<void>(hidden);
    static_cast<void>(textures);
    return {};
}
} // namespace nowave::viewport
