#pragma once
#include "world/Entity.hpp"

#include <optional>
#include <vector>

namespace strategy {
class World;
class DefinitionRegistry;
enum class OrderMarkerKind { move, attack, attackMove, rally, hold };
struct OrderMarker {
    EntityId unit{};
    OrderMarkerKind kind{OrderMarkerKind::move};
    glm::vec2 position{};
    float radius{1};
    std::optional<float> facing;
    unsigned queueIndex{};
    std::optional<glm::vec2> from;
};
// Presentation only: never resolves routes or reads a hidden target's position.
std::vector<OrderMarker> buildOrderOverlay(const World&,
                                           const DefinitionRegistry&,
                                           const Player&,
                                           EntityId selected,
                                           const std::vector<EntityId>& selection);
} // namespace strategy
