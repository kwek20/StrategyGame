#include "ui/OrderOverlay.hpp"

#include "gameplay/DefinitionRegistry.hpp"
#include "world/World.hpp"

#include <algorithm>

namespace strategy {
std::vector<OrderMarker> buildOrderOverlay(const World& world,
                                           const DefinitionRegistry& definitions,
                                           const Player& player,
                                           EntityId selected,
                                           const std::vector<EntityId>& selection) {
    std::vector<OrderMarker> result;
    auto ids = selection.empty() ? std::vector<EntityId>{selected} : selection;
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    const auto point = [](glm::vec3 p) { return glm::vec2{p.x, p.z}; };
    const auto visibleTarget = [&](EntityId id) -> std::optional<glm::vec2> {
        const auto* target = world.findEntity(id);
        if (!target || !target->health || target->authority.owner == 0 || target->authority.owner == player.id ||
            (target->health.current <= 0 && (!target->construction || isOperational(*target))))
            return std::nullopt;
        if (!player.visibility.visibleAt(point(target->transform.position)))
            return std::nullopt;
        return point(target->transform.position);
    };
    for (auto id : ids) {
        const auto* entity = world.findEntity(id);
        if (!entity || entity->authority.owner != player.id || entity->authority.directController ||
            (entity->health && entity->health.current <= 0))
            continue;
        if (entity->production && entity->production.rallyPoint)
            result.push_back({id, OrderMarkerKind::rally, *entity->production.rallyPoint});
        if (!entity->unitControl)
            continue;
        const auto& unit = entity->unitControl;
        const auto* type = definitions.archetype(entity->archetype);
        const float radius =
            entity->flight ? 1.F : std::max(1.F, type ? type->collisionRadius : 1.F);
        std::optional<glm::vec2> previous = point(entity->transform.position);
        const auto append = [&](const TacticalOrder& order, unsigned index) {
            OrderMarker marker{id, OrderMarkerKind::move, {}, radius, order.facingDegrees, index};
            if (order.kind == TacticalOrderKind::attack) {
                auto target = visibleTarget(order.target);
                if (!target && index == 0 && entity->combat)
                    target = entity->combat.lastSeenTarget;
                if (!target && index == 0 && unit.order == UnitOrderKind::move && unit.hasStrategicDestination)
                    target = point(unit.strategicDestination);
                if (!target) {
                    previous.reset();
                    return;
                }
                marker.kind = OrderMarkerKind::attack;
                marker.position = *target;
            } else if (order.kind == TacticalOrderKind::hold) {
                if (!previous)
                    return;
                marker.kind = OrderMarkerKind::hold;
                marker.position = *previous;
            } else {
                marker.kind = order.kind == TacticalOrderKind::attackMove
                                  ? OrderMarkerKind::attackMove
                                  : OrderMarkerKind::move;
                marker.position = point(order.destination);
                if (index == 0 && order.kind == TacticalOrderKind::move)
                    marker.position = point(unit.strategicDestination);
            }
            if (index > 0)
                marker.from = previous;
            previous = marker.position;
            result.push_back(marker);
        };
        if (unit.tacticalOrder)
            append(*unit.tacticalOrder, 0);
        else if (unit.order == UnitOrderKind::holdPosition)
            append({TacticalOrderKind::hold}, 0);
        else if (unit.hasStrategicDestination) {
            result.push_back({id, OrderMarkerKind::move, point(unit.strategicDestination), radius});
            previous = point(unit.strategicDestination);
        }
        if (unit.orderTarget && (unit.tacticalEngaged || !unit.tacticalOrder))
            if (auto target = visibleTarget(unit.orderTarget);
                target &&
                (unit.order == UnitOrderKind::attack || unit.order == UnitOrderKind::holdPosition ||
                 unit.order == UnitOrderKind::idle))
                result.push_back({id, OrderMarkerKind::attack, *target, radius});
        unsigned index = 0;
        for (const auto& order : unit.orderQueue)
            append(order, ++index);
        for (const auto targetId : unit.constructionQueue) {
            const auto* target = world.findEntity(targetId);
            if (!target || target->authority.owner != player.id)
                continue;
            OrderMarker marker{id,
                               OrderMarkerKind::move,
                               point(target->transform.position),
                               radius,
                               std::nullopt,
                               ++index,
                               previous};
            previous = marker.position;
            result.push_back(marker);
        }
    }
    return result;
}
} // namespace strategy
