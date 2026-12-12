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
                                             glm::vec2 center,
                                             float facingDegrees,
                                             FormationSpacing spacingMode,
                                             FormationLayout layout,
                                             bool attackMove) {
    if (ids.empty() || ids.size() > maximumFormationUnits ||
        static_cast<unsigned>(spacingMode) > static_cast<unsigned>(FormationSpacing::wide) ||
        static_cast<unsigned>(layout) > static_cast<unsigned>(FormationLayout::v) ||
        !std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(facingDegrees) ||
        std::abs(facingDegrees) > 360.F)
        return {};
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    std::erase_if(ids, [&](EntityId id) {
        const auto* unit = world.findEntity(id);
        return !unit || !canReceiveTacticalOrder(definitions, *unit, owner,
            attackMove ? TacticalOrderKind::attackMove : TacticalOrderKind::move);
    });
    if (ids.empty()) return {};

    const MapArea map{chunks};
    if (!map.contains(center)) return {};
    // The drag angle sets facing. Layout and spacing determine the footprint dimensions.
    const float radians = glm::radians(facingDegrees);
    const glm::vec2 forward{std::sin(radians), std::cos(radians)};
    const glm::vec2 tangent{-forward.y, forward.x};
    const float facing = facingDegrees;

    float largest = .5F;
    for (const auto id : ids) {
        const auto* unit = world.findEntity(id);
        largest = std::max(largest, unit->flight ? .5F : collisionRadius(definitions, unit->archetype));
    }
    const float spacing = spacingMode == FormationSpacing::tight ? largest * 4.F + .6F
                        : spacingMode == FormationSpacing::wide ? largest * 6.F + 1.2F
                                                                 : largest * 4.F + 1.2F;

    struct LocalSlot { float lateral; float forward; };
    std::vector<LocalSlot> localSlots;
    localSlots.reserve(ids.size());
    if (layout == FormationLayout::line) {
        for (std::size_t i = 0; i < ids.size(); ++i)
            localSlots.push_back({(static_cast<float>(i) - (static_cast<float>(ids.size()) - 1.F) * .5F) * spacing, 0.F});
    } else if (layout == FormationLayout::box) {
        const auto columns = static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<float>(ids.size()))));
        const auto rows = (ids.size() + columns - 1) / columns;
        for (std::size_t row = 0; row < rows; ++row) {
            const auto count = std::min(columns, ids.size() - row * columns);
            for (std::size_t column = 0; column < count; ++column)
                localSlots.push_back({(static_cast<float>(column) - (static_cast<float>(count) - 1.F) * .5F) * spacing,
                                      ((static_cast<float>(rows) - 1.F) * .5F - static_cast<float>(row)) * spacing});
        }
    } else {
        const bool odd = ids.size() % 2 != 0;
        if (odd) localSlots.push_back({0.F, 0.F});
        const auto pairs = ids.size() / 2;
        for (std::size_t pair = 0; pair < pairs; ++pair) {
            const float row = static_cast<float>(pair);
            const float lateral = (row + (odd ? 1.F : .5F)) * spacing;
            const float depth = -(row + (odd ? 1.F : 0.F)) * spacing;
            localSlots.push_back({-lateral, depth});
            localSlots.push_back({lateral, depth});
        }
        float meanForward = 0.F;
        for (const auto& slot : localSlots) meanForward += slot.forward;
        meanForward /= static_cast<float>(localSlots.size());
        for (auto& slot : localSlots) slot.forward -= meanForward;
    }

    auto members = ids;
    const auto forwardProjection = [&](EntityId id) {
        const auto& position = world.findEntity(id)->transform.position;
        return glm::dot(glm::vec2{position.x, position.z}, forward);
    };
    const auto lateralProjection = [&](EntityId id) {
        const auto& position = world.findEntity(id)->transform.position;
        return glm::dot(glm::vec2{position.x, position.z}, tangent);
    };
    if (layout == FormationLayout::line) {
        std::stable_sort(members.begin(), members.end(), [&](EntityId a, EntityId b) {
            const float pa = lateralProjection(a), pb = lateralProjection(b);
            return pa == pb ? a < b : pa < pb;
        });
    } else {
        std::stable_sort(members.begin(), members.end(), [&](EntityId a, EntityId b) {
            const float pa = forwardProjection(a), pb = forwardProjection(b);
            return pa == pb ? a < b : pa > pb;
        });
        const std::size_t firstRank = layout == FormationLayout::v && ids.size() % 2 ? 1 : 2;
        const std::size_t rankWidth = layout == FormationLayout::box
            ? static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<float>(ids.size()))))
            : 2;
        for (std::size_t rowStart = firstRank == 1 ? 1 : 0; rowStart < members.size(); rowStart += rankWidth) {
            const auto rowEnd = std::min(members.size(), rowStart + rankWidth);
            std::sort(members.begin() + rowStart, members.begin() + rowEnd, [&](EntityId a, EntityId b) {
                const float pa = lateralProjection(a), pb = lateralProjection(b);
                return pa == pb ? a < b : pa < pb;
            });
        }
    }

    std::vector<glm::vec2> nominal;
    nominal.reserve(localSlots.size());
    for (const auto& slot : localSlots)
        nominal.push_back(center + tangent * slot.lateral + forward * slot.forward);
    glm::vec2 low = nominal.front(), high = nominal.front();
    for (const auto point : nominal) { low = glm::min(low, point); high = glm::max(high, point); }
    low -= glm::vec2{spacing + largest};
    high += glm::vec2{spacing + largest};

    std::vector<SpatialShape> obstacles;
    for (const auto& other : world.entities()) {
        if (std::binary_search(ids.begin(), ids.end(), other.id) || other.flight ||
            (other.kind == EntityKind::resource && other.resource && other.resource.remaining <= 0)) continue;
        const auto* type = definitions.archetype(other.archetype);
        if (!type || type->collisionRadius <= 0) continue;
        const auto shape = spatialShape(definitions, other);
        const auto extent = axisAlignedHalfExtents(shape);
        if (shape.center.x + extent.x >= low.x && shape.center.x - extent.x <= high.x &&
            shape.center.y + extent.y >= low.y && shape.center.y - extent.y <= high.y)
            obstacles.push_back(shape);
    }

    std::vector<FormationSlot> result;
    result.reserve(ids.size());
    for (std::size_t i = 0; i < members.size(); ++i) {
        const auto& unit = *world.findEntity(members[i]);
        const float radius = unit.flight ? 0.F : collisionRadius(definitions, unit.archetype);
        const auto profile = navigationProfile(definitions, unit);
        const auto available = [&](glm::vec2 point) {
            if (!map.contains(point, radius + definitions.matchRules().terrainEdgeMargin) ||
                !terrain.permitsMovementSegment(point, point, radius, profile.domains)) return false;
            for (const auto& slot : result)
                if (slot.valid && glm::length(point - glm::vec2{slot.position.x, slot.position.z}) <
                    std::max(.5F, radius) + std::max(.5F, slot.radius) + .6F) return false;
            if (profile.ignoresEntityObstacles) return true;
            for (const auto& shape : obstacles)
                if (overlaps(SpatialShape{FootprintShape::circle, point, radius}, shape)) return false;
            return true;
        };
        auto point = nominal[i];
        bool valid = available(point), adjusted = false;
        for (int ring = 1; !valid && ring <= 2; ++ring)
            for (int sample = 0; sample < 12 && !valid; ++sample) {
                const float angle = sample * std::numbers::pi_v<float> / 6;
                const auto candidate = nominal[i] + glm::vec2{std::cos(angle), std::sin(angle)} *
                                                       spacing * .5F * static_cast<float>(ring);
                if (available(candidate)) { point = candidate; valid = true; adjusted = true; }
            }
        result.push_back({unit.id, {point.x, 0, point.y}, facing, radius, valid, adjusted});
    }
    return result;
}
} // namespace strategy
