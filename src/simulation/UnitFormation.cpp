#include "simulation/UnitFormation.hpp"

#include "gameplay/DefinitionRegistry.hpp"
#include "simulation/UnitMovement.hpp"
#include "simulation/CombatRules.hpp"
#include "terrain/Terrain.hpp"
#include "world/Collision.hpp"
#include "world/MapArea.hpp"
#include "world/World.hpp"

#include <algorithm>
#include <cmath>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <numbers>

namespace strategy {
std::vector<FormationSlot> planUnitFormation(const World& world,
                                             const Terrain& terrain,
                                             const DefinitionRegistry& definitions,
                                             unsigned chunks,
                                             PlayerId owner,
                                             std::vector<EntityId> ids,
                                             glm::vec2 start,
                                             glm::vec2 end,
                                             FormationStyle style, bool attackMove) {
    if (ids.empty() || ids.size() > maximumFormationUnits ||
        static_cast<unsigned>(style) > static_cast<unsigned>(FormationStyle::spread) ||
        !std::isfinite(start.x) || !std::isfinite(start.y) || !std::isfinite(end.x) ||
        !std::isfinite(end.y))
        return {};
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    std::erase_if(ids, [&](EntityId id) {
        const auto* unit = world.findEntity(id);
        return !unit || !canReceiveTacticalOrder(definitions, *unit, owner,
            attackMove ? TacticalOrderKind::attackMove : TacticalOrderKind::move);
    });
    if (ids.empty())
        return {};
    const MapArea map{chunks};
    if (!map.contains(start) || !map.contains(end))
        return {};
    const auto delta = end - start;
    const float width = glm::length(delta);
    if (width < .1F)
        return {};
    const auto tangent = delta / width;
    const glm::vec2 forward{tangent.y, -tangent.x};
    const auto center = (start + end) * .5F;
    const float facing = glm::degrees(std::atan2(forward.x, forward.y));
    float largest = .5F;
    for (auto id : ids) {
        const auto* unit = world.findEntity(id);
        largest =
            std::max(largest, unit->flight ? .5F : collisionRadius(definitions, unit->archetype));
    }
    // Leave passing lanes: early arrivals must not seal the slots behind them.
    const float spacing = largest * (style == FormationStyle::spread ? 6.F : 4.F) +
                          (style == FormationStyle::line ? .6F : 1.2F);
    const unsigned columns =
        std::min(static_cast<unsigned>(ids.size()),
                 std::max(1U,
                          static_cast<unsigned>(
                              std::min(width / spacing, static_cast<float>(ids.size() - 1))) +
                              1));
    const float lateralSpacing = columns > 1 ? width / (columns - 1) : 0;
    auto members = ids;
    // Closest rank goes in front; sorting each rank laterally prevents crossing within it.
    std::stable_sort(members.begin(), members.end(), [&](EntityId a, EntityId b) {
        const auto& pa = world.findEntity(a)->transform.position;
        const auto& pb = world.findEntity(b)->transform.position;
        const float da = glm::dot(glm::vec2{pa.x, pa.z}, forward),
                    db = glm::dot(glm::vec2{pb.x, pb.z}, forward);
        return da == db ? a < b : da > db;
    });
    const float depth = static_cast<float>((ids.size() - 1) / columns) * spacing;
    const auto back = center - forward * depth;
    const auto side = tangent * width * .5F;
    const auto low = glm::min(glm::min(start, end), glm::min(back - side, back + side)) -
                     glm::vec2{spacing + largest};
    const auto high = glm::max(glm::max(start, end), glm::max(back - side, back + side)) +
                      glm::vec2{spacing + largest};
    std::vector<SpatialShape> obstacles;
    for (const auto& other : world.entities()) {
        if (std::binary_search(ids.begin(), ids.end(), other.id) || other.flight ||
            (other.kind == EntityKind::resource && other.resource && other.resource.remaining <= 0))
            continue;
        const auto* type = definitions.archetype(other.archetype);
        if (!type || type->collisionRadius <= 0)
            continue;
        const auto shape = spatialShape(definitions, other);
        const auto extent = axisAlignedHalfExtents(shape);
        if (shape.center.x + extent.x >= low.x && shape.center.x - extent.x <= high.x &&
            shape.center.y + extent.y >= low.y && shape.center.y - extent.y <= high.y)
            obstacles.push_back(shape);
    }
    std::vector<FormationSlot> result;
    for (std::size_t rowStart = 0; rowStart < members.size(); rowStart += columns) {
        const auto rowEnd = std::min(members.size(), rowStart + columns);
        std::sort(
            members.begin() + rowStart, members.begin() + rowEnd, [&](EntityId a, EntityId b) {
                const auto& pa = world.findEntity(a)->transform.position;
                const auto& pb = world.findEntity(b)->transform.position;
                const float da = glm::dot(glm::vec2{pa.x, pa.z}, tangent),
                            db = glm::dot(glm::vec2{pb.x, pb.z}, tangent);
                return da == db ? a < b : da < db;
            });
        for (auto i = rowStart; i < rowEnd; ++i) {
            const auto& unit = *world.findEntity(members[i]);
            const float radius = unit.flight ? 0.F : collisionRadius(definitions, unit.archetype);
            const auto profile = navigationProfile(definitions, unit);
            const auto nominal = center +
                                 tangent *
                                     (static_cast<float>(i - rowStart) -
                                      static_cast<float>(rowEnd - rowStart - 1) * .5F) *
                                     lateralSpacing -
                                 forward * static_cast<float>(rowStart / columns) * spacing;
            const auto available = [&](glm::vec2 point) {
                if (!map.contains(point, radius + definitions.matchRules().terrainEdgeMargin) ||
                    !terrain.permitsMovementSegment(point, point, radius, profile.domains))
                    return false;
                for (const auto& slot : result)
                    if (slot.valid &&
                        glm::length(point - glm::vec2{slot.position.x, slot.position.z}) <
                            std::max(.5F, radius) + std::max(.5F, slot.radius) + .6F)
                        return false;
                if (profile.ignoresEntityObstacles)
                    return true;
                for (const auto& shape : obstacles)
                    if (overlaps(SpatialShape{FootprintShape::circle, point, radius}, shape))
                        return false;
                return true;
            };
            auto point = nominal;
            bool valid = available(point), adjusted = false;
            for (int ring = 1; !valid && ring <= 2; ++ring)
                for (int sample = 0; sample < 12 && !valid; ++sample) {
                    const float angle = sample * std::numbers::pi_v<float> / 6;
                    const auto candidate = nominal + glm::vec2{std::cos(angle), std::sin(angle)} *
                                                         spacing * .5F * static_cast<float>(ring);
                    if (available(candidate)) {
                        point = candidate;
                        valid = true;
                        adjusted = true;
                    }
                }
            result.push_back({unit.id, {point.x, 0, point.y}, facing, radius, valid, adjusted});
        }
    }
    return result;
}
} // namespace strategy
