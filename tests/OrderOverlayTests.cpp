#include "gameplay/DefinitionRegistry.hpp"
#include "ui/OrderOverlay.hpp"
#include "world/World.hpp"

#include <algorithm>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}
} // namespace
int strategyTestMain() {
    using namespace strategy;
    DefinitionRegistry definitions;
    World world;
    const auto add = [&](const char* type, PlayerId owner, glm::vec3 position) {
        auto& entity = world.createEntity(type, type, owner);
        definitions.initializeEntity(entity);
        entity.transform.position = position;
        return entity.id;
    };
    const auto tank = add("light_tank", 1, {0, 0, 0}), enemy = add("light_tank", 2, {20, 0, 20});
    const auto hub = add("command_hub", 1, {-20, 0, 0});
    Player player;
    player.id = 1;
    auto* unit = world.findEntity(tank);
    unit->unitControl.tacticalOrder = TacticalOrder{TacticalOrderKind::move, {10, 0, 10}, 0, 90.F};
    unit->unitControl.strategicDestination = {9, 0, 10};
    unit->unitControl.hasStrategicDestination = true;
    unit->unitControl.orderQueue = {{TacticalOrderKind::attackMove, {30, 0, 30}},
                                    {TacticalOrderKind::hold}};
    world.findEntity(hub)->production.rallyPoint = glm::vec2{-5, 12};
    auto markers = buildOrderOverlay(world, definitions, player, tank, {tank, hub, tank, enemy});
    require(markers.size() == 4, "Only owned selection markers; duplicate IDs are ignored");
    const auto find = [&](OrderMarkerKind kind, unsigned index) -> const OrderMarker* {
        auto it = std::find_if(markers.begin(), markers.end(), [&](auto& m) {
            return m.kind == kind && m.queueIndex == index;
        });
        return it == markers.end() ? nullptr : &*it;
    };
    require(find(OrderMarkerKind::move, 0) &&
                find(OrderMarkerKind::move, 0)->position == glm::vec2{9, 10} &&
                find(OrderMarkerKind::move, 0)->facing == 90.F,
            "Current move shows actual arrival slot and facing");
    require(find(OrderMarkerKind::attackMove, 1) &&
                find(OrderMarkerKind::attackMove, 1)->from == glm::vec2{9, 10},
            "Queued orders retain their types and connect to current goal");
    require(find(OrderMarkerKind::hold, 2) &&
                find(OrderMarkerKind::hold, 2)->position == glm::vec2{30, 30},
            "Queued Hold uses the preceding destination");
    require(find(OrderMarkerKind::rally, 0), "Producer rally remains distinct");
    unit->unitControl.tacticalOrder = TacticalOrder{TacticalOrderKind::attack, {}, enemy};
    unit->combat.lastSeenTarget = glm::vec2{15, 15};
    unit->unitControl.orderQueue = {{TacticalOrderKind::attack, {}, enemy},
                                    {TacticalOrderKind::move, {40, 0, 40}}};
    markers = buildOrderOverlay(world, definitions, player, tank, {});
    require(
        markers.size() == 2 && markers[0].position == glm::vec2{15, 15} && !markers[1].from,
        "Hidden attack uses only last-seen position; queued target and its route are concealed");
    world.findEntity(enemy)->transform.position = {90, 0, 90};
    auto hidden = buildOrderOverlay(world, definitions, player, tank, {});
    require(hidden.size() == markers.size() && hidden[0].position == markers[0].position,
            "Hidden movement cannot move attack markers");
    player.visibility.revealCircle({90, 90}, 5);
    markers = buildOrderOverlay(world, definitions, player, tank, {});
    require(markers.size() == 3 && markers[0].position == glm::vec2{90, 90} &&
                markers[1].queueIndex == 1,
            "Visible target updates current and queued attack markers");
    unit->unitControl.tacticalOrder = TacticalOrder{TacticalOrderKind::attackMove, {35, 0, 35}};
    unit->unitControl.tacticalEngaged = true;
    unit->unitControl.order = UnitOrderKind::attack;
    unit->unitControl.orderTarget = enemy;
    unit->unitControl.orderQueue.clear();
    markers = buildOrderOverlay(world, definitions, player, tank, {});
    require(markers.size() == 2 && markers[0].kind == OrderMarkerKind::attackMove &&
                markers[0].position == glm::vec2{35, 35} &&
                markers[1].kind == OrderMarkerKind::attack,
            "Attack-move keeps its original goal during engagement");
    unit->authority.directController = 1;
    require(buildOrderOverlay(world, definitions, player, tank, {}).empty(),
            "Possessed units have no strategic markers");
    unit->authority.directController = 0;
    unit->unitControl.tacticalOrder.reset();
    unit->unitControl.orderTarget = 0;
    unit->unitControl.hasStrategicDestination = false;
    unit->unitControl.order = UnitOrderKind::idle;
    unit->unitControl.orderQueue.clear();
    require(buildOrderOverlay(world, definitions, player, tank, {}).empty(),
            "Cancelled orders leave no stale marker");
    for (int i = 0; i < 128; ++i)
        unit->unitControl.orderQueue.push_back({TacticalOrderKind::move, {float(i), 0, 0}});
    require(buildOrderOverlay(world, definitions, player, tank, {}).size() == 128,
            "The full selected order queue remains visible");
    return 0;
}
