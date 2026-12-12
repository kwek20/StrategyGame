#include "simulation/GameSession.hpp"
#include "simulation/StateChecksum.hpp"
#include "simulation/UnitDeployment.hpp"
#include "simulation/UnitMovement.hpp"
#include "simulation/CombatRules.hpp"
#include "simulation/VehicleControl.hpp"

#include "localization/Text.hpp"
#include "terrain/Terrain.hpp"
#include "world/Collision.hpp"
#include "world/StartingPlacement.hpp"
#include "world/Navigation.hpp"
#include "world/MapArea.hpp"
#include "world/WorldGeneration.hpp"
#include "world/GenerationProgress.hpp"

#include <algorithm>
#include <cmath>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/trigonometric.hpp>
#include <limits>
#include <iostream>
#include <type_traits>

namespace strategy {

namespace {
float boundaryClearance(const DefinitionRegistry& definitions,
                        const Entity& actor,
                        const Entity& target) {
    const glm::vec2 actorPosition{actor.transform.position.x, actor.transform.position.z};
    return signedDistance(spatialShape(definitions, target), actorPosition) -
           collisionRadius(definitions, actor.archetype);
}

float interactionRange(const DefinitionRegistry& definitions,
                       const Entity& actor,
                       std::string_view action) {
    const EntityArchetype* definition = definitions.archetype(actor.archetype);
    if (!definition) return 0.0F;
    if (const auto found = definition->interactionRanges.find(std::string{action});
        found != definition->interactionRanges.end()) return found->second;
    return definition->interactionMargin;
}

bool canReceiveCargo(const Entity& entity) {
    return entity.processor && entity.power && entity.power.enabled && isOperational(entity) &&
           entity.power.state == PowerOperationalState::powered;
}

void routeToInteraction(const DefinitionRegistry& definitions,
                        Entity& actor,
                        const Entity& target,
                        float range) {
    const glm::vec2 actorPosition{actor.transform.position.x, actor.transform.position.z};
    const float actorRadius = collisionRadius(definitions, actor.archetype);
    const SpatialShape approachBoundary =
        expanded(spatialShape(definitions, target), actorRadius + std::max(0.0F, range * 0.5F));
    const glm::vec2 destination = closestBoundaryPoint(approachBoundary, actorPosition);
    const bool targetChanged = actor.transient.navigationGoalEntity != target.id ||
        std::abs(actor.transient.navigationInteractionRange - range) > 0.001F;
    actor.transient.navigationGoalEntity = target.id;
    actor.transient.navigationInteractionRange = range;
    // Static interaction targets must retain one stable approach point. Recomputing the nearest
    // boundary point as the actor moves makes the destination marker wander and repeatedly throws
    // away a valid path. A moving target is rerouted after its current path is exhausted.
    if (targetChanged || !actor.unitControl.hasStrategicDestination) {
        actor.unitControl.strategicDestination = {destination.x, target.transform.position.y,
                                                  destination.y};
        actor.unitControl.hasStrategicDestination = true;
        actor.transient.navigationPath.clear();
        actor.transient.navigationWaypoint = 0;
    }
}

bool firingDestinationReserved(const World& world,
                               const DefinitionRegistry& definitions,
                               const Entity& actor,
                               glm::vec2 point) {
    const float actorRadius = collisionRadius(definitions, actor.archetype);
    for (const auto& other : world.entities()) {
        if (other.id == actor.id || other.authority.owner != actor.authority.owner ||
            !other.unitControl || !other.combat || other.unitControl.order != UnitOrderKind::attack ||
            !primaryWeapon(definitions, other) || other.flight)
            continue;
        const glm::vec2 occupied = other.unitControl.hasStrategicDestination
            ? glm::vec2{other.unitControl.strategicDestination.x, other.unitControl.strategicDestination.z}
            : glm::vec2{other.transform.position.x, other.transform.position.z};
        const float separation = actorRadius + collisionRadius(definitions, other.archetype) + .6F;
        const glm::vec2 delta = point - occupied;
        if (glm::dot(delta, delta) < separation * separation)
            return true;
    }
    return false;
}

void clearGatherLoop(Entity& entity) {
    if (!entity.gatherer) return;
    entity.gatherer.sourceTarget = 0;
    entity.gatherer.deliveryTarget = 0;
    entity.gatherer.preferredProcessor = 0;
    entity.gatherer.preferredOutput.clear();
    entity.gatherer.repeatGathering = false;
    entity.gatherer.waitingForProcessor = false;
}
} // namespace

std::uint64_t GameSession::stateChecksum() const {
    return authoritativeStateChecksum(world_,
                                      players_,
                                      terrainSeed_,
                                      tick_,
                                      mapChunksPerSide_,
                                      terrainLayout_.value,
                                      terrain_.mode(),
                                      terrain_.repairLevel(),
                                      terrain_.fingerprint());
}

void GameSession::orderConstruction(Entity& builder, Entity& building, bool queued) {
    if (!builder.unitControl || !builder.flight || !builder.battery)
        return;
    auto& unit = builder.unitControl;
    const bool busy = unit.order == UnitOrderKind::construct ||
                      (builder.battery.returningToCharge && builder.battery.hasSuspendedOrder &&
                       builder.battery.suspendedOrder == UnitOrderKind::construct);
    if (queued && busy) {
        if (unit.constructionQueue.size() < 1024 && unit.orderTarget != building.id &&
            std::find(unit.constructionQueue.begin(), unit.constructionQueue.end(), building.id) ==
                unit.constructionQueue.end())
            unit.constructionQueue.push_back(building.id);
        return;
    }
    if (!queued)
        unit.constructionQueue.clear();
    unit.tacticalOrder.reset();
    unit.orderQueue.clear();
    unit.tacticalEngaged = false;
    unit.returningToAnchor = false;
    clearGatherLoop(builder);
    builder.transient.navigationPath.clear();
    builder.transient.navigationWaypoint = 0;
    if (builder.battery.returningToCharge) {
        builder.battery.hasSuspendedOrder = true;
        builder.battery.suspendedOrder = UnitOrderKind::construct;
        builder.battery.suspendedTarget = building.id;
        builder.battery.suspendedDestination = building.transform.position;
        builder.battery.suspendedHasDestination = true;
    } else {
        unit.order = UnitOrderKind::construct;
        unit.orderTarget = building.id;
        unit.strategicDestination = building.transform.position;
        unit.hasStrategicDestination = true;
        if (builder.battery.charge <= 0)
            beginRecharge(builder);
    }
}

void GameSession::beginRecharge(Entity& entity) {
    if (!entity.unitControl || !entity.battery || entity.battery.returningToCharge)
        return;
    const UnitOrderKind order = entity.unitControl.order;
    if (order != UnitOrderKind::idle && order != UnitOrderKind::returningToCharge &&
        order != UnitOrderKind::charging && order != UnitOrderKind::stranded) {
        entity.battery.hasSuspendedOrder = true;
        entity.battery.suspendedOrder = order;
        entity.battery.suspendedTarget = entity.unitControl.orderTarget;
        entity.battery.suspendedDestination = entity.unitControl.strategicDestination;
        entity.battery.suspendedHasDestination = entity.unitControl.hasStrategicDestination;
    }
    entity.battery.returningToCharge = true;
    entity.battery.chargerTarget = 0;
    entity.battery.recoveryReason = BatteryRecoveryReason::none;
    entity.unitControl.order = UnitOrderKind::returningToCharge;
    entity.unitControl.orderTarget = 0;
    entity.unitControl.hasStrategicDestination = false;
    entity.unitControl.directInput = {0.0F, 0.0F};
    entity.unitControl.running = false;
    entity.transient.navigationPath.clear();
    entity.transient.navigationWaypoint = 0;
    entity.transient.navigationGoalEntity = 0;
    entity.transient.navigationInteractionRange = 0.0F;
}

void GameSession::finishRecharge(Entity& entity) {
    entity.battery.returningToCharge = false;
    entity.battery.chargerTarget = 0;
    entity.battery.recoveryReason = BatteryRecoveryReason::none;
    if (entity.battery.hasSuspendedOrder) {
        entity.unitControl.order = entity.battery.suspendedOrder;
        entity.unitControl.orderTarget = entity.battery.suspendedTarget;
        entity.unitControl.strategicDestination = entity.battery.suspendedDestination;
        entity.unitControl.hasStrategicDestination = entity.battery.suspendedHasDestination;
        entity.battery.hasSuspendedOrder = false;
        entity.battery.suspendedOrder = UnitOrderKind::idle;
        entity.battery.suspendedTarget = 0;
        entity.battery.suspendedHasDestination = false;
    } else {
        entity.unitControl.order = UnitOrderKind::idle;
        entity.unitControl.orderTarget = 0;
        entity.unitControl.hasStrategicDestination = false;
    }
}

void GameSession::stopUnit(Entity& entity, bool clearOrders) {
    if (!entity.unitControl) return;
    if (clearOrders) {
        entity.unitControl.tacticalOrder.reset();
        entity.unitControl.orderQueue.clear();
        entity.unitControl.tacticalEngaged = false;
        entity.unitControl.returningToAnchor = false;
    }
    entity.unitControl.driveSpeed = 0;
    entity.unitControl.vehicleBrake = false;
    if (entity.combat) entity.combat.lastSeenTarget.reset();
    entity.transient.firingLineBlocked=false;
    entity.unitControl.order = UnitOrderKind::idle;
    entity.unitControl.orderTarget = 0;
    entity.unitControl.hasStrategicDestination = false;
    entity.unitControl.directInput = {0.0F, 0.0F};
    entity.unitControl.running = false;
    entity.transient.navigationPath.clear();
    entity.transient.navigationWaypoint = 0;
    entity.transient.navigationGoalEntity = 0;
    entity.transient.navigationInteractionRange = 0.0F;
    clearGatherLoop(entity);
    if (entity.battery) {
        entity.battery.returningToCharge = false;
        entity.battery.hasSuspendedOrder = false;
        entity.battery.suspendedOrder = UnitOrderKind::idle;
        entity.battery.suspendedTarget = 0;
        entity.battery.suspendedHasDestination = false;
        entity.battery.chargerTarget = 0;
        entity.battery.recoveryReason = BatteryRecoveryReason::none;
    }
}

Entity* GameSession::nextResourceNode(const Entity& depletedNode) {
    if (!depletedNode.resource) return nullptr;
    const ResourceFieldDefinition* fieldDefinition = gameplay_.resourceFieldForNode(
        ResourceArchetypeId{depletedNode.archetype.value});
    const glm::vec2 depletedPosition{depletedNode.transform.position.x,
                                     depletedNode.transform.position.z};
    // Explicit field membership survives save/load. Legacy sources retain their local search.
    const float searchRadius = fieldDefinition
                                   ? fieldDefinition->maximumRadiusForNode(
                                         ResourceArchetypeId{depletedNode.archetype.value}) *
                                         2.0F
                                   : 0.0F;
    if (searchRadius <= 0.0F) return nullptr;
    Entity* nearest = nullptr;
    bool nearestInField = false;
    float nearestDistanceSquared = std::numeric_limits<float>::max();
    for (Entity& candidate : world_.entities()) {
        if (candidate.id == depletedNode.id || !candidate.resource ||
            candidate.resource.remaining <= 0.0F ||
            candidate.resource.type != depletedNode.resource.type)
            continue;
        const glm::vec2 position{candidate.transform.position.x, candidate.transform.position.z};
        const glm::vec2 delta = position - depletedPosition;
        const float distanceSquared = glm::dot(delta, delta);
        const bool sameField = depletedNode.resource.fieldId != 0 &&
                               candidate.resource.fieldId == depletedNode.resource.fieldId;
        if (distanceSquared > searchRadius * searchRadius || (nearestInField && !sameField))
            continue;
        if (!nearest || (sameField && !nearestInField) ||
            distanceSquared < nearestDistanceSquared - 0.001F ||
            (std::abs(distanceSquared - nearestDistanceSquared) <= 0.001F &&
             candidate.id < nearest->id)) {
            nearest = &candidate;
            nearestInField = sameField;
            nearestDistanceSquared = distanceSquared;
        }
    }
    return nearest;
}

GameSession::GameSession(const DefinitionRegistry& definitions,
                         std::uint32_t terrainSeed,
                         std::string playerOneCountry,
                         std::string playerTwoCountry,
                         std::string playerOneSpecialization,
                         std::string playerTwoSpecialization,
                         std::uint32_t mapChunksPerSide,
                         float startingResourcesScale,
                         float resourceAbundanceScale,
                         TerrainLayoutId terrainLayout,
                         WorldGenerationProgress* generationProgress,
                         TerrainMode terrainMode)
    : players_(std::move(playerOneCountry),
               std::move(playerTwoCountry),
               std::move(playerOneSpecialization),
               std::move(playerTwoSpecialization))
    , gameplay_(definitions)
    , terrainSeed_(terrainSeed)
    , terrainLayout_(std::move(terrainLayout))
    , terrain_(terrainSeed, terrainLayout_, terrainMode, mapChunksPerSide, generationProgress)
    , mapChunksPerSide_(
          std::clamp(mapChunksPerSide, 10U, static_cast<std::uint32_t>(Terrain::chunksPerSide)))
    , navigation_(terrain_, gameplay_, mapChunksPerSide_, generationProgress)
    , resourceAbundanceScale_(std::clamp(resourceAbundanceScale, 0.5F, 2.0F)) {
    for (Player& player : players_.players())
        for (const auto& [resource, amount] : gameplay_.matchRules().startingResources)
            player.resources[resource] =
                amount * std::clamp(startingResourcesScale, 0.0F, 4.0F);
    std::vector<StartingRegion> startingRegions;
    if (generationProgress) generationProgress->report(WorldGenerationPhase::starts, 0.0F);
    const std::uint32_t requestedSeed = terrainSeed_;
    const std::uint32_t maximumAttempts =
        terrainMode == TerrainMode::v2 ? 1 : terrain_.maximumGenerationAttempts();
    if (terrainMode == TerrainMode::v2) {
        for (auto opening : terrain_.v2Landscape()->plan.openings())
            startingRegions.push_back({opening});
    }
    for (std::uint32_t attempt = 0; terrainMode == TerrainMode::v1 && attempt < maximumAttempts;
         ++attempt) {
        if (generationProgress) generationProgress->throwIfCancellationRequested();
        terrainSeed_ = retryTerrainSeed(requestedSeed, attempt);
        if (generationProgress) generationProgress->diagnostic(
            "terrain attempt=" + std::to_string(attempt + 1) +
            " requestedSeed=" + std::to_string(requestedSeed) +
            " terrainSeed=" + std::to_string(terrainSeed_) +
            " layout=" + terrainLayout_.value + " chunks=" + std::to_string(mapChunksPerSide_));
        if (attempt > 0) {
            terrain_ = Terrain{terrainSeed_, terrainLayout_, generationProgress};
            navigation_.rebuildTerrain(terrain_, mapChunksPerSide_, generationProgress);
        }
        try {
            if (generationProgress)
                generationProgress->report(WorldGenerationPhase::starts,
                    static_cast<float>(attempt) / std::max(1U, maximumAttempts));
            startingRegions = selectStartingRegions(
                terrain_, gameplay_, mapChunksPerSide_, players_.players().size(),
                terrainSeed_, generationProgress);
            break;
        } catch (const StartingPlacementFailure& error) {
            if (generationProgress) generationProgress->diagnostic(error.what());
            if (attempt + 1 == maximumAttempts)
                throw std::runtime_error(
                    "Unable to generate a connected, playable terrain after " +
                    std::to_string(maximumAttempts) + " deterministic attempts (requested seed " +
                    std::to_string(requestedSeed) + "): " + error.what());
        }
    }
    if (generationProgress) generationProgress->report(WorldGenerationPhase::starts, 1.0F);
    for (const StartingRegion& region : startingRegions)
        startingAnchors_.push_back(region.anchor);
    const auto createStartingEntities = [this](PlayerId player,
                                               const auto& starts,
                                               float rotation) {
        for (const StartingEntityDefinition& start : starts) {
            Entity& entity =
                world_.createEntity(Text::get(start.nameKey), start.archetype, player);
            initializeEntity(entity);
            entity.transform.position = startingEntityPosition(
                start, startingAnchors_.at(static_cast<std::size_t>(player - 1)));
            if (!entity.flight)
                entity.transform.position.y = 0.0F;
            else
                entity.flight.altitude = start.position.y;
            entity.transform.rotationDegrees.y = rotation;
            if (!start.gatheringEnabled)
                entity.gatherer.reset();
        }
    };
    createStartingEntities(1, gameplay_.matchRules().playerOne, 0.0F);
    createStartingEntities(2, gameplay_.matchRules().playerTwo, 180.0F);
    for (Entity& entity : world_.entities()) {
        if (entity.kind != EntityKind::building)
            continue;
        const float radius = collisionRadius(gameplay_, entity.archetype);
        const EntityArchetype* definition = gameplay_.archetype(entity.archetype);
        TerrainFootprint shape = definition && definition->footprint
                                     ? *definition->footprint
                                     : TerrainFootprint{FootprintShape::circle, radius, {radius, radius}};
        shape.rotationDegrees = entity.transform.rotationDegrees.y;
        const TerrainFoundation foundation = terrain_.evaluateFoundation(
            entity.id,
            entity.transform.position.x,
            entity.transform.position.z,
            shape,
            definition ? definition->placement : TerrainPlacementProfile{});
        entity.transform.rotationDegrees.x = -glm::degrees(std::atan(foundation.gradient.y));
        entity.transform.rotationDegrees.z = glm::degrees(std::atan(foundation.gradient.x));
        world_.foundations().push_back(foundation);
        terrain_.applyFoundation(foundation);
    }
    for (std::uint32_t repair = 0;; ++repair) {
        try {
            resourceLayout_ = populateResources(world_,
                                                terrain_,
                                                gameplay_,
                                                terrainSeed_,
                                                mapChunksPerSide_,
                                                resourceAbundanceScale_,
                                                startingAnchors_,
                                                generationProgress);
            break;
        } catch (const ResourcePlacementFailure& error) {
            if (terrainMode == TerrainMode::v1 || repair == 2)
                throw;
            if (generationProgress)
                generationProgress->diagnostic(error.what());
            terrain_.repairV2Resources(
                terrainSeed_, terrainLayout_, repair + 1, generationProgress);
            navigation_.rebuildTerrain(terrain_, mapChunksPerSide_, generationProgress);
        }
    }
    if (generationProgress) generationProgress->report(WorldGenerationPhase::validation, 0.0F);
    // Start selection validates usable land and reachability; resource generation validates each
    // guaranteed opening deposit before this phase is reported complete.
    if (startingAnchors_.size() != players_.players().size())
        throw std::runtime_error("Terrain validation did not produce one start per player");
    if (generationProgress) generationProgress->report(WorldGenerationPhase::validation, 1.0F);
    vegetation_ = generateVegetation(world_, terrain_, gameplay_, terrainSeed_, mapChunksPerSide_,
                                     generationProgress);
    updateExploration();
    if (generationProgress) generationProgress->report(WorldGenerationPhase::complete, 1.0F);
}

float GameSession::stat(const Entity& entity, GameplayStat requested) const {
    const Player* player = players_.find(entity.authority.owner);
    if (!player)
        return 0.0F;
    RuntimeModifierLayers layers;
    if (entity.upgrades)
        for (const auto& [id, level] : entity.upgrades.levels)
            if (const UpgradeDefinition* upgrade = gameplay_.upgrade(id))
                for (std::uint32_t applied = 0; applied < level; ++applied)
                    if (upgrade->affectsProducer)
                        layers.producingBuildingUpgrades.insert(
                            layers.producingBuildingUpgrades.end(), upgrade->modifiers.begin(), upgrade->modifiers.end());
                    else
                        layers.permanentUpgrades.insert(
                            layers.permanentUpgrades.end(), upgrade->modifiers.begin(), upgrade->modifiers.end());
    return gameplay_.resolve(requested, player->countryId, player->specializationId,
                             entity.archetype.value, {}, layers);
}
void GameSession::initializeEntity(Entity& entity) {
    gameplay_.initializeEntity(entity);
    if (entity.health)
        if (const float value = stat(entity, GameplayStat::health); value > 0) {
            entity.health.maximum = value;
            entity.health.current = value;
        }
    if (entity.unitControl)
        if (const float value = stat(entity, GameplayStat::movementSpeed); value > 0)
            entity.unitControl.movementSpeed = value;
    if (entity.vision)
        if (const float value = stat(entity, GameplayStat::sightRange); value > 0) {
            entity.vision.sightRange = value;
        }
    if (entity.gatherer) {
        if (const float value = stat(entity, GameplayStat::gatherRate); value > 0) {
            entity.gatherer.gatherPerSecond = value;
        }
        if (const float value = stat(entity, GameplayStat::carryCapacity); value > 0) {
            entity.gatherer.carryCapacity = value;
        }
    }
}

std::vector<std::string> GameSession::missingBuildingUpgrades(PlayerId player, const std::string& building) const {
    std::vector<std::string> missing;
    const auto* definition = gameplay_.archetype(building);
    if (!definition) return missing;
    for (const auto& required : definition->requiredUpgrades) {
        const bool completed = std::any_of(world_.entities().begin(), world_.entities().end(), [&](const Entity& entity) {
            if (entity.authority.owner != player || entity.kind != EntityKind::building ||
                !isOperational(entity) || (entity.health && entity.health.current <= 0) || !entity.upgrades) return false;
            const auto found = entity.upgrades.levels.find(required);
            return found != entity.upgrades.levels.end() && found->second > 0;
        });
        if (!completed) missing.push_back(required);
    }
    return missing;
}

bool GameSession::submit(PlayerCommand command) {
    if (players_.find(command.player) == nullptr) {
        return false;
    }
    const auto previous = lastSequence_.find(command.player);
    if (previous != lastSequence_.end() && command.sequence <= previous->second) {
        return false;
    }
    lastSequence_[command.player] = command.sequence;
    commands_.push_back(std::move(command));
    return true;
}

void GameSession::update(double elapsedSeconds) {
    accumulator_ += std::min(elapsedSeconds, 0.25);
    while (accumulator_ >= fixedTickSeconds) {
        advanceTicks();
        accumulator_ -= fixedTickSeconds;
    }
}

void GameSession::advanceTicks(std::uint32_t count) {
    for (std::uint32_t index = 0; index < count; ++index)
        simulateTick();
}

bool GameSession::canStartRecipe(PlayerId playerId, EntityId producerId, RecipeId recipeId) const {
    const Player* player = players_.find(playerId);
    const Entity* producer = world_.findEntity(producerId);
    const RecipeDefinition* recipe = gameplay_.recipe(recipeId);
    if (!player || !producer || producer->authority.owner != playerId || !producer->production ||
        !isOperational(*producer) ||
        !recipe || recipe->producer != producer->archetype.value)
        return false;
    if (recipe->product.kind == RecipeProductKind::building &&
        !missingBuildingUpgrades(playerId, recipe->product.id).empty()) return false;
    for (const auto& [resource, amount] : recipe->cost) {
        const auto available = player->resources.find(resource);
        if (available == player->resources.end() || available->second < amount)
            return false;
    }
    if (recipe->product.kind == RecipeProductKind::unit) {
        std::uint32_t population = 0;
        for (const Entity& entity : world_.entities()) {
            if (entity.authority.owner == playerId && entity.kind == EntityKind::unit)
                ++population;
            if (entity.authority.owner == playerId && entity.production)
                for (const ProductionOrder& queued : entity.production.queue)
                    if (queued.kind == ProductionKind::trainCharacter)
                        population += queued.amount;
        }
        if (population + recipe->product.amount > gameplay_.matchRules().unitLimit)
            return false;
    }
    return true;
}

std::uint32_t GameSession::upgradeLevel(PlayerId playerId, EntityId researcherId,
                                       const std::string& upgradeId) const {
    const auto* definition = gameplay_.upgrade(upgradeId);
    const auto* player = players_.find(playerId);
    const auto* researcher = world_.findEntity(researcherId);
    if (!definition || !player || !researcher || researcher->authority.owner != playerId)
        return 0;
    if (definition->satelliteCoverage != SatelliteCoverage::none) {
        const auto level = player->researchedUpgrades.find(upgradeId);
        return level == player->researchedUpgrades.end() ? 0 : level->second;
    }
    if (!researcher->upgrades)
        return 0;
    const auto level = researcher->upgrades.levels.find(upgradeId);
    return level == researcher->upgrades.levels.end() ? 0 : level->second;
}

SatelliteCoverage GameSession::satelliteCoverage(PlayerId playerId) const {
    SatelliteCoverage coverage = SatelliteCoverage::none;
    if (const auto* player = players_.find(playerId))
        for (const auto& [id, level] : player->researchedUpgrades)
            if (const auto* upgrade = gameplay_.upgrade(id); upgrade && level > 0)
                coverage = std::max(coverage, upgrade->satelliteCoverage);
    return coverage;
}

bool GameSession::canStartUpgrade(PlayerId playerId,
                                  EntityId researcherId,
                                  const std::string& upgradeId) const {
    const Player* player = players_.find(playerId);
    const Entity* entity = world_.findEntity(researcherId);
    const UpgradeDefinition* upgrade = gameplay_.upgrade(upgradeId);
    if (!player || !entity || entity->authority.owner != playerId || !entity->production ||
        !isOperational(*entity) ||
        !entity->upgrades || !upgrade ||
        std::find(upgrade->allowedResearchers.begin(), upgrade->allowedResearchers.end(),
                  entity->archetype.value) == upgrade->allowedResearchers.end())
        return false;
    std::uint32_t scheduledLevel = upgradeLevel(playerId, researcherId, upgradeId);
    for (const Entity& researcher : world_.entities())
        if (researcher.authority.owner == playerId && researcher.production &&
            (researcher.id == researcherId ||
             upgrade->satelliteCoverage != SatelliteCoverage::none))
            for (const ProductionOrder& order : researcher.production.queue)
                if (order.upgradeId == upgradeId)
                    ++scheduledLevel;
    if (scheduledLevel >= upgrade->maximumLevel)
        return false;
    for (const std::string& prerequisite : upgrade->prerequisites)
        if (upgradeLevel(playerId, researcherId, prerequisite) == 0)
            return false;
    if (!upgrade->exclusiveGroup.empty())
        for (const auto& [id, level] : entity->upgrades.levels)
            if (level > 0 && id != upgradeId) {
                const UpgradeDefinition* other = gameplay_.upgrade(id);
                if (other && other->exclusiveGroup == upgrade->exclusiveGroup)
                    return false;
            }
    const RecipeDefinition* recipe = gameplay_.recipe(RecipeId{upgrade->researchRecipe});
    if (!recipe || (!recipe->producer.empty() && recipe->producer != entity->archetype.value))
        return false;
    if (recipe->product.kind == RecipeProductKind::building &&
        !missingBuildingUpgrades(playerId, recipe->product.id).empty()) return false;
    for (const auto& [resource, amount] : recipe->cost) {
        const auto available = player->resources.find(resource);
        if (available == player->resources.end() || available->second < amount)
            return false;
    }
    return true;
}

BuildingPlacementPlan GameSession::planBuildingPlacement(PlayerId playerId,
                                                         const PlaceBuildingCommand& intent,
                                                         TerrainPlacementCache* previewCache,
                                                         bool checkOccupancy) const {
    BuildingPlacementPlan plan;
    const auto fail = [&](PlacementFailure reason) {
        plan.failure = reason;
        return plan;
    };
    const auto* player = players_.find(playerId);
    const auto* builder = world_.findEntity(intent.entity);
    const auto* recipe = gameplay_.recipe(RecipeId{intent.buildingId});
    if (!player || !builder || builder->authority.owner != playerId || !builder->flight)
        return fail(PlacementFailure::invalidBuilder);
    if (!recipe || recipe->product.kind != RecipeProductKind::building)
        return fail(PlacementFailure::invalidRecipe);
    const auto* definition = gameplay_.archetype(recipe->product.id);
    const float radius = collisionRadius(gameplay_, recipe->product.id);
    plan.footprint = definition && definition->footprint
                         ? *definition->footprint
                         : TerrainFootprint{FootprintShape::circle, radius, {radius, radius}};
    if (!std::isfinite(intent.position.x) || !std::isfinite(intent.position.z) ||
        !std::isfinite(intent.rotationDegrees))
        return fail(PlacementFailure::outsideMap);
    const float yaw = std::remainder(intent.rotationDegrees, 360.0F);
    plan.footprint.rotationDegrees += yaw;
    plan.shape = spatialShape(gameplay_,
                              EntityArchetypeId{recipe->product.id},
                              {intent.position.x, intent.position.z},
                              yaw);
    const auto bounds = axisAlignedHalfExtents(plan.shape);
    const float extent =
        MapArea{mapChunksPerSide_}.halfExtent() - gameplay_.matchRules().terrainEdgeMargin;
    if (std::abs(plan.shape.center.x) + bounds.x > extent ||
        std::abs(plan.shape.center.y) + bounds.y > extent)
        return fail(PlacementFailure::outsideMap);
    if (!missingBuildingUpgrades(playerId, recipe->product.id).empty())
        return fail(PlacementFailure::requirements);
    for (const auto& [resource, amount] : recipe->cost) {
        const auto available = player->resources.find(resource);
        if (available == player->resources.end() || available->second < amount)
            return fail(PlacementFailure::resources);
    }
    if (checkOccupancy) {
        plan.blocker = firstPlacementBlocker(world_, gameplay_, plan.shape);
        if (plan.blocker)
            return fail(PlacementFailure::collision);
    }
    const auto profile = definition ? definition->placement : TerrainPlacementProfile{};
    plan.terrain =
        previewCache ? previewCache->evaluate(terrain_, plan.shape.center, plan.footprint, profile)
                     : terrain_.evaluatePlacement(
                           intent.position.x, intent.position.z, plan.footprint, profile);
    if (!plan.terrain.valid())
        return fail(PlacementFailure::terrain);
    plan.foundation = terrain_.foundationFromPlacement(
        0, plan.shape.center, plan.footprint, profile, plan.terrain);
    return plan;
}

void GameSession::apply(const PlayerCommand& command) {
    std::visit(
        [this, &command](const auto& payload) {
            using Type = std::decay_t<decltype(payload)>;
            Entity* entity = world_.findEntity(payload.entity);
            if constexpr (std::is_same_v<Type, GrantResourcesCommand>) {
                auto* player = players_.find(command.player);
                if (!player || payload.entity != 0) return;
                for (const auto* resource : gameplay_.enabledResources())
                    if (resource->storage != ResourceStorageKind::network)
                        player->resources[resource->id] += 1000.0F;
                return;
            } else if constexpr (std::is_same_v<Type, AdvanceSatelliteCommand>) {
                auto* player = players_.find(command.player);
                if (!player || payload.entity != 0)
                    return;
                const auto current = satelliteCoverage(command.player);
                if (current == SatelliteCoverage::highResolution)
                    return;
                const auto next = current == SatelliteCoverage::none
                                      ? SatelliteCoverage::lowResolution
                                      : SatelliteCoverage::highResolution;
                const UpgradeDefinition* grant = nullptr;
                for (const auto& [id, upgrade] : gameplay_.upgrades()) {
                    if (upgrade.satelliteCoverage != next ||
                        !std::all_of(upgrade.prerequisites.begin(), upgrade.prerequisites.end(),
                                     [&](const auto& prerequisite) {
                                         const auto found = player->researchedUpgrades.find(prerequisite);
                                         return found != player->researchedUpgrades.end() && found->second > 0;
                                     }))
                        continue;
                    if (!grant || id < grant->id)
                        grant = &upgrade;
                }
                if (!grant)
                    return;
                player->researchedUpgrades[grant->id] = grant->maximumLevel;
                // Refund a queued purchase made redundant by the instant grant.
                for (auto& researcher : world_.entities())
                    if (researcher.authority.owner == command.player && researcher.production)
                        std::erase_if(researcher.production.queue, [&](const ProductionOrder& order) {
                            if (order.upgradeId != grant->id)
                                return false;
                            for (const auto& [resource, amount] : order.reservedCosts)
                                player->resources[resource] += amount;
                            return true;
                        });
                return;
            } else if constexpr (std::is_same_v<Type, FormationMoveCommand>) {
                if (!players_.find(command.player)) return;
                const auto slots=planUnitFormation(world_,terrain_,gameplay_,mapChunksPerSide_,command.player,
                    payload.units,payload.center,payload.facingDegrees,payload.spacing,payload.layout,payload.attackMove);
                OrderFeedback feedback{command.player};
                for (const auto& slot:slots) {
                    if (!slot.valid) { feedback.record(OrderOutcome::unreachable); continue; }
                    auto* unit=world_.findEntity(slot.entity);
                    const auto kind=payload.attackMove ? TacticalOrderKind::attackMove : TacticalOrderKind::move;
                    feedback.record(issueTacticalOrder(*unit,{kind,slot.position,0,slot.facingDegrees},payload.queued));
                }
                orderFeedback_.push_back(feedback);
                return;
            } else if (entity == nullptr || entity->authority.owner != command.player) {
                if constexpr (std::is_same_v<Type, PlaceBuildingCommand>)
                    placementEvents_.push_back(
                        {command.player, command.sequence, 0, PlacementFailure::invalidBuilder});
                return;
            } else if constexpr (std::is_same_v<Type, PossessUnitCommand>) {
                if (gameplay_.permitsDirectControl(*entity) &&
                    (entity->authority.directController == 0 ||
                     entity->authority.directController == command.player)) {
                    stopUnit(*entity);
                    entity->authority.directController = command.player;
                    entity->unitControl.directInput = {0, 0};
                    entity->unitControl.driveSpeed = 0;
                    entity->unitControl.vehicleBrake = false;
                    if (entity->combat) {
                        entity->combat.triggerHeld = false;
                        entity->combat.directAim.reset();
                    }
                }
            } else if constexpr (std::is_same_v<Type, ReleaseUnitCommand>) {
                if (entity->unitControl && entity->authority.directController == command.player) {
                    entity->authority.directController = 0;
                    entity->unitControl.directInput = {0.0F, 0.0F};
                    entity->unitControl.running = false;
                    entity->unitControl.vehicleBrake = false;
                    entity->unitControl.driveSpeed = 0;
                    if (entity->combat) {
                        entity->combat.triggerHeld = false;
                        entity->combat.directAim.reset();
                    }
                }
            } else if constexpr (std::is_same_v<Type, AimWeaponCommand>) {
                const auto* weapon = primaryWeapon(gameplay_, *entity);
                if (entity->authority.directController != command.player || !weapon ||
                    weapon->turretTurnRateDegrees <= 0 || !std::isfinite(payload.position.x) ||
                    !std::isfinite(payload.position.y) || !std::isfinite(payload.position.z))
                    return;
                entity->combat.directAim = payload.position;
                entity->combat.triggerHeld = payload.firing;
                entity->transient.directFirePressed |= payload.pressed;
            } else if constexpr (std::is_same_v<Type, DirectVehicleInputCommand>) {
                const auto* type = gameplay_.archetype(entity->archetype);
                if (!entity->unitControl || entity->flight || !type ||
                    type->movement.turnRateDegrees <= 0 ||
                    entity->authority.directController != command.player ||
                    !std::isfinite(payload.throttle) || !std::isfinite(payload.steering) ||
                    std::abs(payload.throttle) > 1 || std::abs(payload.steering) > 1)
                    return;
                entity->unitControl.directInput = {payload.steering, payload.throttle};
                entity->unitControl.vehicleBrake = payload.brake;
                entity->unitControl.running = false;
            } else if constexpr (std::is_same_v<Type, DirectUnitInputCommand>) {
                if (entity->unitControl && entity->authority.directController == command.player) {
                    const auto* movementType = gameplay_.archetype(entity->archetype);
                    if (!entity->flight && movementType && movementType->movement.turnRateDegrees > 0)
                        return; // Vehicles use independent throttle/steering, not a world direction.
                    if (entity->battery &&
                        (entity->battery.charge <= 0.0F || entity->battery.returningToCharge)) {
                        if (!entity->battery.returningToCharge)
                            beginRecharge(*entity);
                        entity->unitControl.directInput = {0.0F, 0.0F};
                        entity->unitControl.running = false;
                        return;
                    }
                    entity->unitControl.directInput = payload.movement;
                    entity->unitControl.running = payload.running;
                    const auto* type = gameplay_.archetype(entity->archetype);
                    if (!type || type->movement.turnRateDegrees <= 0)
                        entity->transform.rotationDegrees.y = payload.facingDegrees;
                    if (glm::length(entity->unitControl.directInput) > 1.0F) {
                        entity->unitControl.directInput =
                            glm::normalize(entity->unitControl.directInput);
                    }
                }
            } else if constexpr (std::is_same_v<Type, SetRallyPointCommand>) {
                if (!gameplay_.producesUnits(*entity))
                    return;
                if (payload.position &&
                    (!std::isfinite(payload.position->x) || !std::isfinite(payload.position->y) ||
                     !MapArea{mapChunksPerSide_}.contains(
                         *payload.position, gameplay_.matchRules().terrainEdgeMargin)))
                    return;
                entity->production.rallyPoint = payload.position;
            } else if constexpr (std::is_same_v<Type, TacticalOrderCommand>) {
                OrderFeedback feedback{command.player};
                feedback.record(issueTacticalOrder(*entity, payload.order, payload.queued));
                orderFeedback_.push_back(feedback);
            } else if constexpr (std::is_same_v<Type, SetCombatStanceCommand>) {
                if (entity->unitControl && primaryWeapon(gameplay_, *entity) &&
                    static_cast<unsigned>(payload.stance) <= static_cast<unsigned>(CombatStance::holdFire))
                    entity->unitControl.combatStance = payload.stance;
            } else if constexpr (std::is_same_v<Type, MoveUnitCommand>) {
                issueTacticalOrder(*entity, {TacticalOrderKind::move, payload.destination}, false);
            } else if constexpr (std::is_same_v<Type, GatherResourceCommand>) {
                Entity* resource = world_.findEntity(payload.resource);
                if (entity->battery && entity->battery.charge <= 0.0F) {
                    beginRecharge(*entity);
                    return;
                }
                if (entity->unitControl && entity->gatherer && resource && resource->resource &&
                    resource->resource.remaining > 0 &&
                    (!entity->battery || !entity->battery.returningToCharge)) {
                    if (entity->gatherer.carriedAmount > 0.0F &&
                        entity->gatherer.carriedResource != resource->resource.type)
                        return;
                    if (payload.processor != 0) {
                        const Entity* processor = world_.findEntity(payload.processor);
                        if (!processor || processor->authority.owner != command.player ||
                            !processor->processor || !isOperational(*processor) ||
                            !gameplay_.acceptsResource(
                                BuildingArchetypeId{processor->archetype.value},
                                ResourceId{resource->resource.type}))
                            return;
                    }
                    const float reach = interactionRange(gameplay_, *entity, "gather");
                    if (boundaryClearance(gameplay_, *entity, *resource) > reach &&
                        navigation_.findPath(terrain_, world_, entity->transform.position,
                            NavigationGoalRegion{spatialShape(gameplay_, *resource), reach,
                                {entity->transform.position.x, entity->transform.position.z},
                                resource->id, entity->id},
                            collisionRadius(gameplay_, entity->archetype), entity->id,
                            navigationProfile(gameplay_, *entity)).empty()) {
                        resourceEvents_.push_back({ResourceEventKind::sourceInaccessible, tick_,
                                                   command.player, entity->id, resource->id,
                                                   resource->resource.type, 0.0F});
                        return;
                    }
                    entity->unitControl.tacticalOrder.reset();
                    entity->unitControl.orderQueue.clear();
                    entity->unitControl.tacticalEngaged = false;
                    entity->unitControl.returningToAnchor = false;
                    entity->unitControl.order = UnitOrderKind::gather;
                    entity->unitControl.orderTarget = resource->id;
                    entity->unitControl.constructionQueue.clear();
                    entity->gatherer.sourceTarget = resource->id;
                    entity->gatherer.preferredProcessor = payload.processor;
                    if (payload.processor != 0) {
                        const Entity* processor = world_.findEntity(payload.processor);
                        if (const auto* conversion = gameplay_.conversionFor(
                                BuildingArchetypeId{processor->archetype.value},
                                ResourceId{resource->resource.type}))
                            entity->gatherer.preferredOutput = conversion->output.value;
                    }
                    entity->gatherer.deliveryTarget = 0;
                    entity->gatherer.repeatGathering = true;
                    entity->gatherer.waitingForProcessor = false;
                    entity->unitControl.strategicDestination = resource->transform.position;
                    entity->unitControl.hasStrategicDestination = true;
                    entity->transient.navigationPath.clear();
                    resourceEvents_.push_back({ResourceEventKind::gatheringStarted, tick_,
                                               command.player, entity->id, resource->id,
                                               resource->resource.type, 0.0F});
                }
            } else if constexpr (std::is_same_v<Type, DeliverResourceCommand>) {
                Entity* processor = world_.findEntity(payload.processor);
                if (!entity->unitControl || !entity->gatherer ||
                    entity->gatherer.carriedAmount <= 0.0F || !processor ||
                    processor->authority.owner != command.player || !processor->processor ||
                    !isOperational(*processor) ||
                    !gameplay_.acceptsResource(BuildingArchetypeId{processor->archetype.value},
                                               ResourceId{entity->gatherer.carriedResource}))
                    return;
                entity->unitControl.tacticalOrder.reset();
                entity->unitControl.orderQueue.clear();
                entity->unitControl.tacticalEngaged = false;
                entity->unitControl.returningToAnchor = false;
                entity->unitControl.constructionQueue.clear();
                entity->gatherer.preferredProcessor = processor->id;
                if (const auto* conversion = gameplay_.conversionFor(
                        BuildingArchetypeId{processor->archetype.value},
                        ResourceId{entity->gatherer.carriedResource}))
                    entity->gatherer.preferredOutput = conversion->output.value;
                entity->gatherer.deliveryTarget = processor->id;
                entity->gatherer.waitingForProcessor = false;
                entity->unitControl.order = UnitOrderKind::returnResources;
                entity->unitControl.orderTarget = entity->gatherer.sourceTarget;
                entity->unitControl.hasStrategicDestination = false;
                entity->transient.navigationPath.clear();
            } else if constexpr (std::is_same_v<Type, SetPreferredProcessorCommand>) {
                if (!entity->gatherer)
                    return;
                if (payload.processor != 0) {
                    const Entity* processor = world_.findEntity(payload.processor);
                    if (!processor || processor->authority.owner != command.player ||
                        !processor->processor || !isOperational(*processor))
                        return;
                }
                entity->gatherer.preferredProcessor = payload.processor;
                entity->gatherer.deliveryTarget = 0;
            } else if constexpr (std::is_same_v<Type, SetDeliveryOutputCommand>) {
                if (!entity->gatherer || payload.output.empty())
                    return;
                const std::string input = !entity->gatherer.carriedResource.empty()
                    ? entity->gatherer.carriedResource
                    : [&]() {
                        const Entity* source = world_.findEntity(entity->gatherer.sourceTarget);
                        return source && source->resource ? source->resource.type : std::string{};
                    }();
                if (input != "synthetic")
                    return;
                bool validRoute = false;
                for (const Entity& candidate : world_.entities()) {
                    if (candidate.authority.owner != command.player || !candidate.processor)
                        continue;
                    const auto* conversion = gameplay_.conversionFor(
                        BuildingArchetypeId{candidate.archetype.value}, ResourceId{input});
                    if (conversion && conversion->output.value == payload.output) {
                        validRoute = true;
                        break;
                    }
                }
                if (!validRoute)
                    return;
                entity->gatherer.preferredOutput = payload.output;
                entity->gatherer.preferredProcessor = 0;
                entity->gatherer.deliveryTarget = 0;
            } else if constexpr (std::is_same_v<Type, ConnectPowerCommand>) {
                const PowerFailureReason failure = powerGridSystem_.connect(
                    world_, command.player, entity->id, payload.target);
                if (failure != PowerFailureReason::none) {
                    powerEvents_.push_back({PowerEventKind::commandRejected, tick_, command.player,
                                            entity->id, payload.target, 0, failure});
                    return;
                }
                powerEvents_.push_back({PowerEventKind::connectionCreated, tick_, command.player,
                                        entity->id, payload.target, 0});
            } else if constexpr (std::is_same_v<Type, DisconnectPowerCommand>) {
                const PowerFailureReason failure = powerGridSystem_.disconnect(
                    world_, command.player, entity->id, payload.target);
                if (failure != PowerFailureReason::none) {
                    powerEvents_.push_back({PowerEventKind::commandRejected, tick_, command.player,
                                            entity->id, payload.target, 0, failure});
                    return;
                }
                powerEvents_.push_back({PowerEventKind::connectionRemoved, tick_, command.player,
                                        entity->id, payload.target, 0});
            } else if constexpr (std::is_same_v<Type, SetPowerPriorityCommand>) {
                if (entity->power)
                    entity->power.priority = payload.priority;
            } else if constexpr (std::is_same_v<Type, SetPowerEnabledCommand>) {
                if (entity->power && entity->power.enabled != payload.enabled) {
                    entity->power.enabled = payload.enabled;
                    powerGridSystem_.markDirty(command.player);
                }
            } else if constexpr (std::is_same_v<Type, SetPowerDischargeEnabledCommand>) {
                if (entity->power && entity->power.storageCapacity > 0.0F)
                    entity->power.dischargeEnabled = payload.enabled;
            } else if constexpr (std::is_same_v<Type, SetPowerConsumptionEnabledCommand>) {
                if (entity->power)
                    entity->power.consumptionEnabled = payload.enabled;
            } else if constexpr (std::is_same_v<Type, SetPowerOutputEnabledCommand>) {
                if (entity->power)
                    entity->power.outputEnabled = payload.enabled;
            } else if constexpr (std::is_same_v<Type, AttackEntityCommand>) {
                issueTacticalOrder(*entity, {TacticalOrderKind::attack, {}, payload.target}, false);
            } else if constexpr (std::is_same_v<Type, StartRecipeCommand>) {
                if (!canStartRecipe(command.player, entity->id, payload.recipeId))
                    return;
                Player* player = players_.find(command.player);
                const RecipeDefinition* recipe = gameplay_.recipe(payload.recipeId);
                if (player && recipe && (recipe->product.kind == RecipeProductKind::unit ||
                                         recipe->product.kind == RecipeProductKind::resource)) {
                    for (const auto& [resource, amount] : recipe->cost)
                        player->resources[resource] -= amount;
                    const float duration =
                        gameplay_.productionDuration(player->countryId,
                                                     player->specializationId,
                                                     entity->archetype.value,
                                                     recipe->product.id,
                                                     entity->production.productionSpeedMultiplier);
                    ProductionOrder order;
                    order.kind = recipe->product.kind == RecipeProductKind::resource
                                     ? ProductionKind::processResource
                                     : ProductionKind::trainCharacter;
                    order.recipeId = recipe->id;
                    order.productId = recipe->product.id;
                    if (const EntityArchetype* product = gameplay_.archetype(recipe->product.id))
                        order.iconId = gameplay_.presentationIcon(
                            PresentationId{product->presentation});
                    else if (recipe->product.kind == RecipeProductKind::resource)
                        order.iconId = "resource_" + recipe->product.id;
                    order.amount = recipe->product.amount;
                    order.durationTicks = static_cast<std::uint32_t>(
                        std::max(1.0, std::ceil(duration / fixedTickSeconds)));
                    order.remainingTicks = order.durationTicks;
                    order.reservedCosts.insert(recipe->cost.begin(), recipe->cost.end());
                    entity->production.queue.push_back(std::move(order));
                }
            } else if constexpr (std::is_same_v<Type, PlaceBuildingCommand>) {
                const auto reject = [&](PlacementFailure reason,
                                        TerrainPlacementFailure terrain =
                                            TerrainPlacementFailure::none) {
                    placementEvents_.push_back(
                        {command.player, command.sequence, 0, reason, terrain});
                };
                const auto plan = planBuildingPlacement(command.player, payload);
                if (!plan.valid()) {
                    reject(plan.failure, plan.terrain.failure);
                    return;
                }
                Player* player = players_.find(command.player);
                const RecipeDefinition* recipe = gameplay_.recipe(RecipeId{payload.buildingId});
                for (const auto& [resource, amount] : recipe->cost)
                    player->resources[resource] -= amount;
                vegetation_.clearWithin(plan.shape);
                Entity& building = world_.createEntity(recipe->product.id, recipe->product.id, command.player);
                placementEvents_.push_back({command.player, command.sequence, building.id});
                gameplay_.initializeEntity(building);
                building.transform.position = {payload.position.x, 0.0F, payload.position.z};
                TerrainFoundation foundation = plan.foundation;
                foundation.sourceEntity = building.id;
                building.transform.rotationDegrees.y =
                    std::remainder(payload.rotationDegrees, 360.F);
                foundation.influence = 0.0F;
                building.transform.rotationDegrees.x = -glm::degrees(std::atan(foundation.gradient.y));
                building.transform.rotationDegrees.z = glm::degrees(std::atan(foundation.gradient.x));
                world_.foundations().push_back(foundation);
                terrain_.applyFoundation(foundation);
                if (foundation.levelsTerrain)
                    navigation_.refreshTerrainHeights(terrain_, &foundation);
                building.construction.emplace();
                building.construction.recipeId = recipe->id;
                building.construction.powerRequired = recipe->constructionPower;
                building.construction.state = BuildingLifecycleState::planned;
                if (building.health)
                    building.health.current = 0.0F;
                if (const EntityId connected = powerGridSystem_.connectNearestForPlacement(
                        world_, command.player, building.id); connected != 0)
                    powerEvents_.push_back({PowerEventKind::connectionCreated, tick_, command.player,
                                            building.id, connected, 0});
                std::vector<EntityId> builders = payload.builders;
                if (builders.empty())
                    builders.push_back(payload.entity);
                std::sort(builders.begin(), builders.end());
                builders.erase(std::unique(builders.begin(), builders.end()), builders.end());
                for (EntityId builderId : builders) {
                    Entity* builder = world_.findEntity(builderId);
                    if (!builder || builder->authority.owner != command.player ||
                        !builder->flight || !builder->battery || !builder->unitControl)
                        continue;
                    orderConstruction(*builder, building, payload.queueBuilders);
                }
            } else if constexpr (std::is_same_v<Type, ConstructCommand>) {
                Entity* building = world_.findEntity(payload.building);
                if (entity->unitControl && entity->flight && entity->battery && building &&
                    building->authority.owner == command.player && building->construction &&
                    !isOperational(*building))
                    orderConstruction(*entity, *building, payload.queued);
            } else if constexpr (std::is_same_v<Type, StopConstructionCommand>) {
                entity->unitControl.constructionQueue.clear();
                stopUnit(*entity);
            } else if constexpr (std::is_same_v<Type, CancelConstructionCommand>) {
                if (!entity->construction || isOperational(*entity))
                    return;
                const RecipeDefinition* recipe = gameplay_.recipe(RecipeId{entity->construction.recipeId});
                Player* player = players_.find(command.player);
                if (recipe && player) {
                    for (const auto& [resource, amount] : recipe->cost)
                        player->resources[resource] += amount;
                }
                const EntityId cancelled = entity->id;
                for (Entity& builder : world_.entities()) {
                    std::erase(builder.unitControl.constructionQueue, cancelled);
                    if (builder.battery.hasSuspendedOrder &&
                        builder.battery.suspendedTarget == cancelled) {
                        builder.battery.hasSuspendedOrder = false;
                        builder.battery.suspendedOrder = UnitOrderKind::idle;
                        builder.battery.suspendedTarget = 0;
                    }
                    if (builder.unitControl && builder.unitControl.orderTarget == cancelled) {
                        builder.unitControl.order = UnitOrderKind::idle;
                        builder.unitControl.orderTarget = 0;
                        builder.unitControl.hasStrategicDestination = false;
                    }
                }
                std::erase_if(world_.foundations(), [cancelled](const TerrainFoundation& foundation) {
                    return foundation.sourceEntity == cancelled;
                });
                terrain_.rebuildFoundations(world_.foundations());
                if (terrain_.mode() == TerrainMode::v2)
                    navigation_.refreshTerrainHeights(terrain_);
                if (entity->power)
                    powerGridSystem_.markDirty(entity->authority.owner);
                world_.destroyEntity(cancelled);
            } else if constexpr (std::is_same_v<Type, RepairCommand>) {
                const auto* repairType = gameplay_.archetype(entity->archetype);
                if (!repairType || !repairType->repair)
                    return;
                Entity* target = world_.findEntity(payload.target);
                if (entity->battery && entity->battery.charge <= 0.0F) {
                    beginRecharge(*entity);
                    return;
                }
                if (entity->flight && target && target->health && entity->battery &&
                    !entity->battery.returningToCharge) {
                    clearGatherLoop(*entity);
                    entity->unitControl.constructionQueue.clear();
                    entity->unitControl.tacticalOrder.reset();
                    entity->unitControl.orderQueue.clear();
                    entity->unitControl.tacticalEngaged = false;
                    entity->unitControl.returningToAnchor = false;
                    entity->unitControl.order = UnitOrderKind::repair;
                    entity->unitControl.orderTarget = target->id;
                    entity->unitControl.strategicDestination = target->transform.position;
                    entity->unitControl.hasStrategicDestination = true;
                }
            } else if constexpr (std::is_same_v<Type, StartUpgradeCommand>) {
                if (!canStartUpgrade(command.player, entity->id, payload.upgradeId))
                    return;
                const UpgradeDefinition* upgrade = gameplay_.upgrade(payload.upgradeId);
                Player* player = players_.find(command.player);
                const RecipeDefinition* recipe = gameplay_.recipe(RecipeId{upgrade->researchRecipe});
                for (const auto& [resource, amount] : recipe->cost)
                    player->resources[resource] -= amount;
                ProductionOrder order;
                order.kind = ProductionKind::improveTraining;
                order.recipeId = recipe->id;
                order.upgradeId = payload.upgradeId;
                order.iconId = upgrade->icon;
                order.durationTicks = recipe->durationTicks;
                order.remainingTicks = order.durationTicks;
                order.reservedCosts.insert(recipe->cost.begin(), recipe->cost.end());
                entity->production.queue.push_back(std::move(order));
            } else if constexpr (std::is_same_v<Type, CancelProductionCommand>) {
                if (!entity->production || payload.queueIndex >= entity->production.queue.size())
                    return;
                auto order = entity->production.queue.begin() + payload.queueIndex;
                if (Player* player = players_.find(command.player))
                    for (const auto& [resource, amount] : order->reservedCosts)
                        player->resources[resource] += amount;
                entity->production.queue.erase(order);
            } else if constexpr (std::is_same_v<Type, RechargeCommand>) {
                if (entity->flight && entity->battery && entity->unitControl)
                    beginRecharge(*entity);
            } else if constexpr (std::is_same_v<Type, StopUnitCommand>) {
                entity->unitControl.constructionQueue.clear();
                stopUnit(*entity);
            }
        },
        command.payload);
}

OrderOutcome GameSession::issueTacticalOrder(Entity& entity, TacticalOrder order, bool queued) {
    if (!canReceiveTacticalOrder(gameplay_, entity, entity.authority.owner, order.kind)) return OrderOutcome::ineligible;
    if (!std::isfinite(order.destination.x) || !std::isfinite(order.destination.y) ||
        !std::isfinite(order.destination.z) ||
        (order.facingDegrees && (!std::isfinite(*order.facingDegrees) || std::abs(*order.facingDegrees)>360))) return OrderOutcome::invalidTarget;
    if (order.kind == TacticalOrderKind::attack) {
        const auto* target = world_.findEntity(order.target);
        if (!target || !validCombatTarget(gameplay_, players_, entity, *target) ||
            !combatTargetVisible(players_, entity, *target, mapChunksPerSide_)) return OrderOutcome::invalidTarget;
    }
    if (order.kind == TacticalOrderKind::move || order.kind == TacticalOrderKind::attackMove) {
        if (!MapArea{mapChunksPerSide_}.contains({order.destination.x, order.destination.z},
                                               gameplay_.matchRules().terrainEdgeMargin)) return OrderOutcome::unreachable;
    }
    if (queued) {
        if (entity.unitControl.orderQueue.size() >= 128) return OrderOutcome::queueFull;
        entity.unitControl.orderQueue.push_back(order);
        return OrderOutcome::queued;
    }
    if ((order.kind == TacticalOrderKind::move || order.kind == TacticalOrderKind::attackMove) &&
        entity.battery && (entity.battery.returningToCharge || entity.battery.charge <= 0)) {
        if (!entity.battery.returningToCharge) beginRecharge(entity);
        return OrderOutcome::unavailable;
    }
    std::optional<std::vector<glm::vec3>> path;
    if (order.kind == TacticalOrderKind::move || order.kind == TacticalOrderKind::attackMove) {
        path = planMovePath(entity, order.destination, order.facingDegrees.has_value());
        if (path->empty()) return OrderOutcome::unreachable;
    }
    stopUnit(entity);
    entity.unitControl.constructionQueue.clear();
    return beginTacticalOrder(entity, order, std::move(path)) ? OrderOutcome::accepted : OrderOutcome::invalidTarget;
}

std::vector<glm::vec3> GameSession::planMovePath(const Entity& entity, glm::vec3 destination, bool exactArrival) {
    auto path = exactArrival
        ? navigation_.findPath(terrain_, world_, entity.transform.position, destination,
                              entity.flight ? 0.F : collisionRadius(gameplay_, entity.archetype),
                              entity.id, navigationProfile(gameplay_, entity))
        : findUnitArrivalPath(navigation_, world_, terrain_, gameplay_, mapChunksPerSide_, entity, destination);
    // Navigation may return a nearest reachable point. An assigned formation slot must
    // actually be reached; otherwise keep that member's previous order.
    if (exactArrival && !path.empty() &&
        glm::length(glm::vec2{path.back().x-destination.x,path.back().z-destination.z}) > .25F)
        path.clear();
    return path;
}

bool GameSession::beginTacticalOrder(Entity& entity, const TacticalOrder& order,
                                   std::optional<std::vector<glm::vec3>> preparedPath) {
    auto& unit = entity.unitControl;
    entity.transient.rejectedAutomaticTarget = 0;
    if (order.kind == TacticalOrderKind::attack) {
        const auto* target = world_.findEntity(order.target);
        // A queued target can die or disappear before its turn. Do not reveal its location.
        if (!target || !validCombatTarget(gameplay_, players_, entity, *target) ||
            !combatTargetVisible(players_, entity, *target, mapChunksPerSide_)) return false;
        unit.order = UnitOrderKind::attack;
        unit.orderTarget = order.target;
        entity.combat.lastSeenTarget = glm::vec2{target->transform.position.x, target->transform.position.z};
    } else if (order.kind == TacticalOrderKind::hold) {
        unit.order = UnitOrderKind::holdPosition;
        unit.hasStrategicDestination = false;
    } else {
        if (!orderMove(entity, order.destination, order.facingDegrees.has_value(), std::move(preparedPath))) return false;
    }
    unit.tacticalOrder = order;
    unit.tacticalEngaged = false;
    unit.returningToAnchor = false;
    return true;
}

void GameSession::updateTacticalOrder(Entity& entity, std::vector<EntityId>& destroyed) {
    auto& unit = entity.unitControl;
    if (entity.authority.directController != 0 ||
        (entity.battery && (entity.battery.returningToCharge || entity.battery.charge <= 0))) return;
    const bool attackMove = unit.tacticalOrder && unit.tacticalOrder->kind == TacticalOrderKind::attackMove;
    const bool aggressive = unit.combatStance == CombatStance::aggressive;
    const bool automaticFire = unit.combatStance != CombatStance::holdFire;
    const auto* weapon = primaryWeapon(gameplay_, entity);
    const float range = weapon ? stat(entity, GameplayStat::attackRange) : 0;
    const float leash = range * gameplay_.matchRules().aggressivePursuitRangeMultiplier;
    if (entity.transient.rejectedAutomaticTarget != 0) {
        const auto* rejected = world_.findEntity(entity.transient.rejectedAutomaticTarget);
        if (!rejected || !validCombatTarget(gameplay_, players_, entity, *rejected) ||
            !combatTargetVisible(players_, entity, *rejected, mapChunksPerSide_) ||
            boundaryClearance(gameplay_, entity, *rejected) > range)
            entity.transient.rejectedAutomaticTarget = 0;
    }
    if (unit.tacticalEngaged) {
        const auto* target = world_.findEntity(unit.orderTarget);
        const auto anchor = unit.engagementAnchor;
        if (!weapon || !automaticFire || (!attackMove && !unit.orderQueue.empty()) ||
            unit.order != UnitOrderKind::attack || !target ||
            !validCombatTarget(gameplay_, players_, entity, *target) ||
            !combatTargetVisible(players_, entity, *target, mapChunksPerSide_) ||
            (!aggressive && (boundaryClearance(gameplay_, entity, *target) > range ||
                !clearFiringLine(world_, terrain_, gameplay_, entity, *target, *weapon))) ||
            glm::length(glm::vec2{target->transform.position.x-anchor.x, target->transform.position.z-anchor.z}) > leash ||
            glm::length(glm::vec2{entity.transform.position.x-anchor.x, entity.transform.position.z-anchor.z}) > leash) {
            stopUnit(entity, false);
            unit.tacticalEngaged = false;
            if (attackMove) {
                orderMove(entity, unit.tacticalOrder->destination, unit.tacticalOrder->facingDegrees.has_value());
            } else if (unit.orderQueue.empty()) {
                // The engagement origin is fixed, never advanced by a retreating target.
                orderMove(entity, anchor, true);
                unit.returningToAnchor = unit.order == UnitOrderKind::move;
            }
        }
    }
    const bool hold = unit.order == UnitOrderKind::holdPosition;
    const bool idle = unit.order == UnitOrderKind::idle && !unit.tacticalOrder &&
                      unit.orderQueue.empty() && unit.constructionQueue.empty() && !unit.returningToAnchor;
    if (weapon && automaticFire &&
        (hold || idle || (attackMove && !unit.tacticalEngaged && unit.order != UnitOrderKind::idle))) {
        const bool stationary = hold || (!aggressive && idle);
        const auto eligible = [&](const Entity& target) {
            return validCombatTarget(gameplay_, players_, entity, target) &&
                   entity.transient.rejectedAutomaticTarget != target.id &&
                   combatTargetVisible(players_, entity, target, mapChunksPerSide_) &&
                   boundaryClearance(gameplay_, entity, target) <= range &&
                   ((aggressive && !hold) || clearFiringLine(world_, terrain_, gameplay_, entity, target, *weapon));
        };
        const Entity* selected = nullptr;
        float nearest = std::numeric_limits<float>::infinity();
        // Idle scans are staggered; retained targets still aim/fire every tick.
        if (idle) {
            const auto* retained = world_.findEntity(unit.orderTarget);
            if (retained && eligible(*retained)) selected = retained;
        }
        if (!selected && (!idle || tick_ % gameplay_.matchRules().combatAcquisitionIntervalTicks ==
                                 entity.id % gameplay_.matchRules().combatAcquisitionIntervalTicks)) {
            for (const auto& target : world_.entities()) {
                if (!eligible(target)) continue;
                const float distance = boundaryClearance(gameplay_, entity, target);
                if (distance < nearest || (distance == nearest && selected && target.id < selected->id)) {
                    selected = &target; nearest = distance;
                }
            }
        }
        if (selected) {
            unit.orderTarget = selected->id;
            if (stationary) {
                const float error = aimWeapon(entity, terrain_, *weapon, combatAimPoint(gameplay_, terrain_, *selected), static_cast<float>(fixedTickSeconds));
                if (error <= 1 && entity.combat.cooldownRemaining <= .00001F)
                    fireWeapon(entity, world_.findEntity(selected->id), destroyed);
            } else {
                unit.tacticalEngaged = true;
                unit.engagementAnchor = entity.transform.position;
                entity.combat.lastSeenTarget = glm::vec2{selected->transform.position.x, selected->transform.position.z};
                unit.order = UnitOrderKind::attack;
                unit.hasStrategicDestination = false;
                entity.transient.navigationPath.clear();
                entity.transient.navigationGoalEntity = 0;
            }
        } else if (stationary) unit.orderTarget = 0;
    }
    if (!automaticFire && (hold || idle)) unit.orderTarget = 0;
    if (unit.order == UnitOrderKind::idle && unit.tacticalOrder && unit.tacticalOrder->facingDegrees) {
        const auto* type=gameplay_.archetype(entity.archetype);
        const float rate=type && !entity.flight ? type->movement.turnRateDegrees : 0;
        const float facing=*unit.tacticalOrder->facingDegrees;
        float error=turnToward(entity,facing,rate,static_cast<float>(fixedTickSeconds));
        if (weapon && weapon->turretTurnRateDegrees>0) {
            const float angle=glm::radians(facing);
            auto aim=entity.transform.position;
            aim.y+=terrain_.entityBaseHeight(entity.id,aim.x,aim.z)+weapon->muzzleHeight;
            aim.x+=std::sin(angle)*50; aim.z+=std::cos(angle)*50;
            error=std::max(error,aimWeapon(entity,terrain_,*weapon,aim,static_cast<float>(fixedTickSeconds)));
        }
        if (error>.5F) return; // Queued orders wait for hull and turret arrival facing.
    }
    if (unit.order == UnitOrderKind::idle) {
        unit.returningToAnchor = false;
        unit.tacticalOrder.reset();
        unit.tacticalEngaged = false;
        // Failed or obsolete queued orders are skipped, with a fixed queue-size bound.
        while (!unit.orderQueue.empty()) {
            const auto next = unit.orderQueue.front();
            unit.orderQueue.pop_front();
            entity.transient.navigationPath.clear();
            entity.transient.navigationWaypoint = 0;
            entity.transient.navigationGoalEntity = 0;
            if (beginTacticalOrder(entity, next) && unit.order != UnitOrderKind::idle) break;
            OrderFeedback feedback{entity.authority.owner};
            feedback.record(OrderOutcome::unreachable);
            orderFeedback_.push_back(feedback);
            unit.tacticalOrder.reset();
        }
    }
}

bool GameSession::orderMove(Entity& entity, glm::vec3 destination, bool exactArrival,
                            std::optional<std::vector<glm::vec3>> preparedPath) {
    if (!entity.unitControl)
        return false;
    if (entity.battery && (entity.battery.charge <= 0.0F || entity.battery.returningToCharge)) {
        if (!entity.battery.returningToCharge)
            beginRecharge(entity);
        return false;
    }
    clearGatherLoop(entity);
    if (entity.combat) entity.combat.lastSeenTarget.reset();
    entity.transient.firingLineBlocked=false;
    entity.unitControl.constructionQueue.clear();
    entity.unitControl.order = UnitOrderKind::move;
    entity.unitControl.orderTarget = 0;
    entity.unitControl.strategicDestination = destination;
    entity.unitControl.hasStrategicDestination = true;
    entity.transient.navigationPath = preparedPath ? std::move(*preparedPath)
        : planMovePath(entity, destination, exactArrival);
    entity.transient.navigationWaypoint = 0;
    if (!entity.transient.navigationPath.empty()) {
        entity.unitControl.strategicDestination = entity.transient.navigationPath.back();
        entity.transient.navigationRetrySeconds = 0.0F;
    } else {
        entity.unitControl.hasStrategicDestination = false;
        entity.unitControl.order = UnitOrderKind::idle;
        entity.transient.navigationRetrySeconds = 0.0F;
    }
    return entity.unitControl.hasStrategicDestination;
}

bool GameSession::seekFiringPosition(Entity& actor, const Entity& target, float range) {
    if (actor.unitControl.hasStrategicDestination && actor.transient.navigationGoalEntity == 0)
        return true;
    const auto* weapon = primaryWeapon(gameplay_, actor);
    if (!weapon)
        return false;
    const glm::vec2 center{target.transform.position.x, target.transform.position.z};
    const glm::vec2 origin{actor.transform.position.x, actor.transform.position.z};
    const float radius = collisionRadius(gameplay_, actor.archetype);
    const float distance = radius + collisionRadius(gameplay_, target.archetype) + range * .7F;
    const float base = std::atan2(origin.y - center.y, origin.x - center.x);
    Entity candidate = actor;
    // Sweep outward from the unit's current side in small angular steps; only then
    // consider the far side of the target.
    for (int index = 0; index < 16; ++index) {
        const int offset = index % 2 ? (index + 1) / 2 : -index / 2;
        const float angle = base + offset * glm::two_pi<float>() / 16;
        const auto point = center + glm::vec2{std::cos(angle), std::sin(angle)} * distance;
        if (!MapArea{mapChunksPerSide_}.contains(
                point, radius + gameplay_.matchRules().terrainEdgeMargin) ||
            overlapsObject(world_, gameplay_, point, radius, actor.id) ||
            firingDestinationReserved(world_, gameplay_, actor, point) ||
            terrain_.movementCostAt(
                point.x, point.y, navigationProfile(gameplay_, actor).domains) <= 0)
            continue;
        candidate.transform.position = {point.x, actor.transform.position.y, point.y};
        if (actor.unitControl.tacticalEngaged &&
            glm::length(point - glm::vec2{actor.unitControl.engagementAnchor.x, actor.unitControl.engagementAnchor.z}) >
                range * gameplay_.matchRules().aggressivePursuitRangeMultiplier)
            continue;
        if (boundaryClearance(gameplay_, candidate, target) > range ||
            !clearFiringLine(world_, terrain_, gameplay_, candidate, target, *weapon))
            continue;
        auto path = navigation_.findPath(terrain_, world_,
                                         actor.transform.position,
                                         candidate.transform.position,
                                         radius,
                                         actor.id,
                                         navigationProfile(gameplay_, actor));
        if (path.empty())
            continue;
        candidate.transform.position = path.back();
        if (boundaryClearance(gameplay_, candidate, target) > range ||
            !clearFiringLine(world_, terrain_, gameplay_, candidate, target, *weapon))
            continue;
        actor.unitControl.strategicDestination = path.back();
        actor.unitControl.hasStrategicDestination = true;
        actor.transient.navigationPath = std::move(path);
        actor.transient.navigationWaypoint = 0;
        actor.transient.navigationGoalEntity = 0;
        return true;
    }
    actor.unitControl.hasStrategicDestination = false;
    actor.transient.navigationPath.clear();
    actor.transient.navigationWaypoint = 0;
    actor.transient.navigationRetrySeconds = 0.0F;
    return false;
}

void GameSession::updateAttack(Entity& actor, std::vector<EntityId>& destroyed) {
    auto* target = world_.findEntity(actor.unitControl.orderTarget);
    if (!target) {
        stopUnit(actor, false);
        return;
    }
    if (!combatTargetVisible(players_, actor, *target, mapChunksPerSide_)) {
        const auto last = actor.combat.lastSeenTarget;
        if (last)
            orderMove(actor, {last->x, 0, last->y});
        else
            stopUnit(actor, false);
        return;
    }
    if (!validCombatTarget(gameplay_, players_, actor, *target)) {
        stopUnit(actor, false);
        return;
    }
    actor.combat.lastSeenTarget =
        glm::vec2{target->transform.position.x, target->transform.position.z};
    const auto abandonUnavailableAttack = [&]() {
        actor.transient.rejectedAutomaticTarget = target->id;
        if (actor.unitControl.tacticalEngaged && actor.unitControl.tacticalOrder &&
            actor.unitControl.tacticalOrder->kind == TacticalOrderKind::attackMove) {
            const TacticalOrder original = *actor.unitControl.tacticalOrder;
            stopUnit(actor, false);
            actor.unitControl.tacticalEngaged = false;
            orderMove(actor, original.destination, original.facingDegrees.has_value());
        } else {
            if (actor.unitControl.tacticalOrder &&
                actor.unitControl.tacticalOrder->kind == TacticalOrderKind::attack) {
                OrderFeedback feedback{actor.authority.owner};
                feedback.record(OrderOutcome::unreachable);
                orderFeedback_.push_back(feedback);
            }
            stopUnit(actor, false);
            actor.unitControl.tacticalEngaged = false;
        }
    };
    const auto* weapon = primaryWeapon(gameplay_, actor);
    const float aimError = aimWeapon(actor,
                                     terrain_,
                                     *weapon,
                                     combatAimPoint(gameplay_, terrain_, *target),
                                     static_cast<float>(fixedTickSeconds));
    const float range = stat(actor, GameplayStat::attackRange);
    actor.transient.firingLineBlocked = false;
    if (actor.unitControl.tacticalEngaged && actor.unitControl.combatStance != CombatStance::aggressive &&
        (boundaryClearance(gameplay_, actor, *target) > range ||
         !clearFiringLine(world_, terrain_, gameplay_, actor, *target, *weapon))) {
        stopUnit(actor, false);
        return;
    }
    if (boundaryClearance(gameplay_, actor, *target) > range) {
        // A route around cover may briefly leave weapon range. Finish that route rather
        // than replacing it with an approach to the same blocked edge of the range ring.
        if (!(actor.unitControl.hasStrategicDestination &&
              actor.transient.navigationGoalEntity == 0))
            routeToInteraction(gameplay_, actor, *target, range);
        if (actor.unitControl.hasStrategicDestination &&
            firingDestinationReserved(world_, gameplay_, actor,
                {actor.unitControl.strategicDestination.x, actor.unitControl.strategicDestination.z})) {
            actor.unitControl.hasStrategicDestination = false;
            actor.transient.navigationPath.clear();
            actor.transient.navigationWaypoint = 0;
            actor.transient.navigationGoalEntity = 0;
            if (!seekFiringPosition(actor, *target, range)) abandonUnavailableAttack();
        }
        if (actor.unitControl.tacticalEngaged &&
            glm::length(glm::vec2{actor.unitControl.strategicDestination.x - actor.unitControl.engagementAnchor.x,
                                  actor.unitControl.strategicDestination.z - actor.unitControl.engagementAnchor.z}) >
                range * gameplay_.matchRules().aggressivePursuitRangeMultiplier)
            stopUnit(actor, false);
        return;
    }
    if (!clearFiringLine(world_, terrain_, gameplay_, actor, *target, *weapon)) {
        actor.transient.firingLineBlocked = true;
        if (!seekFiringPosition(actor, *target, range)) abandonUnavailableAttack();
        return;
    }
    actor.unitControl.hasStrategicDestination = false;
    actor.transient.navigationPath.clear();
    actor.transient.navigationWaypoint = 0;
    actor.transient.navigationGoalEntity = 0;
    if (aimError > 1 || actor.combat.cooldownRemaining > .00001F)
        return;
    fireWeapon(actor, target, destroyed);
}

void GameSession::fireWeapon(Entity& actor, Entity* target, std::vector<EntityId>& destroyed) {
    const auto* weapon = primaryWeapon(gameplay_, actor);
    if (!weapon || actor.combat.cooldownRemaining > .00001F)
        return;
    actor.combat.cooldownRemaining =
        std::max(static_cast<float>(fixedTickSeconds), stat(actor, GameplayStat::attackCooldown));
    ++actor.combat.shotsFired;
    const bool hit = weaponHits(terrainSeed_, actor.id, actor.combat.shotsFired, weapon->accuracy);
    auto origin = combatMuzzle(terrain_, actor, *weapon);
    auto end = target ? combatAimPoint(gameplay_, terrain_, *target) : origin;
    bool impact = target != nullptr;
    if (!target) {
        auto direction = weaponDirection(actor, *weapon);
        if (!hit)
            direction = glm::normalize(direction + glm::vec3{.06F, .02F, -.04F});
        auto contact = traceWeapon(world_,
                                   terrain_,
                                   gameplay_,
                                   players_,
                                   actor,
                                   origin,
                                   direction,
                                   stat(actor, GameplayStat::attackRange),
                                   mapChunksPerSide_);
        // A long barrel can protrude through a narrow building. Check the short hull-to-
        // muzzle segment as well so manual fire cannot bypass cover behind the muzzle.
        auto breech = actor.transform.position;
        breech.y += terrain_.entityBaseHeight(actor.id, breech.x, breech.z) + weapon->muzzleHeight;
        const auto barrel = origin - breech;
        if (glm::length(barrel) > .001F) {
            const auto blocked = traceWeapon(world_,
                                             terrain_,
                                             gameplay_,
                                             players_,
                                             actor,
                                             breech,
                                             barrel,
                                             glm::length(barrel),
                                             mapChunksPerSide_);
            if (blocked.impact) {
                contact = blocked;
                origin = breech;
            }
        }
        end = contact.position;
        impact = contact.impact;
        target = world_.findEntity(contact.entity);
    } else if (!hit)
        end += glm::vec3{2, 0, -2};
    const bool damage = hit && target && validCombatTarget(gameplay_, players_, actor, *target) &&
                        combatTargetVisible(players_, actor, *target, mapChunksPerSide_);
    combatShots_.push_back({actor.id,
                            target ? target->id : 0,
                            actor.combat.shotsFired,
                            origin,
                            end,
                            damage,
                            false,
                            impact,
                            weapon->tags.contains("cannon")});
    if (!damage)
        return;
    target->health.current =
        std::max(0.F, target->health.current - stat(actor, GameplayStat::attackDamage));
    if (target->construction && target->health.current > 0 && isOperational(*target))
        target->construction.state = BuildingLifecycleState::damaged;
    if (target->health.current <= 0) {
        destroyed.push_back(target->id);
        combatShots_.back().destroyed = true;
        if (actor.authority.directController == 0 && actor.unitControl.order == UnitOrderKind::attack)
            stopUnit(actor, false);
    }
}

void GameSession::simulateTick() {
    while (!commands_.empty()) {
        apply(commands_.front());
        commands_.pop_front();
    }

    std::vector<EntityId> completedProducers;
    std::vector<EntityId> destroyed;
    bool foundationInfluenceChanged = false;
    powerGridSystem_.simulate(world_, players_, gameplay_, tick_, powerEvents_);
    for (Entity& entity : world_.entities()) {
        if (entity.combat)
            entity.combat.cooldownRemaining = std::max(
                0.F, entity.combat.cooldownRemaining - static_cast<float>(fixedTickSeconds));
        if (entity.kind == EntityKind::unit && entity.health && entity.health.current <= 0)
            continue;

        if (entity.resource && isOperational(entity)) {
            const EntityArchetype* type = gameplay_.archetype(entity.archetype);
            if (type && type->rawProductionPerTick > 0.0F && entity.power &&
                entity.power.state == PowerOperationalState::powered)
                entity.resource.remaining = std::min(
                    type->resourceCapacity, entity.resource.remaining + type->rawProductionPerTick);
        }
        if (entity.unitControl) {
            updateTacticalOrder(entity, destroyed);
            auto& unit = entity.unitControl;
            if (unit.order == UnitOrderKind::construct) {
                const auto* target = world_.findEntity(unit.orderTarget);
                if (!target || isOperational(*target) || !target->construction) {
                    unit.order = UnitOrderKind::idle;
                    unit.orderTarget = 0;
                    unit.hasStrategicDestination = false;
                }
            }
            while (unit.order == UnitOrderKind::idle && !unit.constructionQueue.empty()) {
                const auto next = unit.constructionQueue.front();
                unit.constructionQueue.pop_front();
                auto* target = world_.findEntity(next);
                if (target && target->authority.owner == entity.authority.owner &&
                    target->construction && !isOperational(*target) &&
                    target->construction.state != BuildingLifecycleState::destroyed)
                    orderConstruction(entity, *target, true);
            }
        }
        // Battery exhaustion is an authoritative recovery trigger even while the drone is idle.
        // Commands and movement also call beginRecharge immediately, but this guard closes every
        // remaining path that can consume the last unit of charge.
        if (entity.flight && entity.battery && entity.battery.charge <= 0.0F &&
            !entity.battery.returningToCharge)
            beginRecharge(entity);
        if (entity.flight && entity.battery && entity.battery.returningToCharge) {
            const Entity* chargerEntity = world_.findEntity(entity.battery.chargerTarget);
            const auto chargerDevice = [&](const Entity* candidate)
                -> const PowerDeviceDefinition* {
                if (!candidate || candidate->authority.owner != entity.authority.owner ||
                    !isOperational(*candidate)) return nullptr;
                const EntityArchetype* type = gameplay_.archetype(candidate->archetype);
                if (!type || !type->powerDevice) return nullptr;
                const PowerDeviceDefinition* device = gameplay_.powerDevice(*type->powerDevice);
                return device && device->tags.contains("charger") ? device : nullptr;
            };
            const auto poweredCharger = [&](const Entity* candidate) {
                const PowerDeviceDefinition* device = chargerDevice(candidate);
                return device && device->chargePerTick > 0.0F && candidate->power &&
                       candidate->power.enabled &&
                       candidate->power.state != PowerOperationalState::offline;
            };
            const auto chargerHasSlot = [&](const Entity& candidate,
                                            const PowerDeviceDefinition& device) {
                std::uint32_t reserved = 0;
                for (const Entity& other : world_.entities())
                    if (other.id != entity.id && other.battery &&
                        other.battery.returningToCharge &&
                        other.battery.chargerTarget == candidate.id)
                        ++reserved;
                return reserved < device.chargingSlots;
            };
            const auto reachableCharger = [&](const Entity& candidate) {
                const float range = interactionRange(gameplay_, entity, "charge");
                const MapArea map{mapChunksPerSide_};
                if (!map.contains({candidate.transform.position.x,
                                   candidate.transform.position.z},
                                  gameplay_.matchRules().terrainEdgeMargin))
                    return false;
                if (boundaryClearance(gameplay_, entity, candidate) <= range) return true;
                return !navigation_.findPath(terrain_, world_, entity.transform.position,
                    NavigationGoalRegion{spatialShape(gameplay_, candidate), range,
                                         {entity.transform.position.x,
                                          entity.transform.position.z},
                                         candidate.id, entity.id},
                    collisionRadius(gameplay_, entity.archetype), entity.id,
                    navigationProfile(gameplay_, entity)).empty();
            };
            const PowerDeviceDefinition* currentDevice = chargerDevice(chargerEntity);
            if (!poweredCharger(chargerEntity) || !currentDevice ||
                !chargerHasSlot(*chargerEntity, *currentDevice)) {
                chargerEntity = nullptr;
                float nearestDistance = std::numeric_limits<float>::max();
                bool foundPowered = false;
                bool foundAvailable = false;
                for (const Entity& candidate : world_.entities()) {
                    if (!poweredCharger(&candidate)) continue;
                    foundPowered = true;
                    const PowerDeviceDefinition* device = chargerDevice(&candidate);
                    if (!device || !chargerHasSlot(candidate, *device)) continue;
                    foundAvailable = true;
                    if (!reachableCharger(candidate)) continue;
                    const float distance = boundaryClearance(gameplay_, entity, candidate);
                    if (distance < nearestDistance ||
                        (distance == nearestDistance && chargerEntity && candidate.id < chargerEntity->id)) {
                        nearestDistance = distance;
                        chargerEntity = &candidate;
                    }
                }
                entity.battery.chargerTarget = chargerEntity ? chargerEntity->id : 0;
                if (!chargerEntity)
                    entity.battery.recoveryReason =
                        !foundPowered ? BatteryRecoveryReason::noCharger
                        : !foundAvailable ? BatteryRecoveryReason::chargersOccupied
                                          : BatteryRecoveryReason::noReachableCharger;
            }
            if (!chargerEntity) {
                entity.unitControl.order = UnitOrderKind::stranded;
                entity.unitControl.orderTarget = 0;
                entity.unitControl.hasStrategicDestination = false;
            } else {
                entity.battery.recoveryReason = BatteryRecoveryReason::none;
                const EntityArchetype* chargerType = gameplay_.archetype(chargerEntity->archetype);
                const PowerDeviceDefinition* charger =
                    gameplay_.powerDevice(*chargerType->powerDevice);
                const float chargeRange = interactionRange(gameplay_, entity, "charge");
                if (boundaryClearance(gameplay_, entity, *chargerEntity) <= chargeRange) {
                    entity.unitControl.order = UnitOrderKind::charging;
                    entity.unitControl.orderTarget = chargerEntity->id;
                    entity.unitControl.hasStrategicDestination = false;
                    const float powerRatio = chargerEntity->power->demand > 0.0F
                        ? std::clamp(chargerEntity->power->supplied /
                                         chargerEntity->power->demand, 0.0F, 1.0F)
                        : 1.0F;
                    entity.battery.charge = std::min(
                        entity.battery.capacity,
                        entity.battery.charge + charger->chargePerTick * powerRatio);
                    if (entity.battery.charge >= entity.battery.capacity)
                        finishRecharge(entity);
                } else {
                    entity.unitControl.order = UnitOrderKind::returningToCharge;
                    entity.unitControl.orderTarget = chargerEntity->id;
                    routeToInteraction(gameplay_, entity, *chargerEntity, chargeRange);
                }
            }
        }
        if (entity.production && isOperational(entity) && !entity.production.queue.empty()) {
            ProductionOrder& order = entity.production.queue.front();
            const bool awaitingDeployment = order.remainingTicks == 0;
            std::uint32_t progress = 1000;
            if (entity.power && (!entity.power.enabled || !entity.power.consumptionEnabled))
                progress = 0;
            else if (entity.power && entity.power.demand > 0.0F)
                progress = static_cast<std::uint32_t>(std::clamp(
                    std::lround(entity.power.supplied / entity.power.demand * 1000.0F), 0L, 1000L));
            if (!awaitingDeployment)
                entity.production.powerProgressPermille += progress;
            while (order.remainingTicks > 0 && entity.production.powerProgressPermille >= 1000) {
                --order.remainingTicks;
                entity.production.powerProgressPermille -= 1000;
            }
            if (order.remainingTicks == 0) {
                if (order.kind == ProductionKind::trainCharacter) {
                    // Retain the paid order until its units have actually been deployed.
                    // A map with no legal space retries without busy-scanning every tick.
                    if (!awaitingDeployment || tick_ % 15 == 0)
                        completedProducers.push_back(entity.id);
                } else if (order.kind == ProductionKind::processResource) {
                    if (Player* player = players_.find(entity.authority.owner))
                        player->resources[order.productId] += static_cast<float>(order.amount);
                } else if (order.kind == ProductionKind::upgradeBuilding) {
                    ++entity.buildingUpgrades.level;
                    const EntityArchetype* current = gameplay_.archetype(entity.archetype);
                    if (current && !current->upgradeTo.empty())
                        entity.archetype = EntityArchetypeId{current->upgradeTo};
                    entity.presentation = PresentationId{current->upgradeTo};
                    const float previousRatio = entity.health && entity.health.maximum > 0
                                                    ? entity.health.current / entity.health.maximum
                                                    : 1.0F;
                    const float maximum = stat(entity, GameplayStat::health);
                    if (entity.health && maximum > 0) {
                        entity.health.maximum = maximum;
                        entity.health.current = maximum * previousRatio;
                    }
                } else if (order.kind == ProductionKind::improveTraining) {
                    if (order.upgradeId.empty()) {
                        entity.production.productionSpeedMultiplier +=
                            stat(entity, GameplayStat::productionUpgradeAmount);
                        ++entity.production.productionSpeedUpgrades;
                    }
                    if (!order.upgradeId.empty()) {
                        if (!entity.upgrades)
                            entity.upgrades.emplace();
                        if (const UpgradeDefinition* upgrade = gameplay_.upgrade(order.upgradeId)) {
                            auto* player = players_.find(entity.authority.owner);
                            auto& levels =
                                upgrade->satelliteCoverage != SatelliteCoverage::none && player
                                    ? player->researchedUpgrades
                                    : entity.upgrades.levels;
                            auto& level = levels[order.upgradeId];
                            if (level < upgrade->maximumLevel)
                                ++level;
                        }
                        if (order.upgradeId == "building.town_center_level_2") {
                            entity.archetype = EntityArchetypeId{"town_center_level_2"};
                            entity.presentation = PresentationId{"town_center_level_2"};
                            if (entity.buildingUpgrades)
                                entity.buildingUpgrades.level = 2;
                        }
                    }
                }
                if (order.kind != ProductionKind::trainCharacter)
                    entity.production.queue.pop_front();
            }
        }
        if (!entity.unitControl)
            continue;
        if ((entity.unitControl.order == UnitOrderKind::construct || entity.unitControl.order == UnitOrderKind::repair) && entity.battery) {
            Entity* target = world_.findEntity(entity.unitControl.orderTarget);
            if (target) {
                const float range = interactionRange(
                    gameplay_, entity,
                    entity.unitControl.order == UnitOrderKind::construct ? "construct" : "repair");
                if (boundaryClearance(gameplay_, entity, *target) <= range) {
                    entity.unitControl.hasStrategicDestination = false;
                    if (entity.unitControl.order == UnitOrderKind::construct && target->construction) {
                        const RecipeDefinition* recipe = gameplay_.recipe(RecipeId{target->construction.recipeId});
                        if (recipe && entity.battery.charge >= recipe->dronePowerPerStep) {
                            entity.battery.charge -= recipe->dronePowerPerStep;
                            target->construction.state = BuildingLifecycleState::underConstruction;
                            target->construction.powerProgress = std::min(target->construction.powerRequired, target->construction.powerProgress + recipe->workStep);
                            const float progress = target->construction.powerRequired > 0.0F
                                                       ? target->construction.powerProgress /
                                                             target->construction.powerRequired
                                                       : 1.0F;
                            if (target->health)
                                target->health.current = target->health.maximum * progress;
                            const auto foundation = std::find_if(
                                world_.foundations().begin(), world_.foundations().end(),
                                [&](const TerrainFoundation& item) {
                                    return item.sourceEntity == target->id;
                                });
                            if (foundation != world_.foundations().end() &&
                                foundation->influence != progress) {
                                foundation->influence = progress;
                                foundationInfluenceChanged = true;
                            }
                            if (target->construction.powerProgress >= target->construction.powerRequired) {
                                target->construction.state = BuildingLifecycleState::operational;
                                if (target->power) {
                                    if (target->power.connections.empty())
                                        if (const auto endpoint =
                                                powerGridSystem_.connectNearestForPlacement(
                                                    world_, target->authority.owner, target->id))
                                            powerEvents_.push_back(
                                                {PowerEventKind::connectionCreated,
                                                 tick_,
                                                 target->authority.owner,
                                                 target->id,
                                                 endpoint,
                                                 0});
                                    powerGridSystem_.markDirty(target->authority.owner);
                                }
                                if (target->health) target->health.current = target->health.maximum;
                                entity.unitControl.order=UnitOrderKind::idle; entity.unitControl.orderTarget=0; entity.unitControl.hasStrategicDestination=false;
                            }
                            if (entity.battery.charge <= 0.0F &&
                                entity.unitControl.order == UnitOrderKind::construct)
                                beginRecharge(entity);
                        } else if (recipe && entity.battery.charge < recipe->dronePowerPerStep) {
                            beginRecharge(entity);
                        }
                    } else if (entity.unitControl.order == UnitOrderKind::repair && target->health && target->health.current < target->health.maximum) {
                        const auto* repairType = gameplay_.archetype(entity.archetype);
                        if (!repairType || !repairType->repair) {
                            stopUnit(entity);
                        } else if (entity.battery.charge < repairType->repair->batteryPerTick) {
                            beginRecharge(entity);
                        } else {
                            entity.battery.charge -= repairType->repair->batteryPerTick;
                            target->health.current = std::min(target->health.maximum,
                                target->health.current + repairType->repair->healthPerTick);
                            if (target->construction && target->health.current >= target->health.maximum)
                                target->construction.state = BuildingLifecycleState::operational;
                            if (entity.battery.charge <= 0.0F)
                                beginRecharge(entity);
                        }
                    }
                } else routeToInteraction(gameplay_, entity, *target, range);
            } else {
                stopUnit(entity);
            }
        }
        entity.transient.navigationRetrySeconds = std::max(
            0.0F, entity.transient.navigationRetrySeconds - static_cast<float>(fixedTickSeconds));
        if (entity.authority.directController == 0) {
            if (entity.unitControl.order == UnitOrderKind::gather) {
                Entity* node = world_.findEntity(entity.unitControl.orderTarget);
                if (!node || !node->resource || node->resource.remaining <= 0.0F) {
                    resourceEvents_.push_back({ResourceEventKind::sourceDepleted, tick_,
                                               entity.authority.owner, entity.id,
                                               node ? node->id : entity.gatherer.sourceTarget,
                                               entity.gatherer.carriedResource, 0.0F});
                    Entity* nextNode = node && node->resource && entity.gatherer &&
                                               entity.gatherer.carriedAmount <
                                                   stat(entity, GameplayStat::carryCapacity)
                                           ? nextResourceNode(*node)
                                           : nullptr;
                    if (nextNode) {
                        entity.gatherer.sourceTarget = nextNode->id;
                        entity.unitControl.order = UnitOrderKind::gather;
                        entity.unitControl.orderTarget = nextNode->id;
                        entity.unitControl.hasStrategicDestination = false;
                        entity.transient.navigationPath.clear();
                        entity.transient.navigationWaypoint = 0;
                        entity.transient.navigationGoalEntity = 0;
                    } else if (!node || !node->resource) {
                        entity.gatherer.sourceTarget = 0;
                    }
                    if (!nextNode)
                        entity.unitControl.order = entity.gatherer.carriedAmount > 0
                                                       ? UnitOrderKind::returnResources
                                                       : UnitOrderKind::idle;
                } else if (entity.gatherer.carriedAmount >= stat(entity, GameplayStat::carryCapacity))
                    entity.unitControl.order = UnitOrderKind::returnResources;
                else {
                    const float reach = interactionRange(gameplay_, entity, "gather");
                    if (boundaryClearance(gameplay_, entity, *node) <= reach) {
                        entity.unitControl.hasStrategicDestination = false;
                        entity.gatherer.carriedResource = node->resource.type.empty()
                                                              ? node->archetype.value
                                                              : node->resource.type;
                        const float capacity = stat(entity, GameplayStat::carryCapacity),
                                    rate = stat(entity, GameplayStat::gatherRate);
                        const float amount =
                            std::min({node->resource.remaining,
                                      rate * static_cast<float>(fixedTickSeconds),
                                      capacity - entity.gatherer.carriedAmount});
                        node->resource.remaining -= amount;
                        entity.gatherer.carriedAmount += amount;
                        if (entity.gatherer.carriedAmount >= capacity ||
                            node->resource.remaining <= 0) {
                            if (entity.gatherer.carriedAmount >= capacity)
                                resourceEvents_.push_back({ResourceEventKind::cargoFull, tick_,
                                                           entity.authority.owner, entity.id, node->id,
                                                           entity.gatherer.carriedResource,
                                                           entity.gatherer.carriedAmount});
                            Entity* nextNode = node->resource.remaining <= 0.0F &&
                                                       entity.gatherer.carriedAmount < capacity
                                                   ? nextResourceNode(*node)
                                                   : nullptr;
                            if (nextNode) {
                                entity.gatherer.sourceTarget = nextNode->id;
                                entity.unitControl.orderTarget = nextNode->id;
                                entity.unitControl.hasStrategicDestination = false;
                                entity.transient.navigationPath.clear();
                                entity.transient.navigationWaypoint = 0;
                                entity.transient.navigationGoalEntity = 0;
                            } else {
                                entity.unitControl.order = UnitOrderKind::returnResources;
                            }
                        }
                    } else
                        routeToInteraction(gameplay_, entity, *node, reach);
                }
            }
            if (entity.unitControl.order == UnitOrderKind::returnResources) {
                Entity* hall = nullptr;
                float nearest = std::numeric_limits<float>::max();
                const auto compatible = [&](Entity& candidate) {
                    const auto* conversion = gameplay_.conversionFor(
                        BuildingArchetypeId{candidate.archetype.value},
                        ResourceId{entity.gatherer.carriedResource});
                    return conversion && candidate.processor && isOperational(candidate) &&
                           candidate.authority.owner == entity.authority.owner &&
                           (entity.gatherer.preferredOutput.empty() ||
                            conversion->output.value == entity.gatherer.preferredOutput);
                };
                const auto hasCapacity = [&](const Entity& candidate) {
                    const EntityArchetype* definition = gameplay_.archetype(candidate.archetype);
                    float buffered = 0.0F;
                    if (candidate.processor)
                        for (const auto& [resource, amount] : candidate.processor.bufferedInputs)
                            buffered += amount;
                    return !definition || definition->processorCapacity <= 0.0F ||
                           buffered + 0.001F < definition->processorCapacity;
                };
                const float depositReach = interactionRange(gameplay_, entity, "deposit");
                const auto reachable = [&](Entity& candidate) {
                    if (boundaryClearance(gameplay_, entity, candidate) <= depositReach)
                        return true;
                    return !navigation_.findPath(terrain_, world_, entity.transform.position,
                        NavigationGoalRegion{spatialShape(gameplay_, candidate), depositReach,
                            {entity.transform.position.x, entity.transform.position.z},
                            candidate.id, entity.id},
                        collisionRadius(gameplay_, entity.archetype), entity.id,
                        navigationProfile(gameplay_, entity)).empty();
                };
                if (entity.gatherer.deliveryTarget != 0) {
                    Entity* committed = world_.findEntity(entity.gatherer.deliveryTarget);
                    if (committed && compatible(*committed) && hasCapacity(*committed) &&
                        reachable(*committed)) {
                        hall = committed;
                        nearest = boundaryClearance(gameplay_, entity, *committed);
                    } else {
                        const EntityId lost = entity.gatherer.deliveryTarget;
                        if (entity.gatherer.preferredProcessor == lost)
                            entity.gatherer.preferredProcessor = 0;
                        entity.gatherer.deliveryTarget = 0;
                        if (!committed || !compatible(*committed) || !reachable(*committed))
                            resourceEvents_.push_back({ResourceEventKind::destinationLost, tick_,
                                                       entity.authority.owner, entity.id, lost,
                                                       entity.gatherer.carriedResource,
                                                       entity.gatherer.carriedAmount});
                    }
                }
                if (!hall && entity.gatherer.preferredProcessor != 0) {
                    Entity* preferred = world_.findEntity(entity.gatherer.preferredProcessor);
                    if (preferred && compatible(*preferred) && hasCapacity(*preferred) &&
                        reachable(*preferred)) {
                        hall = preferred;
                        nearest = boundaryClearance(gameplay_, entity, *preferred);
                    } else {
                        entity.gatherer.preferredProcessor = 0;
                        entity.gatherer.deliveryTarget = 0;
                        resourceEvents_.push_back({ResourceEventKind::destinationLost, tick_,
                                                   entity.authority.owner, entity.id,
                                                   preferred ? preferred->id : 0,
                                                   entity.gatherer.carriedResource,
                                                   entity.gatherer.carriedAmount});
                    }
                }
                if (!hall) {
                    // Dedicated processors always win automatic selection. Distance is only
                    // compared inside the dedicated or fallback-hub class.
                    for (const bool allowHub : {false, true}) {
                        for (Entity& candidate : world_.entities()) {
                            if (!compatible(candidate) || !hasCapacity(candidate) ||
                                !canReceiveCargo(candidate) || !reachable(candidate))
                                continue;
                            const bool isHub = candidate.archetype.value == "command_hub";
                            if (isHub != allowHub) continue;
                            const float distance = boundaryClearance(gameplay_, entity, candidate);
                            if (!hall || distance < nearest - 0.001F ||
                                (std::abs(distance - nearest) <= 0.001F && candidate.id < hall->id)) {
                                nearest = distance;
                                hall = &candidate;
                            }
                        }
                        if (hall) break;
                    }
                }
                if (!hall) {
                    entity.unitControl.order = UnitOrderKind::idle;
                    entity.unitControl.hasStrategicDestination = false;
                    entity.gatherer.deliveryTarget = 0;
                    entity.gatherer.waitingForProcessor = true;
                } else {
                    entity.gatherer.deliveryTarget = hall->id;
                    entity.gatherer.waitingForProcessor = false;
                    const float reach = depositReach;
                    if (nearest <= reach) {
                        if (!canReceiveCargo(*hall)) {
                            entity.gatherer.waitingForProcessor = true;
                            entity.unitControl.hasStrategicDestination = false;
                            entity.transient.navigationPath.clear();
                            entity.transient.navigationWaypoint = 0;
                            continue;
                        }
                        const EntityArchetype* hallDefinition = gameplay_.archetype(hall->archetype);
                        float buffered = 0.0F;
                        for (const auto& [resource, amount] : hall->processor.bufferedInputs)
                            buffered += amount;
                        const float available = !hallDefinition || hallDefinition->processorCapacity <= 0.0F
                            ? entity.gatherer.carriedAmount
                            : std::max(0.0F, hallDefinition->processorCapacity - buffered);
                        const float deposited = std::min(entity.gatherer.carriedAmount, available);
                        hall->processor.bufferedInputs[entity.gatherer.carriedResource] += deposited;
                        resourceEvents_.push_back({ResourceEventKind::deliveryCompleted, tick_,
                                                   entity.authority.owner, entity.id, hall->id,
                                                   entity.gatherer.carriedResource,
                                                   deposited});
                        entity.gatherer.carriedAmount -= deposited;
                        if (entity.gatherer.carriedAmount <= 0.001F) {
                            entity.gatherer.carriedAmount = 0;
                            entity.gatherer.carriedResource.clear();
                        }
                        entity.gatherer.deliveryTarget = 0;
                        Entity* node = world_.findEntity(entity.gatherer.sourceTarget);
                        entity.unitControl.order = entity.gatherer.carriedAmount > 0.0F
                            ? UnitOrderKind::returnResources
                            : entity.gatherer.repeatGathering && node &&
                                                           node->resource && node->resource.remaining > 0
                                                       ? UnitOrderKind::gather
                                                       : UnitOrderKind::idle;
                        entity.unitControl.orderTarget = entity.unitControl.order == UnitOrderKind::gather
                                                             ? entity.gatherer.sourceTarget : 0;
                        entity.unitControl.hasStrategicDestination = false;
                    } else
                        routeToInteraction(gameplay_, entity, *hall, reach);
                }
            }
            if (entity.unitControl.order == UnitOrderKind::attack)
                updateAttack(entity,destroyed);
        }

        const auto* movementType = gameplay_.archetype(entity.archetype);
        const float turnRate =
            !entity.flight && movementType ? movementType->movement.turnRateDegrees : 0;
        float waypointDistance = std::numeric_limits<float>::infinity();
        glm::vec2 movement{0.0F};
        if (entity.authority.directController != 0) {
            movement = entity.unitControl.directInput;
        } else if (entity.unitControl.hasStrategicDestination) {
            if (entity.transient.navigationWaypoint >= entity.transient.navigationPath.size()) {
                if (entity.transient.navigationRetrySeconds > 0.0F)
                    continue;
                const Entity* navigationTarget =
                    world_.findEntity(entity.transient.navigationGoalEntity);
                if (navigationTarget) {
                    entity.transient.navigationPath = navigation_.findPath(terrain_, world_, entity.transform.position,
                        NavigationGoalRegion{
                            spatialShape(gameplay_, *navigationTarget),
                            entity.transient.navigationInteractionRange,
                            {entity.transform.position.x, entity.transform.position.z},
                            navigationTarget->id,
                            entity.id},
                        collisionRadius(gameplay_, entity.archetype), entity.id,
                        navigationProfile(gameplay_, entity));
                } else {
                    entity.transient.navigationPath = navigation_.findPath(terrain_, world_, entity.transform.position,
                        entity.unitControl.strategicDestination,
                        collisionRadius(gameplay_, entity.archetype), entity.id,
                        navigationProfile(gameplay_, entity));
                }
                entity.transient.navigationWaypoint = 0;
                if (entity.transient.navigationPath.empty()) {
                    entity.unitControl.hasStrategicDestination = false;
                    entity.transient.navigationRetrySeconds = 0.5F;
                    if (entity.unitControl.order == UnitOrderKind::gather && entity.gatherer) {
                        resourceEvents_.push_back({ResourceEventKind::sourceInaccessible, tick_,
                                                   entity.authority.owner, entity.id,
                                                   entity.gatherer.sourceTarget,
                                                   entity.gatherer.carriedResource, 0.0F});
                        entity.gatherer.sourceTarget = 0;
                        entity.unitControl.order = entity.gatherer.carriedAmount > 0.0F
                                                       ? UnitOrderKind::returnResources
                                                       : UnitOrderKind::idle;
                    } else if (entity.unitControl.order == UnitOrderKind::returnResources &&
                               entity.gatherer) {
                        resourceEvents_.push_back({ResourceEventKind::destinationInaccessible, tick_,
                                                   entity.authority.owner, entity.id,
                                                   entity.gatherer.deliveryTarget,
                                                   entity.gatherer.carriedResource,
                                                   entity.gatherer.carriedAmount});
                        if (entity.gatherer.preferredProcessor == entity.gatherer.deliveryTarget)
                            entity.gatherer.preferredProcessor = 0;
                        entity.gatherer.deliveryTarget = 0;
                    } else if (entity.unitControl.order == UnitOrderKind::move)
                        entity.unitControl.order = UnitOrderKind::idle;
                    continue;
                }
            }
            auto& waypointIndex = entity.transient.navigationWaypoint;
            const auto& path = entity.transient.navigationPath;
            const glm::vec2 origin{entity.transform.position.x, entity.transform.position.z};
            bool chooseLookAhead = waypointIndex == 0;
            while (waypointIndex < path.size() &&
                   glm::length(glm::vec2{path[waypointIndex].x, path[waypointIndex].z} - origin) <
                       (turnRate > 0 && waypointIndex + 1 == path.size()
                            ? std::max(.35F, collisionRadius(gameplay_, entity.archetype) * .35F) : .35F)) {
                ++waypointIndex;
                chooseLookAhead = true;
            }
            if (waypointIndex >= path.size()) {
                entity.unitControl.hasStrategicDestination = false;
                if (entity.unitControl.order == UnitOrderKind::move)
                    entity.unitControl.order = UnitOrderKind::idle;
            } else {
                if (turnRate > 0 && chooseLookAhead) {
                    const auto last = std::min(path.size() - 1, waypointIndex + 6);
                    for (auto i = last; i > waypointIndex; --i) {
                        const glm::vec2 next{path[i].x, path[i].z};
                        if (glm::length(next - origin) <= 12.F &&
                            clearUnitRouteSegment(world_, terrain_, gameplay_, entity, origin, next)) {
                            waypointIndex = i;
                            break;
                        }
                    }
                }
                const glm::vec2 delta = glm::vec2{path[waypointIndex].x, path[waypointIndex].z} - origin;
                waypointDistance = glm::length(delta);
                if (waypointDistance > .001F) movement = delta / waypointDistance;
            }
        }
        const bool directVehicle = entity.authority.directController != 0 && turnRate > 0;
        if (!directVehicle)
            entity.unitControl.driveSpeed = 0;
        if (!directVehicle && !entity.flight && glm::length(movement) > 0.001F) {
            glm::vec2 separation{0};
            for (const Entity& other : world_.entities())
                if (other.id != entity.id && !other.flight && other.unitControl) {
                    const glm::vec2 away{entity.transform.position.x - other.transform.position.x,
                                         entity.transform.position.z - other.transform.position.z};
                    const float distance = glm::length(away),
                                desired = collisionRadius(gameplay_, entity.archetype) +
                                          collisionRadius(gameplay_, other.archetype) + 0.45F;
                    if (distance > 0.001F && distance < desired)
                        separation += (away / distance) * (desired - distance) / desired;
                }
            movement += separation * 0.8F;
            if (glm::length(movement) > 1.0F)
                movement = glm::normalize(movement);
        }
        movement = avoidUnitTraffic(world_, gameplay_, entity, movement, waypointDistance);
        const auto desiredMovement = movement;
        if (!directVehicle && (turnRate > 0 || entity.authority.directController == 0))
            movement = turnLimitedMovement(
                entity, movement, turnRate, static_cast<float>(fixedTickSeconds));
        const float speedMultiplier = entity.unitControl.running && turnRate <= 0 ? 1.65F : 1.0F;
        const glm::vec2 current{entity.transform.position.x, entity.transform.position.z};
        const float resolvedMovementSpeed = entity.authority.owner
                                                ? stat(entity, GameplayStat::movementSpeed)
                                                : entity.unitControl.movementSpeed;
        const NavigationProfile movementProfile = navigationProfile(gameplay_, entity);
        const float effectiveSpeed = resolvedMovementSpeed * (entity.flight ? 1.F :
            terrain_.movementSpeedScaleAt(current.x, current.y, movementProfile.domains));
        glm::vec2 velocity = directVehicle
            ? driveVehicle(entity, movementType->movement, effectiveSpeed,
                           static_cast<float>(fixedTickSeconds))
            : movement * effectiveSpeed * speedMultiplier;
        if (!directVehicle && turnRate > 0 && std::isfinite(waypointDistance)) {
            const float speed = glm::length(velocity);
            const float arrivalSpeed = waypointDistance * glm::radians(turnRate) * .75F;
            if (speed > arrivalSpeed && speed > .001F)
                velocity *= arrivalSpeed / speed; // Keep the turn radius below the remaining distance.
        }
        const glm::vec2 delta = velocity * static_cast<float>(fixedTickSeconds);
        const bool flying = entity.flight.present;
        if (flying && entity.battery && glm::length(delta) > 0.001F) {
            entity.battery.charge = std::max(0.0F, entity.battery.charge -
                entity.battery.movementDrainPerSecond * static_cast<float>(fixedTickSeconds));
            if (entity.battery.charge <= 0.0F)
                beginRecharge(entity);
        }
        const float radius = flying ? 0.0F : collisionRadius(gameplay_, entity.archetype);
        const MapArea map{mapChunksPerSide_};
        const float edgeMargin = gameplay_.matchRules().terrainEdgeMargin;
        const auto validPosition =
            [this, &entity, radius, map, edgeMargin, flying, current, movementProfile](
                glm::vec2 candidate) {
                return map.contains(candidate, radius + edgeMargin) &&
                       terrain_.permitsMovementSegment(
                           current, candidate, radius, movementProfile.domains) &&
                       terrain_.movementCostAt(candidate.x, candidate.y, movementProfile.domains) >
                           0.0F &&
                       (flying || !overlapsObject(world_, gameplay_, candidate, radius, entity.id));
            };
        glm::vec2 resolvedDelta = delta;
        bool resolvedPosition = validPosition(current + resolvedDelta);
        if (!resolvedPosition && !directVehicle && turnRate > 0 &&
            entity.unitControl.hasStrategicDestination) {
            // A curved step can clip a corner even when the route is clear. Try shorter swept
            // steps before stopping the unit for a full turn or waiting for a detour retry.
            for (float fraction : {.5F, .25F, .125F}) {
                const glm::vec2 shorter = delta * fraction;
                if (validPosition(current + shorter)) {
                    resolvedDelta = shorter;
                    resolvedPosition = true;
                    break;
                }
            }
        }
        if (resolvedPosition) {
            entity.transform.position.x = current.x + resolvedDelta.x;
            entity.transform.position.z = current.y + resolvedDelta.y;
        } else if (turnRate<=0 && validPosition(current + glm::vec2{delta.x, 0.0F})) {
            entity.transform.position.x = current.x + delta.x;
        } else if (turnRate<=0 && validPosition(current + glm::vec2{0.0F, delta.y})) {
            entity.transform.position.z = current.y + delta.y;
        } else if (directVehicle) {
            entity.unitControl.driveSpeed = 0; // No stored momentum pushing against an obstacle.
        } else if (entity.unitControl.hasStrategicDestination && turnRate > 0 &&
                   glm::length(desiredMovement) > .001F &&
                   std::abs(std::remainder(glm::degrees(std::atan2(desiredMovement.x, desiredMovement.y)) -
                                          entity.transform.rotationDegrees.y, 360.F)) > 5.F) {
            // The curved step was obstructed: keep this route and pivot until aligned.
        } else if (entity.unitControl.hasStrategicDestination) {
            if (entity.transient.navigationRetrySeconds <= 0) {
                auto trafficProfile = movementProfile;
                trafficProfile.avoidMobileUnits = !flying;
                auto detour = navigation_.findPath(terrain_, world_, entity.transform.position,
                    entity.unitControl.strategicDestination, radius, entity.id, trafficProfile);
                if (!detour.empty()) {
                    entity.transient.navigationPath = std::move(detour);
                    entity.transient.navigationWaypoint = 0;
                }
                // A temporary traffic blockage keeps the paid/current order and retries.
                entity.transient.navigationRetrySeconds = .25F;
            }
        }
        if (flying) {
            entity.flight.altitude = std::clamp(entity.flight.altitude,
                                                entity.flight.minimumAltitude,
                                                entity.flight.maximumAltitude);
            entity.transform.position.y = entity.flight.altitude;
        }
        if (entity.authority.directController != 0 && entity.combat && entity.combat.directAim) {
            if (const auto* weapon = primaryWeapon(gameplay_, entity)) {
                const float error = aimWeapon(entity,
                                              terrain_,
                                              *weapon,
                                              *entity.combat.directAim,
                                              static_cast<float>(fixedTickSeconds));
                if (error <= 1 && (entity.combat.triggerHeld || entity.transient.directFirePressed))
                    fireWeapon(entity, nullptr, destroyed);
            }
        }
        entity.transient.directFirePressed = false;
    }
    // Multiple drones and projects may update foundations in one simulation tick. Rebuild the
    // affected terrain regions once after all authoritative work contributions are applied.
    if (foundationInfluenceChanged)
        terrain_.rebuildFoundations(world_.foundations());
    std::sort(destroyed.begin(), destroyed.end());
    destroyed.erase(std::unique(destroyed.begin(), destroyed.end()), destroyed.end());
    for (EntityId id : destroyed) {
        if (Entity* entity = world_.findEntity(id); entity) {
            if (entity->construction)
                entity->construction.state = BuildingLifecycleState::destroyed;
            if (entity->power) {
                powerGridSystem_.markDirty(entity->authority.owner);
                for (EntityId connected : entity->power.connections)
                    powerEvents_.push_back({PowerEventKind::connectionRemoved, tick_,
                                            entity->authority.owner, id, connected, 0});
            }
        }
        for (Entity& worker : world_.entities())
            if (worker.unitControl && worker.unitControl.orderTarget == id) {
                worker.unitControl.order = UnitOrderKind::idle;
                worker.unitControl.orderTarget = 0;
                worker.unitControl.hasStrategicDestination = false;
            }
        if (terrain_.mode() == TerrainMode::v2) {
            const auto removed = std::erase_if(world_.foundations(), [id](const auto& foundation) {
                return foundation.sourceEntity == id;
            });
            if (removed) {
                terrain_.rebuildFoundations(world_.foundations());
                navigation_.refreshTerrainHeights(terrain_);
            }
        }
        world_.destroyEntity(id);
    }
    // Deliveries from every unit are complete. Convert using this tick's power result,
    // so creation/iteration order cannot delay newly delivered cargo by a tick.
    for (Entity& entity : world_.entities()) {
        if (entity.processor && isOperational(entity)) {
            Player* player = players_.find(entity.authority.owner);
            if (entity.processor.activityTicksRemaining > 0)
                --entity.processor.activityTicksRemaining;
            bool blocked = false;
            bool converted = false;
            if (player)
                for (auto input = entity.processor.bufferedInputs.begin();
                     input != entity.processor.bufferedInputs.end();) {
                    const ResourceConversionDefinition* conversion = gameplay_.conversionFor(
                        BuildingArchetypeId{entity.archetype.value}, ResourceId{input->first});
                    if (!conversion || !entity.power || !entity.power.enabled ||
                        !entity.power.consumptionEnabled ||
                        entity.power.supplied < conversion->requiredPower) {
                        blocked = blocked || (conversion && entity.power &&
                                              (!entity.power.enabled || !entity.power.consumptionEnabled ||
                                               entity.power.supplied < conversion->requiredPower));
                        if (blocked && !entity.processor.waitingForPower)
                            resourceEvents_.push_back({ResourceEventKind::waitingForPower, tick_,
                                                       entity.authority.owner, entity.id, entity.id,
                                                       input->first, input->second});
                        ++input;
                        continue;
                    }
                    player->resources[conversion->output.value] +=
                        input->second * conversion->outputPerInput;
                    resourceEvents_.push_back({ResourceEventKind::conversionCompleted, tick_,
                                               entity.authority.owner, entity.id, entity.id,
                                               conversion->output.value,
                                               input->second * conversion->outputPerInput});
                    converted = true;
                    entity.processor.lastConversionTick = tick_;
                    entity.processor.activityTicksRemaining = 30;
                    input = entity.processor.bufferedInputs.erase(input);
                }
            entity.processor.waitingForPower = blocked;
            if (entity.power && (!entity.power.enabled || !entity.power.consumptionEnabled))
                entity.processor.state = ProcessorOperationalState::offline;
            else if (converted || entity.processor.activityTicksRemaining > 0)
                entity.processor.state = ProcessorOperationalState::processing;
            else if (blocked)
                entity.processor.state = ProcessorOperationalState::blocked;
            else if (!entity.power || entity.power.state == PowerOperationalState::offline)
                entity.processor.state = ProcessorOperationalState::offline;
            else if (entity.power.state == PowerOperationalState::underpowered)
                entity.processor.state = ProcessorOperationalState::underpowered;
            else if (entity.processor.bufferedInputs.empty())
                entity.processor.state = ProcessorOperationalState::idle;
            else
                entity.processor.state = ProcessorOperationalState::powered;
        }
    }
    for (EntityId producerId : completedProducers) {
        // Destruction earlier in this tick cancels production; do not create ghost units.
        auto* producer = world_.findEntity(producerId);
        if (!producer || !producer->production || producer->production.queue.empty())
            continue;
        const std::string product = producer->production.queue.front().productId;
        const PlayerId owner = producer->authority.owner;
        while (producer->production.queue.front().amount > 0) {
            const auto position = findUnitDeployment(
                world_, terrain_, gameplay_, mapChunksPerSide_, *producer, product);
            if (!position)
                break; // Only a map-wide lack of legal space can retain a completed order.
            const auto* definition = gameplay_.archetype(product);
            const auto remaining = producer->production.queue.front().amount - 1;
            const auto rally = producer->production.rallyPoint;
            const glm::vec2 producerPosition{producer->transform.position.x, producer->transform.position.z};
            auto& unit = world_.createEntity(definition && !definition->nameKey.empty()
                                                 ? Text::get(definition->nameKey)
                                                 : product,
                                             product,
                                             owner);
            initializeEntity(unit);
            unit.transform.position = {
                position->x, unit.flight ? unit.flight.altitude : 0.F, position->y};
            if (rally)
                orderMove(unit, {rally->x, 0, rally->y});
            glm::vec2 facing = unit.unitControl.hasStrategicDestination
                ? glm::vec2{unit.unitControl.strategicDestination.x, unit.unitControl.strategicDestination.z} - *position
                : *position - producerPosition;
            for (const auto& waypoint : unit.transient.navigationPath) {
                const auto direction = glm::vec2{waypoint.x, waypoint.z} - *position;
                if (glm::length(direction) > .35F) { facing = direction; break; }
            }
            if (glm::length(facing) > .001F)
                unit.transform.rotationDegrees.y = glm::degrees(std::atan2(facing.x, facing.y));
            // Entity creation can reallocate World storage. Reacquire before touching the queue.
            producer = world_.findEntity(producerId);
            auto& order = producer->production.queue.front();
            for (auto& [resource, cost] : order.reservedCosts)
                cost *= static_cast<float>(remaining) / order.amount;
            order.amount = remaining;
        }
        if (producer->production.queue.front().amount == 0)
            producer->production.queue.pop_front();
    }
    updateExploration();
    ++tick_;
}

void GameSession::updateExploration() {
    const MapArea map{mapChunksPerSide_};
    const float extent = map.extent();
    for (Player& player : players_.players()) {
        const float cellSize = extent / VisibilityGrid::referenceCells;
        if (player.visibility.cellSize() != cellSize) player.visibility = VisibilityGrid{cellSize};
        player.visibility.beginTick();
        for (const Entity& entity : world_.entities()) {
            if (entity.authority.owner != player.id || !entity.vision || !isOperational(entity))
                continue;
            float powerFactor = 1.0F;
            if (entity.power && (!entity.power.enabled || !entity.power.consumptionEnabled))
                continue;
            if (entity.power && entity.power.demand > 0.0F) {
                if (!entity.power.enabled || entity.power.state == PowerOperationalState::offline)
                    continue;
                powerFactor = std::clamp(entity.power.supplied / entity.power.demand, 0.0F, 1.0F);
            }
            const float elevation =
                terrain_.heightAt(entity.transform.position.x, entity.transform.position.z);
            const float radius =
                effectiveSightRange(stat(entity, GameplayStat::sightRange), elevation, entity.vision.heightBonus) * powerFactor;
            player.visibility.revealCircle({entity.transform.position.x, entity.transform.position.z}, radius);
        }
        const auto coverage = satelliteCoverage(player.id);
        if (coverage != SatelliteCoverage::none) {
            const float half = extent * .5F + MapArea::sceneryMargin;
            player.visibility.revealArea(glm::vec2{-half}, glm::vec2{half},
                                         coverage == SatelliteCoverage::highResolution);
        }
        // Full coverage replaces the entire snapshot each tick. Reuse its storage and
        // append in world order instead of searching every old entry for every entity.
        if (coverage == SatelliteCoverage::highResolution)
            player.intelligence.clear();
        const auto cellVisible = [&](glm::vec3 position) {
            return player.visibility.visibleAt({position.x, position.z});
        };
        for (const Entity& entity : world_.entities())
            if (entity.authority.owner != player.id && cellVisible(entity.transform.position)) {
                const bool depleted = entity.resource && entity.resource.remaining <= 0.0F;
                auto known = coverage == SatelliteCoverage::highResolution
                                 ? player.intelligence.end()
                                 : std::find_if(player.intelligence.begin(),
                                 player.intelligence.end(),
                                 [&](const LastKnownEntity& item) { return item.id == entity.id; });
                if (depleted) {
                    if (known != player.intelligence.end())
                        player.intelligence.erase(known);
                    continue;
                }
                LastKnownEntity snapshot{entity.id,
                                         entity.renderId(),
                                         entity.transform.position,
                                         entity.transform.rotationDegrees,
                                         entity.transform.scale,
                                         entity.kind == EntityKind::building};
                if (known == player.intelligence.end())
                    player.intelligence.push_back(std::move(snapshot));
                else
                    *known = std::move(snapshot);
            }
        player.intelligence.erase(
            std::remove_if(player.intelligence.begin(),
                           player.intelligence.end(),
                           [&](const LastKnownEntity& known) {
                               if (!cellVisible(known.position))
                                   return false;
                               const Entity* entity = world_.findEntity(known.id);
                               return !entity ||
                                      (entity->resource && entity->resource.remaining <= 0.0F);
                           }),
            player.intelligence.end());
    }
}

void GameSession::replaceWorld(std::vector<Entity> entities,
                               std::uint32_t terrainSeed,
                               std::vector<TerrainFoundation> foundations,
                               std::uint32_t mapChunksPerSide,
                               TerrainLayoutId terrainLayout,
                               TerrainMode terrainMode,
                               std::uint32_t repairLevel,
                               WorldGenerationProgress* generationProgress) {
    world_.replaceEntities(std::move(entities));
    world_.replaceFoundations(std::move(foundations));
    terrainSeed_ = terrainSeed;
    terrainLayout_ = std::move(terrainLayout);
    mapChunksPerSide_ = std::clamp(mapChunksPerSide, 10U,
                                   static_cast<std::uint32_t>(Terrain::chunksPerSide));
    terrain_ =
        Terrain{terrainSeed, terrainLayout_, terrainMode, mapChunksPerSide_, generationProgress};
    if (repairLevel)
        terrain_.repairV2Resources(terrainSeed, terrainLayout_, repairLevel, generationProgress);
    terrain_.rebuildFoundations(world_.foundations());
    resourceLayout_ = {};
    navigation_.rebuildTerrain(terrain_, mapChunksPerSide_, generationProgress);
    vegetation_ = generateVegetation(
        world_, terrain_, gameplay_, terrainSeed_, mapChunksPerSide_, generationProgress);
    commands_.clear();
    lastSequence_.clear();
    powerGridSystem_.reset();
    powerEvents_.clear();
    combatShots_.clear();
    placementEvents_.clear();
    orderFeedback_.clear();
    updateExploration();
}

void GameSession::restorePlayerProgress(PlayerId id,
                                        std::map<std::string, float> resources,
                                        VisibilityGrid visibility,
                                        std::vector<LastKnownEntity> intelligence,
                                        std::map<std::string, std::uint32_t> researchedUpgrades) {
    for (const auto& [upgradeId, level] : researchedUpgrades) {
        const auto* upgrade = gameplay_.upgrade(upgradeId);
        if (!upgrade || upgrade->satelliteCoverage == SatelliteCoverage::none ||
            level == 0 || level > upgrade->maximumLevel)
            throw std::runtime_error("Invalid restored player research: " + upgradeId);
        for (const auto& prerequisite : upgrade->prerequisites)
            if (!researchedUpgrades.contains(prerequisite))
                throw std::runtime_error("Restored player research is missing its prerequisite");
    }
    if (Player* player = players_.find(id)) {
        if (visibility.cellSize() != MapArea{mapChunksPerSide_}.extent() / VisibilityGrid::referenceCells)
            throw std::runtime_error("Restored visibility resolution does not match the world");
        player->resources = std::move(resources);
        player->visibility = std::move(visibility);
        player->intelligence = std::move(intelligence);
        player->researchedUpgrades = std::move(researchedUpgrades);
        updateExploration();
    }
}

} // namespace strategy
