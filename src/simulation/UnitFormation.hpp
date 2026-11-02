#pragma once
#include "world/Entity.hpp"

#include <cstddef>
#include <vector>

namespace strategy {
class World;
class Terrain;
class DefinitionRegistry;
enum class FormationStyle : std::uint8_t { loose, line, spread };
inline constexpr std::size_t maximumFormationUnits = 256;
struct FormationSlot {
    EntityId entity{};
    glm::vec3 position{};
    float facingDegrees{};
    float radius{};
    bool valid{};
    bool adjusted{};
};
// Pure, bounded local planning shared by cursor preview and authoritative command application.
// It never runs navigation or modifies the world. Inputs and assignments are ID-stable.
[[nodiscard]] std::vector<FormationSlot> planUnitFormation(const World&,
                                                           const Terrain&,
                                                           const DefinitionRegistry&,
                                                           unsigned chunks,
                                                           PlayerId owner,
                                                           std::vector<EntityId> units,
                                                           glm::vec2 start,
                                                           glm::vec2 end,
                                                           FormationStyle,
                                                           bool attackMove = false);
} // namespace strategy
