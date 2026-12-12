#include "TerrainLevelingFixture.hpp"
#include "gameplay/DefinitionRegistry.hpp"
#include "persistence/SaveGame.hpp"
#include "simulation/CommandCodec.hpp"
#include "simulation/GameSession.hpp"
#include "simulation/UnitFormation.hpp"
#include "world/Collision.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void require(bool okay, const char* message) {
    if (!okay)
        throw std::runtime_error(message);
}
strategy::EntityId
spawn(strategy::World& world, const strategy::DefinitionRegistry& definitions, glm::vec2 point) {
    auto& unit = world.createEntity("light_tank", "light_tank", 1);
    definitions.initializeEntity(unit);
    unit.transform.position = {point.x, 0, point.y};
    return unit.id;
}
} // namespace
int strategyTestMain() {
    using namespace strategy;
    DefinitionRegistry definitions;
    auto terrain = test::levelingFixture(0);
    World world;
    std::vector<EntityId> ids;
    for (int i = 0; i < 6; ++i)
        ids.push_back(spawn(world, definitions, {-15.F + (i % 3) * 10, -35.F + (i / 3) * 10}));
    const glm::vec2 center{0, 15};
    constexpr float facing = 0.F;
    const auto plan = planUnitFormation(
        world, terrain, definitions, 10, 1, ids, center, facing, FormationSpacing::standard, FormationLayout::line);
    require(plan.size() == 6 &&
                std::all_of(plan.begin(), plan.end(), [](const auto& s) { return s.valid; }),
            "Every tank gets a valid slot");
    for (std::size_t a = 0; a < plan.size(); ++a)
        for (std::size_t b = a + 1; b < plan.size(); ++b)
            require(glm::length(plan[a].position - plan[b].position) >
                        plan[a].radius + plan[b].radius + .5F,
                    "Formation slots never overlap");
    std::reverse(ids.begin(), ids.end());
    const auto reordered = planUnitFormation(
        world, terrain, definitions, 10, 1, ids, center, facing, FormationSpacing::standard, FormationLayout::line);
    for (std::size_t i = 0; i < plan.size(); ++i)
        require(plan[i].entity == reordered[i].entity && plan[i].position == reordered[i].position,
                "Selection iteration order does not change assignments");
    const auto reversed = planUnitFormation(
        world, terrain, definitions, 10, 1, ids, center, facing + 180.F,
        FormationSpacing::standard, FormationLayout::line);
    require(std::abs(std::abs(std::remainder(
                         reversed.front().facingDegrees - plan.front().facingDegrees, 360.F)) -
                     180) < .01F,
            "Reversing the frontage reverses facing");
    const auto spread = planUnitFormation(
        world, terrain, definitions, 10, 1, ids, center, facing, FormationSpacing::wide, FormationLayout::line);
    const auto tight = planUnitFormation(
        world, terrain, definitions, 10, 1, ids, center, facing, FormationSpacing::tight, FormationLayout::line);
    require(glm::length(spread.front().position - spread.back().position) >
                glm::length(plan.front().position - plan.back().position) &&
                glm::length(plan.front().position - plan.back().position) >
                    glm::length(tight.front().position - tight.back().position),
            "Tight, standard and wide spacing create ordered unit gaps");
    const auto box = planUnitFormation(world, terrain, definitions, 10, 1, ids, center, facing,
                                       FormationSpacing::standard, FormationLayout::box);
    const auto wedge = planUnitFormation(world, terrain, definitions, 10, 1, ids, center, facing,
                                         FormationSpacing::standard, FormationLayout::v);
    const glm::vec2 forward{0, 1};
    const auto depthRange = [&](const auto& slots) {
        float low = std::numeric_limits<float>::max(), high = std::numeric_limits<float>::lowest();
        for (const auto& slot : slots) {
            const float depth = glm::dot(glm::vec2{slot.position.x, slot.position.z}, forward);
            low = std::min(low, depth); high = std::max(high, depth);
        }
        return high - low;
    };
    require(std::all_of(box.begin(), box.end(), [](const auto& slot) { return slot.valid; }) &&
                depthRange(plan) < .01F &&
                depthRange(box) > 0 &&
                std::all_of(wedge.begin(), wedge.end(), [](const auto& slot) { return slot.valid; }) &&
                depthRange(wedge) > 0 &&
                std::any_of(box.begin(), box.end(), [&](const auto& slot) {
                    const auto sameUnit = std::find_if(wedge.begin(), wedge.end(), [&](const auto& other) {
                        return other.entity == slot.entity;
                    });
                    return sameUnit != wedge.end() && sameUnit->position != slot.position;
                }),
            "Line, Box and V have distinct footprints");
    auto& cover = world.createEntity("storage_silo", "storage_silo", 1);
    definitions.initializeEntity(cover);
    cover.transform.position = plan.front().position;
    const auto repaired = planUnitFormation(
        world, terrain, definitions, 10, 1, ids, center, facing, FormationSpacing::standard, FormationLayout::line);
    require(std::any_of(repaired.begin(), repaired.end(), [](const auto& s) { return s.adjusted; }),
            "Obstructed slots receive bounded local adjustments");
    for (const auto& s : repaired)
        if (s.valid)
            require(!overlapsObject(
                        world, definitions, {s.position.x, s.position.z}, s.radius, s.entity),
                    "Adjusted slots respect actual object footprints");
    require(
        planUnitFormation(world, terrain, definitions, 10, 2, ids, center, facing, FormationSpacing::standard, FormationLayout::line)
            .empty(),
        "No command over enemy units");

    GameSession session{definitions, 17, "france"};
    const_cast<Terrain&>(session.terrain()) = terrain;
    session.world().replaceEntities({});
    ids.clear();
    for (int i = 0; i < 6; ++i)
        ids.push_back(
            spawn(session.world(), definitions, {-15.F + (i % 3) * 10, -35.F + (i / 3) * 10}));
    const auto expected = planUnitFormation(session.world(),
                                            terrain,
                                            definitions,
                                            session.mapChunksPerSide(),
                                            1,
                                            ids,
                                            center,
                                            facing,
                                            FormationSpacing::standard,
                                            FormationLayout::line);
    FormationMoveCommand command{ids.front(), ids, center, facing, FormationSpacing::standard,
                                 FormationLayout::line, false, false};
    auto wire = CommandCodec::encode({1, 1, command});
    const auto decoded = CommandCodec::decode(wire);
    require(decoded && std::get<FormationMoveCommand>(decoded->payload).units == ids &&
                std::get<FormationMoveCommand>(decoded->payload).spacing == FormationSpacing::standard &&
                std::get<FormationMoveCommand>(decoded->payload).layout == FormationLayout::line,
            "Formation command round-trips over the wire");
    wire.back() = std::byte{2};
    require(!CommandCodec::decode(wire), "Malformed formation flags rejected");
    session.submit(*decoded);
    session.advanceTicks();
    for (const auto& slot : expected) {
        const auto* unit = session.world().findEntity(slot.entity);
        require(unit->unitControl.tacticalOrder && unit->unitControl.tacticalOrder->facingDegrees &&
                    unit->unitControl.tacticalOrder->destination == slot.position,
                "Commit uses the preview's slots and facing");
    }
    std::uint64_t sequence = 1;
    for (auto id : ids)
        session.submit({1, ++sequence, TacticalOrderCommand{id, {TacticalOrderKind::hold}, true}});
    session.advanceTicks();
    const auto save = std::filesystem::temp_directory_path() / "strategy_formation.json";
    SaveGame::write(save, 17, session.world(), &session.players());
    const auto loaded = SaveGame::read(save);
    require(std::all_of(loaded.entities.begin(),
                        loaded.entities.end(),
                        [](const auto& e) {
                            return e.unitControl.tacticalOrder &&
                                   e.unitControl.tacticalOrder->facingDegrees.has_value() &&
                                   e.unitControl.orderQueue.size() == 1;
                        }),
            "Facing and queue survive save/load");
    session.world().replaceEntities(loaded.entities);
    std::filesystem::remove(save);
    session.advanceTicks(1800);
    for (const auto& slot : expected) {
        const auto* unit = session.world().findEntity(slot.entity);
        if (unit->unitControl.order != UnitOrderKind::holdPosition)
            std::cerr << "Unsettled formation tank " << slot.entity << " position "
                      << unit->transform.position.x << "," << unit->transform.position.z << "\n";
        require(unit->unitControl.order == UnitOrderKind::holdPosition &&
                    !unit->unitControl.hasStrategicDestination,
                "Every member completes formation arrival and its queued Hold");
        require(glm::length(glm::vec2{unit->transform.position.x - slot.position.x,
                                      unit->transform.position.z - slot.position.z}) < 1,
                "Final position matches the preview");
        require(std::abs(std::remainder(unit->transform.rotationDegrees.y - slot.facingDegrees,
                                        360.F)) < .6F,
                "Units finish facing the chosen heading");
        require(std::abs(std::remainder(unit->combat.turretYawDegrees - slot.facingDegrees,
                                        360.F)) < .6F,
                "Tank turrets also settle into the chosen facing");
    }
    session.world().destroyEntity(ids.front());
    command.queued = true;
    session.submit({1, ++sequence, command});
    session.advanceTicks();
    for (std::size_t i = 1; i < ids.size(); ++i)
        require(session.world().findEntity(ids[i])->unitControl.orderQueue.size() == 1,
                "A destroyed first selection member does not discard orders for survivors");
    const PlayerCommand facingCommand{
        1,
        99,
        TacticalOrderCommand{ids.front(), {TacticalOrderKind::move, {1, 0, 1}, 0, 90.F}, true}};
    const auto facingWire = CommandCodec::decode(CommandCodec::encode(facingCommand));
    require(facingWire &&
                std::get<TacticalOrderCommand>(facingWire->payload).order.facingDegrees == 90.F,
            "Queued arrival facing survives command encoding");
    session.world().replaceEntities({});
    (void)session.consumeOrderFeedback();
    const auto trapped=spawn(session.world(),definitions,{-40,-40});
    const auto free=spawn(session.world(),definitions,{25,-40});
    for (const glm::vec2 offset : {glm::vec2{-16,0},glm::vec2{16,0},glm::vec2{0,-16},glm::vec2{0,16}}) {
        auto& wall=session.world().createEntity("wall","command_hub",1);
        definitions.initializeEntity(wall); wall.transform.position={-40+offset.x,0,-40+offset.y};
    }
    session.submit({1,++sequence,TacticalOrderCommand{trapped,{TacticalOrderKind::hold},false}});
    session.submit({1,++sequence,TacticalOrderCommand{free,{TacticalOrderKind::hold},false}});
    session.advanceTicks();
    (void)session.consumeOrderFeedback();
    session.submit({1,++sequence,FormationMoveCommand{trapped,{trapped,free},{0,40},0.F,FormationSpacing::standard,FormationLayout::line,false,false}});
    session.advanceTicks();
    require(session.world().findEntity(trapped)->unitControl.order==UnitOrderKind::holdPosition &&
            session.world().findEntity(trapped)->unitControl.tacticalOrder->kind==TacticalOrderKind::hold,
            "A locally clear but unreachable slot preserves that member's previous Hold");
    require(session.world().findEntity(free)->unitControl.order==UnitOrderKind::move,
            "Reachable formation members still move when another member cannot reach its slot");
    const auto feedback=session.consumeOrderFeedback();
    require(feedback.size()==1 && feedback[0].accepted==1 && feedback[0].failed==1,
            "Partial formation reports one combined command outcome");
    const auto droneId=session.world().createEntity("drone","construction_drone",1).id;
    definitions.initializeEntity(*session.world().findEntity(droneId));
    session.world().findEntity(droneId)->transform.position={25,6,-20};
    session.submit({1,++sequence,TacticalOrderCommand{droneId,{TacticalOrderKind::hold},false}});
    session.advanceTicks();
    session.submit({1,++sequence,FormationMoveCommand{droneId,{droneId,free},{0,40},0.F,FormationSpacing::standard,FormationLayout::line,false,true}});
    session.advanceTicks();
    require(session.world().findEntity(droneId)->unitControl.order==UnitOrderKind::holdPosition,
            "Attack-move formation leaves unarmed units on their existing orders");
    require(session.world().findEntity(free)->unitControl.tacticalOrder &&
            session.world().findEntity(free)->unitControl.tacticalOrder->kind==TacticalOrderKind::attackMove,
            "Armed members receive attack-move normally");
    session.submit({1,++sequence,TacticalOrderCommand{free,{TacticalOrderKind::move,{25,0,-30},0,0.F},false}});
    session.submit({1,++sequence,TacticalOrderCommand{free,{TacticalOrderKind::move,{-40,0,-40},0,0.F},true}});
    session.submit({1,++sequence,TacticalOrderCommand{free,{TacticalOrderKind::hold},true}});
    (void)session.consumeOrderFeedback();
    session.advanceTicks(900);
    require(session.world().findEntity(free)->unitControl.order==UnitOrderKind::holdPosition &&
            session.world().findEntity(free)->unitControl.orderQueue.empty(),
            "An unreachable queued slot is skipped and subsequent orders still execute");
    auto queuedFeedback=session.consumeOrderFeedback();
    unsigned failedQueued=0;
    for (auto event:queuedFeedback) failedQueued+=event.failed;
    require(failedQueued==1,"A failed queued destination reports once rather than every retry tick");
    return 0;
}
