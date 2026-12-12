#include "game/RtsCamera.hpp"
#include "game/ThirdPersonCamera.hpp"
#include "gameplay/GameplayCatalogue.hpp"
#include "simulation/GameSession.hpp"
#include "simulation/CommandCodec.hpp"
#include "terrain/Terrain.hpp"
#include "world/Collision.hpp"
#include "world/MapArea.hpp"
#include "world/Navigation.hpp"
#include "world/StartingPlacement.hpp"
#include "world/World.hpp"

#include <cmath>
#include <array>
#include <exception>
#include <iostream>
#include <limits>
#include <unordered_set>

int strategyTestMain() {
    try {
    const strategy::GameplayCatalogue gameplay;
    std::unordered_set<std::string> countryIds;
    bool valid = gameplay.countries().size() >= 2;
    for (const auto& country : gameplay.countries())
        valid = valid && !country.id.empty() && !country.nameKey.empty() &&
                country.specializationId == "unassigned" && countryIds.insert(country.id).second;
    valid = valid && gameplay.unit(strategy::UnitArchetypeId{"worker"}) != nullptr &&
            gameplay.unit(strategy::UnitArchetypeId{"town_center"}) == nullptr &&
            gameplay.building(strategy::BuildingArchetypeId{"town_center"}) != nullptr &&
            gameplay.building(strategy::BuildingArchetypeId{"worker"}) == nullptr &&
            gameplay.resource(strategy::ResourceArchetypeId{"scrap_node_medium"}) != nullptr &&
            gameplay.resourceField(strategy::ResourceFieldId{"scrap_field"}) != nullptr &&
            std::abs(gameplay.collisionRadius("worker") - 0.65F) < 0.001F &&
            std::abs(gameplay.collisionRadius("town_center") - 10.5F) < 0.001F;
    const auto* alloy = gameplay.resourceType(strategy::ResourceId{"alloy"});
    const auto* power = gameplay.resourceType(strategy::ResourceId{"power"});
    const auto* scrap = gameplay.resourceType(strategy::ResourceId{"scrap"});
    const auto* workerWeapon = gameplay.weapon(strategy::WeaponId{"worker_unarmed"});
    const auto* constructionDrone =
        gameplay.unit(strategy::UnitArchetypeId{"construction_drone"});
    const auto* scrapField = gameplay.resourceField(strategy::ResourceFieldId{"scrap_field"});
    const auto* oilField = gameplay.resourceField(strategy::ResourceFieldId{"oil_field"});
    const auto* uraniumField = gameplay.resourceField(strategy::ResourceFieldId{"uranium_field"});
    for (const auto* field : {scrapField, oilField, uraniumField})
        valid = valid && field && !field->variants.empty() &&
                !field->generation.expansionNodes.empty() &&
                field->generation.minimumAccessRatio <= 1.0F &&
                field->generation.maximumLayoutAttempts > 1 &&
                (field->generation.requiredTerrainTags &
                 strategy::terrainTagBit(strategy::TerrainTag::land)) != 0 &&
                (field->generation.requiredTerrainTags &
                 strategy::terrainTagBit(strategy::TerrainTag::water)) == 0;
    const auto* commandHub = gameplay.building(strategy::BuildingArchetypeId{"command_hub"});
    const auto* chargingPad = gameplay.building(strategy::BuildingArchetypeId{"charging_pad"});
    const auto* extractor =
        gameplay.building(strategy::BuildingArchetypeId{"resource_extractor"});
    const auto* factory = gameplay.building(strategy::BuildingArchetypeId{"tank_factory"});
    const auto* sensorTower = gameplay.building(strategy::BuildingArchetypeId{"sensor_tower"});
    const auto* commandHubPower =
        gameplay.powerDevice(strategy::PowerDeviceId{"command_hub_integrated_grid"});
    const auto* droneRecipe =
        gameplay.recipe(strategy::RecipeId{"command_hub.train_construction_drone"});
    for (const std::string& building : gameplay.matchRules().buildPalette) {
        const auto* construction =
            gameplay.recipe(strategy::RecipeId{"construct." + building});
        valid = valid && construction && construction->constructionPower > 0.0F &&
                construction->workStep > 0.0F && construction->dronePowerPerStep > 0.0F;
    }
    const auto* generatorRecipe = gameplay.recipe(strategy::RecipeId{"construct.basic_generator"});
    const auto* scrapConversion = gameplay.conversionFor(
        strategy::BuildingArchetypeId{"alloy_processor"}, strategy::ResourceId{"scrap"});
    const auto* syntheticAlloyConversion = gameplay.conversionFor(
        strategy::BuildingArchetypeId{"alloy_processor"}, strategy::ResourceId{"synthetic"});
    const auto* syntheticFuelConversion = gameplay.conversionFor(
        strategy::BuildingArchetypeId{"fuel_processor"}, strategy::ResourceId{"synthetic"});
    const auto* hubScrapConversion = gameplay.conversionFor(
        strategy::BuildingArchetypeId{"command_hub"}, strategy::ResourceId{"scrap"});
    const auto* hubOilConversion = gameplay.conversionFor(
        strategy::BuildingArchetypeId{"command_hub"}, strategy::ResourceId{"oil"});
    valid = valid && alloy && alloy->enabled && power && power->enabled && scrap &&
            scrap->storage == strategy::ResourceStorageKind::cargo && workerWeapon && workerWeapon->cooldownTicks == 30 &&
            constructionDrone && constructionDrone->movement.type == "flying" &&
            strategy::hasMovementDomain(constructionDrone->movement.domains,
                                        strategy::MovementDomain::air) &&
            !strategy::hasMovementDomain(constructionDrone->movement.domains,
                                         strategy::MovementDomain::land) &&
            constructionDrone->movement.ignoresEntityObstacles &&
            constructionDrone->battery && commandHub && commandHub->powerDevice &&
            strategy::terrainPlacementBit(strategy::TerrainPlacementDomain::land) ==
                commandHub->placement.domains && !commandHub->placement.requiresShore &&
            chargingPad && chargingPad->powerDevice && extractor && extractor->powerDevice &&
            factory && factory->powerDevice && sensorTower && sensorTower->powerDevice &&
            commandHubPower && commandHubPower->production == 10.0F && droneRecipe &&
            droneRecipe->producer == "command_hub" && droneRecipe->cost.at("alloy") == 75.0F &&
            generatorRecipe && generatorRecipe->producer.empty() &&
            generatorRecipe->product.kind == strategy::RecipeProductKind::building &&
            scrapConversion && scrapConversion->output.value == "alloy" &&
            syntheticAlloyConversion && syntheticAlloyConversion->output.value == "alloy" &&
            syntheticFuelConversion && syntheticFuelConversion->output.value == "fuel" &&
            std::abs(syntheticFuelConversion->outputPerInput - 1.5F) < 0.001F &&
            hubScrapConversion && hubScrapConversion->output.value == "alloy" &&
            std::abs(hubScrapConversion->outputPerInput - 0.5F) < 0.001F &&
            hubOilConversion && std::abs(hubOilConversion->outputPerInput - 0.5F) < 0.001F &&
            !gameplay.acceptsResource(strategy::BuildingArchetypeId{"command_hub"},
                                      strategy::ResourceId{"synthetic"});
    strategy::Entity componentWorker;
    componentWorker.archetype = strategy::EntityArchetypeId{"worker"};
    gameplay.initializeEntity(componentWorker);
    strategy::Entity componentHall;
    componentHall.archetype = strategy::EntityArchetypeId{"town_center"};
    gameplay.initializeEntity(componentHall);
    valid = valid && componentWorker.unitControl && componentWorker.gatherer &&
            componentWorker.upgrades && !componentWorker.production &&
            !componentWorker.buildingUpgrades;
    valid = valid && componentWorker.combat && workerWeapon &&
            std::abs(componentWorker.combat.damage - workerWeapon->damage) < 0.001F &&
            std::abs(componentWorker.combat.range - workerWeapon->range) < 0.001F;
    valid = valid && !componentHall.unitControl && !componentHall.gatherer &&
            componentHall.production && componentHall.buildingUpgrades && componentHall.upgrades;
    strategy::World airborneOccupancy;
    strategy::Entity& airborneDrone =
        airborneOccupancy.createEntity("Drone", "construction_drone", 1);
    gameplay.initializeEntity(airborneDrone);
    airborneDrone.transform.position = {4.0F, 6.0F, 4.0F};
    valid = valid && !strategy::overlapsObject(
                         airborneOccupancy, gameplay, {4.0F, 4.0F}, 10.5F);
    strategy::Entity& groundWorker = airborneOccupancy.createEntity("Worker", "worker", 1);
    gameplay.initializeEntity(groundWorker);
    groundWorker.transform.position = {4.0F, 0.0F, 4.0F};
    valid = valid && strategy::overlapsObject(
                         airborneOccupancy, gameplay, {4.0F, 4.0F}, 10.5F);
    valid = valid &&
            std::abs(gameplay.resolve(
                         strategy::GameplayStat::movementSpeed, "germany", "unassigned", "worker") -
                     7.35F) < 0.001F;
    valid =
        valid && std::abs(gameplay.resolve(
                              strategy::GameplayStat::gatherRate, "brazil", "logistics", "worker") -
                          4.84F) < 0.001F;
    const float townTraining =
        gameplay.productionDuration("spain", "unassigned", "town_center", "construction_drone");
    valid = valid && gameplay.canTrain("town_center", "construction_drone") &&
            !gameplay.canTrain("town_center", "worker") &&
            !gameplay.canTrain("outpost", "worker") && townTraining > 0.0F;
    const float normalDroneTraining = gameplay.productionDuration(
        "united_states", "unassigned", "command_hub", "construction_drone");
    const float specializedDroneTraining = gameplay.productionDuration(
        "united_states", "rapid_deployment", "command_hub", "construction_drone");
    valid = valid && std::abs(normalDroneTraining - 10.0F) < 0.001F &&
            std::abs(specializedDroneTraining - 9.0F) < 0.001F;
    strategy::RuntimeModifierLayers orderedLayers;
    orderedLayers.permanentUpgrades.push_back({"test.permanent",
                                                strategy::GameplayStat::movementSpeed,
                                                {},
                                                strategy::ModifierOperation::overrideValue,
                                                2.0F,
                                                100});
    orderedLayers.producingBuildingUpgrades.push_back({"test.producer",
                                                       strategy::GameplayStat::movementSpeed,
                                                       {},
                                                       strategy::ModifierOperation::add,
                                                       3.0F,
                                                       100});
    orderedLayers.temporaryEffects.push_back({"test.temporary",
                                              strategy::GameplayStat::movementSpeed,
                                              {},
                                              strategy::ModifierOperation::multiply,
                                              2.0F,
                                              100});
    orderedLayers.powerState.push_back({"test.power",
                                        strategy::GameplayStat::movementSpeed,
                                        {},
                                        strategy::ModifierOperation::maximum,
                                        9.0F,
                                        100});
    valid = valid &&
            std::abs(gameplay.resolve(strategy::GameplayStat::movementSpeed,
                                      "germany",
                                      "rapid_deployment",
                                      "worker",
                                      {},
                                      orderedLayers) -
                     9.0F) < 0.001F;
    strategy::RuntimeModifierLayers domainLayers;
    strategy::ModifierTarget weaponTarget;
    weaponTarget.weaponTags = {"melee"};
    domainLayers.permanentUpgrades.push_back({"test.weapon_target",
                                              strategy::GameplayStat::attackDamage,
                                              weaponTarget,
                                              strategy::ModifierOperation::multiply,
                                              2.0F,
                                              100});
    strategy::ModifierTarget resourceTarget;
    resourceTarget.resourceTypes = {"alloy"};
    domainLayers.permanentUpgrades.push_back({"test.resource_target",
                                              strategy::GameplayStat::gatherRate,
                                              resourceTarget,
                                              strategy::ModifierOperation::multiply,
                                              2.0F,
                                              110});
    strategy::ModifierTarget powerTarget;
    powerTarget.powerDeviceTags = {"headquarters"};
    domainLayers.permanentUpgrades.push_back({"test.power_target",
                                              strategy::GameplayStat::productionSpeed,
                                              powerTarget,
                                              strategy::ModifierOperation::multiply,
                                              2.0F,
                                              120});
    valid = valid && std::abs(gameplay.resolve(strategy::GameplayStat::attackDamage,
                                               "united_states",
                                               "unassigned",
                                               "worker",
                                               {},
                                               domainLayers) -
                                    16.0F) <
                         0.001F &&
            std::abs(gameplay.resolve(strategy::GameplayStat::gatherRate,
                                      "united_states",
                                      "unassigned",
                                      "worker",
                                      {},
                                      domainLayers,
                                      strategy::ResourceId{"alloy"}) -
                     8.0F) < 0.001F &&
            std::abs(gameplay.resolve(strategy::GameplayStat::productionSpeed,
                                      "united_states",
                                      "unassigned",
                                      "command_hub",
                                      {},
                                      domainLayers) -
                     2.0F) < 0.001F;
    strategy::World world;
    const strategy::EntityId first = world.createEntity("First").id;
    const strategy::EntityId second = world.createEntity("Second", "house").id;
    valid = valid && first != second && world.size() == 2;
    valid = valid && world.findEntity(first) != nullptr;
    valid = valid && world.findEntity(second)->archetype.value == "house";
    valid = valid && world.destroyEntity(first) && world.findEntity(first) == nullptr;
    valid = valid && world.size() == 1;

    strategy::World navigationWorld;
    strategy::Entity& navigationObstacle =
        navigationWorld.createEntity("Blocker", "town_center", 0);
    const strategy::Terrain navigationTerrain{123U};
    strategy::Navigation navigation{navigationTerrain, gameplay, 13};
    glm::vec2 navigationOrigin{0.0F};
    bool foundNavigationPatch = false;
    const strategy::MapArea navigationMap{13};
    for (float centerZ = -navigationMap.halfExtent() + 42.0F;
         centerZ <= navigationMap.halfExtent() - 42.0F && !foundNavigationPatch;
         centerZ += strategy::Navigation::cellSize) {
        for (float centerX = -navigationMap.halfExtent() + 42.0F;
             centerX <= navigationMap.halfExtent() - 42.0F && !foundNavigationPatch;
             centerX += strategy::Navigation::cellSize) {
            bool traversable = true;
            for (float z = -12.0F; z <= 12.0F && traversable;
                 z += strategy::Navigation::cellSize)
                for (float x = -40.0F; x <= 40.0F; x += strategy::Navigation::cellSize)
                    if (navigationTerrain.traversalAt(centerX + x, centerZ + z) ==
                        strategy::TerrainTraversalClass::impassable) {
                        traversable = false;
                        break;
                    }
            if (traversable) {
                navigationOrigin = {centerX, centerZ};
                foundNavigationPatch = true;
            }
        }
    }
    valid = valid && foundNavigationPatch;
    navigationObstacle.transform.position = {navigationOrigin.x, 0.0F, navigationOrigin.y};
    valid = valid && navigation.cellsPerSide() ==
                           static_cast<int>(std::ceil(
                               strategy::MapArea{13}.extent() / strategy::Navigation::cellSize));
    const auto route = navigation.findPath(navigationTerrain, navigationWorld,
                                           {navigationOrigin.x - 18.0F, 0.0F, navigationOrigin.y},
                                           {navigationOrigin.x + 18.0F, 0.0F, navigationOrigin.y},
                                           strategy::collisionRadius(gameplay, "worker"),
                                           999);
    valid = valid && !route.empty();
    for (const glm::vec3& point : route) {
        const float safe =
            strategy::collisionRadius(gameplay, "town_center") +
            strategy::collisionRadius(gameplay, "worker");
        const glm::vec2 offset{point.x - navigationOrigin.x, point.z - navigationOrigin.y};
        valid = valid && glm::dot(offset, offset) >= safe * safe;
        valid = valid && navigationTerrain.traversalAt(point.x, point.z) !=
                           strategy::TerrainTraversalClass::impassable;
    }
    const glm::vec3 blockedDestination{navigationOrigin.x, 0.0F, navigationOrigin.y};
    const glm::vec3 blockedStart{navigationOrigin.x - 30.0F, 0.0F, navigationOrigin.y};
    const auto fallbackSearchesBefore = navigation.diagnostics().nearestFallbackSearches;
    const auto nearestReachableRoute = navigation.findPath(navigationTerrain, navigationWorld, blockedStart, blockedDestination,
        strategy::collisionRadius(gameplay, "worker"), 999);
    valid = valid && !nearestReachableRoute.empty() &&
            navigation.diagnostics().nearestFallbackSearches == fallbackSearchesBefore + 1;
    if (!nearestReachableRoute.empty()) {
        const glm::vec3 endpoint = nearestReachableRoute.back();
        valid = valid && strategy::signedDistance(
                strategy::spatialShape(gameplay, navigationObstacle),
                {endpoint.x, endpoint.z}) >= strategy::collisionRadius(gameplay, "worker") -
                                                0.01F;
        valid = valid && glm::distance(glm::vec2{endpoint.x, endpoint.z},
                                      glm::vec2{blockedDestination.x, blockedDestination.z}) <
                             glm::distance(glm::vec2{blockedStart.x, blockedStart.z},
                                           glm::vec2{blockedDestination.x,
                                                     blockedDestination.z});
    }
    const strategy::SpatialShape navigationTarget =
        strategy::spatialShape(gameplay, navigationObstacle);
    for (const glm::vec3 start : std::array<glm::vec3, 4>{
             glm::vec3{navigationOrigin.x - 30.0F, 0.0F, navigationOrigin.y},
             glm::vec3{navigationOrigin.x + 30.0F, 0.0F, navigationOrigin.y},
             glm::vec3{navigationOrigin.x, 0.0F, navigationOrigin.y - 30.0F},
             glm::vec3{navigationOrigin.x, 0.0F, navigationOrigin.y + 30.0F}}) {
        const auto interactionRoute = navigation.findPath(navigationTerrain, navigationWorld, start,
            strategy::NavigationGoalRegion{navigationTarget, 0.9F, {start.x, start.z},
                                           navigationObstacle.id},
            strategy::collisionRadius(gameplay, "worker"), 999);
        valid = valid && !interactionRoute.empty();
        if (!interactionRoute.empty()) {
            const glm::vec3 endpoint = interactionRoute.back();
            valid = valid && strategy::signedDistance(
                    navigationTarget, {endpoint.x, endpoint.z}) <= 1.55F;
        }
    }
    navigationObstacle.transform.rotationDegrees.y = 37.0F;
    const strategy::SpatialShape rotatedTarget =
        strategy::spatialShape(gameplay, navigationObstacle);
    const auto rotatedRoute = navigation.findPath(navigationTerrain, navigationWorld, {navigationOrigin.x - 32.0F, 0.0F, navigationOrigin.y + 7.0F},
        strategy::NavigationGoalRegion{rotatedTarget, 0.9F,
                                       {navigationOrigin.x - 32.0F, navigationOrigin.y + 7.0F},
                                       navigationObstacle.id, 42},
        1.25F, 42);
    valid = valid && !rotatedRoute.empty();
    if (!rotatedRoute.empty())
        valid = valid && strategy::signedDistance(
                rotatedTarget, {rotatedRoute.back().x, rotatedRoute.back().z}) <= 2.15F;

    strategy::Entity& sideBlocker =
        navigationWorld.createEntity("Side blocker", "alloy_processor", 0);
    sideBlocker.transform.position = {navigationOrigin.x - 19.0F, 0.0F, navigationOrigin.y};
    const auto blockedSideRoute = navigation.findPath(navigationTerrain, navigationWorld, {navigationOrigin.x - 36.0F, 0.0F, navigationOrigin.y},
        strategy::NavigationGoalRegion{rotatedTarget, 0.9F,
                                       {navigationOrigin.x - 36.0F, navigationOrigin.y},
                                       navigationObstacle.id, 43},
        strategy::collisionRadius(gameplay, "worker"), 43);
    valid = valid && !blockedSideRoute.empty();

    navigation.rebuildTerrain(navigationTerrain, 20);
    const strategy::TerrainGenerationDefinitions terrainDefinitions =
        strategy::TerrainGenerationDefinitions::load();
    const strategy::Terrain waterTerrain{
        0x5EED1234U, terrainDefinitions.activeGenerator(), true};
    strategy::Navigation waterNavigation{waterTerrain, gameplay, 20};
    // A fixed water-enabled terrain can legitimately have no legal corner starts.
    // Exercise the production retry sequence without weakening placement constraints.
    strategy::Terrain fourPlayerTerrain = waterTerrain;
    strategy::WorldGenerationProgress startDiagnostics;
    std::vector<strategy::StartingRegion> fourPlayerRegions;
    for (std::uint32_t attempt = 0; attempt < waterTerrain.maximumGenerationAttempts(); ++attempt) {
        const auto seed = strategy::retryTerrainSeed(0x5EED1234U, attempt);
        if (attempt > 0)
            fourPlayerTerrain = strategy::Terrain{seed, terrainDefinitions.activeGenerator(), true};
        try {
            fourPlayerRegions = strategy::selectStartingRegions(
                fourPlayerTerrain, gameplay, 20, 4, seed, &startDiagnostics);
            break;
        } catch (const strategy::StartingPlacementFailure&) {
            if (attempt + 1 == waterTerrain.maximumGenerationAttempts()) {
                std::cerr << startDiagnostics.diagnostics();
                throw;
            }
        }
    }
    valid = valid && fourPlayerRegions.size() == 4;
    const float startChunkWidth = static_cast<float>(strategy::Terrain::chunkCellCount) *
                                  strategy::Terrain::spacing;
    const strategy::MapArea fourPlayerMap{20};
    for (std::size_t left = 0; left < fourPlayerRegions.size(); ++left) {
        valid = valid && fourPlayerRegions[left].chunk.x > 0 &&
                fourPlayerRegions[left].chunk.y > 0 &&
                fourPlayerRegions[left].chunk.x < 19 &&
                fourPlayerRegions[left].chunk.y < 19 &&
                std::abs(fourPlayerRegions[left].anchor.x) <=
                    fourPlayerMap.halfExtent() - startChunkWidth &&
                std::abs(fourPlayerRegions[left].anchor.y) <=
                    fourPlayerMap.halfExtent() - startChunkWidth &&
                fourPlayerRegions[left].landComponent ==
                    fourPlayerRegions.front().landComponent &&
                fourPlayerRegions[left].connectedLandCells >=
                    static_cast<std::uint32_t>(std::ceil(
                        std::pow(fourPlayerMap.extent() / strategy::Terrain::semanticCellSize,
                                 2.0F) *
                        fourPlayerTerrain.minimumStartingLandFraction()));
        for (std::size_t right = left + 1; right < fourPlayerRegions.size(); ++right)
            valid = valid && glm::distance(fourPlayerRegions[left].anchor,
                                           fourPlayerRegions[right].anchor) >=
                fourPlayerMap.extent() * gameplay.matchRules().minimumOpponentSeparationNormalized;
    }
    glm::vec3 shoreLand{0.0F}, shoreWater{0.0F};
    bool foundShore = false;
    const strategy::MapArea waterNavigationMap{20};
    for (float z = -waterNavigationMap.halfExtent() + strategy::Navigation::cellSize;
         z < waterNavigationMap.halfExtent() - strategy::Navigation::cellSize && !foundShore;
         z += strategy::Navigation::cellSize)
        for (float x = -waterNavigationMap.halfExtent() + strategy::Navigation::cellSize;
             x < waterNavigationMap.halfExtent() - strategy::Navigation::cellSize;
             x += strategy::Navigation::cellSize) {
            const float landCost = waterTerrain.movementCostAt(
                x, z, strategy::movementDomainBit(strategy::MovementDomain::land));
            const float waterCost = waterTerrain.movementCostAt(
                x + strategy::Navigation::cellSize, z,
                strategy::movementDomainBit(strategy::MovementDomain::water));
            if (landCost > 0.0F && waterCost > 0.0F) {
                shoreLand = {x, 0.0F, z};
                shoreWater = {x + strategy::Navigation::cellSize, 0.0F, z};
                foundShore = true;
                break;
            }
        }
    valid = valid && foundShore;
    if (foundShore) {
        const auto landIntoWater = waterNavigation.findPath(waterTerrain, navigationWorld, shoreLand, shoreWater, 0.0F, 999,
            {strategy::movementDomainBit(strategy::MovementDomain::land), true});
        const auto waterIntoLand = waterNavigation.findPath(waterTerrain, navigationWorld, shoreWater, shoreLand, 0.0F, 999,
            {strategy::movementDomainBit(strategy::MovementDomain::water), true});
        const auto amphibiousCrossing = waterNavigation.findPath(waterTerrain, navigationWorld, shoreLand, shoreWater, 0.0F, 999,
            {static_cast<strategy::MovementDomainMask>(
                 strategy::movementDomainBit(strategy::MovementDomain::land) |
                 strategy::movementDomainBit(strategy::MovementDomain::water)),
             true});
        const auto airCrossing = waterNavigation.findPath(waterTerrain, navigationWorld, shoreLand, shoreWater, 0.0F, 999,
            {strategy::movementDomainBit(strategy::MovementDomain::air), true});
        valid = valid && !landIntoWater.empty() && !waterIntoLand.empty() &&
                !amphibiousCrossing.empty() && !airCrossing.empty();
        if (!landIntoWater.empty())
            valid = valid && waterTerrain.movementCostAt(
                    landIntoWater.back().x, landIntoWater.back().z,
                    strategy::movementDomainBit(strategy::MovementDomain::land)) > 0.0F;
        if (!waterIntoLand.empty())
            valid = valid && waterTerrain.movementCostAt(
                    waterIntoLand.back().x, waterIntoLand.back().z,
                    strategy::movementDomainBit(strategy::MovementDomain::water)) > 0.0F;
    }
    glm::vec3 impassableDestination{0.0F};
    bool foundImpassable = false;
    const strategy::MapArea fullNavigationMap{20};
    for (float z = -fullNavigationMap.halfExtent();
         z < fullNavigationMap.halfExtent() && !foundImpassable;
         z += strategy::Navigation::cellSize)
        for (float x = -fullNavigationMap.halfExtent(); x < fullNavigationMap.halfExtent();
             x += strategy::Navigation::cellSize)
            if (navigationTerrain.traversalAt(x, z) ==
                strategy::TerrainTraversalClass::impassable) {
                impassableDestination = {x, 0.0F, z};
                foundImpassable = true;
                break;
            }
    if (foundImpassable) {
        const auto droneRoute = navigation.findPath(navigationTerrain, navigationWorld,
            {navigationOrigin.x - 18.0F, 0.0F, navigationOrigin.y},
            impassableDestination, 0.0F, 999,
            strategy::NavigationProfile{strategy::movementDomainBit(
                                            strategy::MovementDomain::air),
                                        true});
        valid = valid && !droneRoute.empty();
        if (!droneRoute.empty())
            valid = valid && navigationTerrain.movementCostAt(
                    droneRoute.back().x, droneRoute.back().z,
                    strategy::movementDomainBit(strategy::MovementDomain::air)) > 0.0F;
    }

    navigation.rebuildTerrain(navigationTerrain, 17);
    valid = valid && navigation.cellsPerSide() == static_cast<int>(std::ceil(
                           strategy::MapArea{17}.extent() / strategy::Navigation::cellSize));
    if (!valid) {
        std::cerr << "Game system validation failed in navigation section: patch="
                  << foundNavigationPatch << " route=" << route.size()
                  << " rotated=" << rotatedRoute.size()
                  << " blocked-side=" << blockedSideRoute.size()
                  << " impassable=" << foundImpassable << '\n';
        return 1;
    }

    strategy::RtsCamera camera;
    const auto originalFocus = camera.focus();
    camera.pan(1.0F, 0.0F, 1.0F);
    valid = valid && camera.focus().z < originalFocus.z;

    strategy::RtsCamera rotatedCamera;
    rotatedCamera.orbit(-90.0F / 0.28F, 0.0F);
    const auto rotatedStart = rotatedCamera.focus();
    rotatedCamera.pan(1.0F, 0.0F, 1.0F);
    valid = valid && rotatedCamera.focus().x < rotatedStart.x;
    const auto beforeStrafe = rotatedCamera.focus();
    rotatedCamera.pan(0.0F, 1.0F, 1.0F);
    valid = valid && rotatedCamera.focus().z < beforeStrafe.z;
    camera.orbit(10000.0F, 10000.0F);
    valid = valid && camera.pitchDegrees() >= 18.0F && camera.pitchDegrees() <= 78.0F;
    camera.zoom(10000.0F);
    valid = valid && camera.distance() == 16.0F;
    camera.zoom(-10000.0F);
    valid = valid && camera.distance() == 120.0F;

    strategy::ThirdPersonCamera thirdPerson;
    const auto thirdPersonView = thirdPerson.view(16.0F / 9.0F, {2.0F, 3.0F, 4.0F});
    valid = valid && thirdPersonView.position.y > 3.0F;
    valid = valid && thirdPersonView.detailDistance < camera.distance();
    const glm::vec2 thirdPersonForward = thirdPerson.groundMovement(1.0F, 0.0F);
    valid = valid && std::abs(glm::length(thirdPersonForward) - 1.0F) < 0.002F;

    strategy::GameSession session{gameplay, 123U};
    strategy::Entity* playerOneUnit = nullptr;
    strategy::Entity* playerTwoUnit = nullptr;
    std::size_t playerOneHubs = 0, playerTwoHubs = 0;
    std::size_t playerOneDrones = 0, playerTwoDrones = 0;
    for (strategy::Entity& candidate : session.world().entities()) {
        if (candidate.archetype.value == "worker" && candidate.authority.owner == 1)
            playerOneUnit = &candidate;
        if (candidate.archetype.value == "worker" && candidate.authority.owner == 2)
            playerTwoUnit = &candidate;
        if (candidate.archetype.value == "command_hub") {
            if (candidate.authority.owner == 1) ++playerOneHubs;
            if (candidate.authority.owner == 2) ++playerTwoHubs;
        }
        if (candidate.archetype.value == "construction_drone") {
            if (candidate.authority.owner == 1) ++playerOneDrones;
            if (candidate.authority.owner == 2) ++playerTwoDrones;
        }
    }
    valid = valid && playerOneUnit != nullptr && playerTwoUnit != nullptr;
    valid = valid && playerOneHubs == 1 && playerTwoHubs == 1 &&
            playerOneDrones == 1 && playerTwoDrones == 1;
    valid = valid && playerOneUnit && playerOneUnit->unitControl &&
            gameplay.permitsDirectControl(*playerOneUnit) && !playerOneUnit->gatherer;
    valid = valid && playerTwoUnit && playerTwoUnit->unitControl &&
            gameplay.permitsDirectControl(*playerTwoUnit) && !playerTwoUnit->gatherer;
    if (playerOneHubs != 1 || playerTwoHubs != 1 || playerOneDrones != 1 ||
        playerTwoDrones != 1 || !playerOneUnit || playerOneUnit->gatherer ||
        !playerTwoUnit || playerTwoUnit->gatherer)
        std::cerr << "Starting roster validation failed\n";
    valid = valid && session.players().players().size() == 2;

    const auto verifyOpposingStarts = [&](std::uint32_t chunks) {
        strategy::GameSession sized{gameplay, 123U, "spain", "japan", "unassigned",
                                    "unassigned", chunks};
        if (sized.startingAnchors().size() != 2) return false;
        const strategy::MapArea map{chunks};
        const float edgeChunk = static_cast<float>(strategy::Terrain::chunkCellCount) *
                                strategy::Terrain::spacing;
        const glm::vec2 delta = sized.startingAnchors()[0] - sized.startingAnchors()[1];
        return glm::length(delta) >= map.extent() * gameplay.matchRules().minimumOpponentSeparationNormalized &&
               std::all_of(sized.startingAnchors().begin(), sized.startingAnchors().end(),
                           [&](glm::vec2 anchor) {
                               return std::abs(anchor.x) <= map.halfExtent() - edgeChunk * 2.0F &&
                                      std::abs(anchor.y) <= map.halfExtent() - edgeChunk * 2.0F;
                           });
    };
    valid = valid && verifyOpposingStarts(10) && verifyOpposingStarts(20);

    strategy::GameSession replayA{gameplay, 123U}, replayB{gameplay, 123U};
    valid = valid && replayA.stateChecksum() == replayB.stateChecksum();
    const strategy::PlayerCommand wireCommand{
        1, 50, strategy::MoveUnitCommand{1, {-12.0F, 0.0F, -10.0F}}};
    const auto encoded = strategy::CommandCodec::encode(wireCommand);
    const auto decoded = strategy::CommandCodec::decode(encoded);
    valid = valid && decoded && decoded->player == wireCommand.player &&
            decoded->sequence == wireCommand.sequence &&
            std::holds_alternative<strategy::MoveUnitCommand>(decoded->payload) &&
            std::get<strategy::MoveUnitCommand>(decoded->payload).destination ==
                std::get<strategy::MoveUnitCommand>(wireCommand.payload).destination;
    if (decoded) {
        const bool replaySubmitted = replayA.submit(*decoded) && replayB.submit(*decoded);
        valid = replaySubmitted && valid;
        replayA.advanceTicks(12);
        replayB.advanceTicks(12);
        valid = valid && replayA.stateChecksum() == replayB.stateChecksum();
        if (strategy::Entity* cached = replayB.world().findEntity(1))
            cached->transient.navigationPath.push_back({999.0F, 0.0F, 999.0F});
        valid = valid && replayA.stateChecksum() == replayB.stateChecksum();
    }
    const strategy::PlayerCommand recipeWireCommand{
        1, 51, strategy::StartRecipeCommand{1, "town_center.train_construction_drone"}};
    const auto encodedRecipe = strategy::CommandCodec::encode(recipeWireCommand);
    const auto decodedRecipe = strategy::CommandCodec::decode(encodedRecipe);
    (void)decodedRecipe;
    const strategy::PlayerCommand placementWireCommand{
        1,
        52,
        strategy::PlaceBuildingCommand{7,
                                       "construct.command_hub",
                                       {12.0F, 0.0F, -9.0F},
                                       {7, 11, 15}}};
    const auto encodedPlacement = strategy::CommandCodec::encode(placementWireCommand);
    const auto decodedPlacement = strategy::CommandCodec::decode(encodedPlacement);
    valid = valid && decodedPlacement &&
            std::holds_alternative<strategy::PlaceBuildingCommand>(decodedPlacement->payload) &&
            std::get<strategy::PlaceBuildingCommand>(decodedPlacement->payload).builders ==
                std::vector<strategy::EntityId>{7, 11, 15};
    const strategy::PlayerCommand cancelWireCommand{
        1, 53, strategy::CancelProductionCommand{7, 3}};
    const auto decodedCancel =
        strategy::CommandCodec::decode(strategy::CommandCodec::encode(cancelWireCommand));
    valid = valid && decodedCancel &&
            std::holds_alternative<strategy::CancelProductionCommand>(decodedCancel->payload) &&
            std::get<strategy::CancelProductionCommand>(decodedCancel->payload).queueIndex == 3;
    const strategy::PlayerCommand cancelConstructionWireCommand{
        1, 54, strategy::CancelConstructionCommand{23}};
    const auto decodedConstructionCancel = strategy::CommandCodec::decode(
        strategy::CommandCodec::encode(cancelConstructionWireCommand));
    valid = valid && decodedConstructionCancel &&
            std::holds_alternative<strategy::CancelConstructionCommand>(
                decodedConstructionCancel->payload) &&
            std::get<strategy::CancelConstructionCommand>(
                decodedConstructionCancel->payload).entity == 23;
    const auto decodedRecharge = strategy::CommandCodec::decode(strategy::CommandCodec::encode(
        {1, 55, strategy::RechargeCommand{7}}));
    const auto decodedStop = strategy::CommandCodec::decode(strategy::CommandCodec::encode(
        {1, 56, strategy::StopUnitCommand{7}}));
    valid = valid && decodedRecharge && decodedStop &&
            std::holds_alternative<strategy::RechargeCommand>(decodedRecharge->payload) &&
            std::holds_alternative<strategy::StopUnitCommand>(decodedStop->payload);
    const auto decodedGather = strategy::CommandCodec::decode(strategy::CommandCodec::encode(
        {1, 57, strategy::GatherResourceCommand{7, 80, 90}}));
    const auto decodedDelivery = strategy::CommandCodec::decode(strategy::CommandCodec::encode(
        {1, 58, strategy::DeliverResourceCommand{7, 90}}));
    const auto decodedPreference = strategy::CommandCodec::decode(strategy::CommandCodec::encode(
        {1, 59, strategy::SetPreferredProcessorCommand{7, 90}}));
    const auto decodedOutput = strategy::CommandCodec::decode(strategy::CommandCodec::encode(
        {1, 60, strategy::SetDeliveryOutputCommand{7, "fuel"}}));
    valid = valid && decodedGather && decodedDelivery && decodedPreference && decodedOutput &&
            std::get<strategy::GatherResourceCommand>(decodedGather->payload).processor == 90 &&
            std::get<strategy::DeliverResourceCommand>(decodedDelivery->payload).processor == 90 &&
            std::get<strategy::SetPreferredProcessorCommand>(decodedPreference->payload).processor == 90 &&
            std::get<strategy::SetDeliveryOutputCommand>(decodedOutput->payload).output == "fuel";
    const auto decodedConnect = strategy::CommandCodec::decode(strategy::CommandCodec::encode(
        {1, 61, strategy::ConnectPowerCommand{7, 90}}));
    const auto decodedDisconnect = strategy::CommandCodec::decode(strategy::CommandCodec::encode(
        {1, 62, strategy::DisconnectPowerCommand{7, 90}}));
    const auto decodedPriority = strategy::CommandCodec::decode(strategy::CommandCodec::encode(
        {1, 63, strategy::SetPowerPriorityCommand{7, strategy::PowerPriority::high}}));
    const auto decodedEnabled = strategy::CommandCodec::decode(strategy::CommandCodec::encode(
        {1, 64, strategy::SetPowerEnabledCommand{7, false}}));
    const auto decodedDischarge = strategy::CommandCodec::decode(strategy::CommandCodec::encode(
        {1, 65, strategy::SetPowerDischargeEnabledCommand{7, false}}));
    const auto decodedConsumption = strategy::CommandCodec::decode(strategy::CommandCodec::encode(
        {1, 66, strategy::SetPowerConsumptionEnabledCommand{7, false}}));
    const auto decodedPowerOutput = strategy::CommandCodec::decode(strategy::CommandCodec::encode(
        {1, 67, strategy::SetPowerOutputEnabledCommand{7, false}}));
    valid = valid && decodedConnect && decodedDisconnect && decodedPriority && decodedEnabled &&
            decodedDischarge && decodedConsumption && decodedPowerOutput &&
            !std::get<strategy::SetPowerConsumptionEnabledCommand>(decodedConsumption->payload).enabled &&
            !std::get<strategy::SetPowerOutputEnabledCommand>(decodedPowerOutput->payload).enabled &&
            std::get<strategy::ConnectPowerCommand>(decodedConnect->payload).target == 90 &&
            std::get<strategy::DisconnectPowerCommand>(decodedDisconnect->payload).target == 90 &&
            std::get<strategy::SetPowerPriorityCommand>(decodedPriority->payload).priority ==
                strategy::PowerPriority::high &&
            !std::get<strategy::SetPowerEnabledCommand>(decodedEnabled->payload).enabled &&
            !std::get<strategy::SetPowerDischargeEnabledCommand>(decodedDischarge->payload).enabled;
    std::size_t resourceCount = 0;
    float minimumGeneratedCapacity = std::numeric_limits<float>::max();
    float maximumGeneratedCapacity = 0.0F;
    bool foundAsymmetricResource = false;
    const strategy::Terrain sessionResourceTerrain{session.terrainSeed()};
    for (const strategy::Entity& resource : session.world().entities()) {
        if (resource.authority.owner != 0 || !resource.resource)
            continue;
        ++resourceCount;
        const auto* definition = gameplay.resource(
            strategy::ResourceArchetypeId{resource.archetype.value});
        const auto* generatedField = gameplay.resourceFieldForNode(
            strategy::ResourceArchetypeId{resource.archetype.value});
        if (!definition || !generatedField) {
            valid = false;
            continue;
        }
        const auto& generation = generatedField->generation;
        const auto& sample = sessionResourceTerrain.sampleAt(
            resource.transform.position.x, resource.transform.position.z);
        valid = valid && (sample.tags & generation.requiredTerrainTags) ==
                    generation.requiredTerrainTags &&
                (sample.tags & generation.forbiddenTerrainTags) == 0 &&
                !sample.submerged && sample.slopeDegrees <= generation.maximumSlope;
        minimumGeneratedCapacity = std::min(minimumGeneratedCapacity,
                                             resource.resource.remaining);
        maximumGeneratedCapacity = std::max(maximumGeneratedCapacity,
                                             resource.resource.remaining);
        const bool hasMirror = std::any_of(
            session.world().entities().begin(), session.world().entities().end(),
            [&](const strategy::Entity& other) {
                return other.id != resource.id && other.archetype == resource.archetype &&
                       std::abs(other.transform.position.x + resource.transform.position.x) < 0.01F &&
                       std::abs(other.transform.position.z + resource.transform.position.z) < 0.01F;
            });
        foundAsymmetricResource = foundAsymmetricResource || !hasMirror;
    }
    valid = valid && resourceCount >= 20 && foundAsymmetricResource &&
            maximumGeneratedCapacity > minimumGeneratedCapacity;
    std::vector<const strategy::Entity*> generatedResourceNodes;
    for (const strategy::Entity& entity : session.world().entities())
        if (entity.authority.owner == 0 && entity.resource)
            generatedResourceNodes.push_back(&entity);
    for (std::size_t leftIndex = 0; leftIndex < generatedResourceNodes.size(); ++leftIndex)
        for (std::size_t rightIndex = leftIndex + 1;
             rightIndex < generatedResourceNodes.size(); ++rightIndex) {
            const strategy::Entity& leftNode = *generatedResourceNodes[leftIndex];
            const strategy::Entity& rightNode = *generatedResourceNodes[rightIndex];
            const float required = gameplay.collisionRadius(leftNode.archetype.value) +
                                   gameplay.collisionRadius(rightNode.archetype.value);
            const glm::vec2 delta{leftNode.transform.position.x - rightNode.transform.position.x,
                                  leftNode.transform.position.z - rightNode.transform.position.z};
            valid = valid && glm::length(delta) + 0.001F >= required;
        }
    valid = valid && session.startingAnchors().size() == 2;
    const float chunkWidth = static_cast<float>(strategy::Terrain::chunkCellCount) *
                             strategy::Terrain::spacing;
    const strategy::MapArea sessionMap{session.mapChunksPerSide()};
    for (const glm::vec2 base : session.startingAnchors()) {
        // Starting anchors reserve two complete border chunks on both axes.
        valid = valid && std::abs(base.x) <= sessionMap.halfExtent() - chunkWidth * 2.0F &&
                std::abs(base.y) <= sessionMap.halfExtent() - chunkWidth * 2.0F;
        float startingScrap = 0, startingOil = 0;
        const auto anchorIndex = static_cast<std::uint32_t>(std::find(session.startingAnchors().begin(),
            session.startingAnchors().end(), base) - session.startingAnchors().begin()) + 1;
        for (const auto& field : session.resourceLayout().fields) {
            if (field.startingPlayer != anchorIndex) continue;
            if (field.definition.value == "scrap_field") startingScrap += field.capacity;
            if (field.definition.value == "oil_field") startingOil += field.capacity;
        }
        valid = valid && startingScrap == 600 && startingOil == 400;
    }
    const glm::vec2 anchorDelta = session.startingAnchors()[0] - session.startingAnchors()[1];
    valid = valid && glm::length(anchorDelta) >= sessionMap.extent() * gameplay.matchRules().minimumOpponentSeparationNormalized;

    strategy::GameSession configuredMatch{gameplay, 123U, "spain", "japan",
        "unassigned", "unassigned", 20, 2.0F, 1.5F};
    valid = valid &&
            configuredMatch.players().find(1)->resources.at("alloy") == 300.0F &&
            configuredMatch.players().find(2)->resources.at("alloy") == 300.0F;
    std::size_t configuredResourceCount = 0;
    for (const strategy::Entity& entity : configuredMatch.world().entities())
        if (entity.authority.owner == 0 && entity.resource) ++configuredResourceCount;
    valid = valid && configuredResourceCount > resourceCount;
    // The default match seed and medium map include asymmetric coastlines. Guaranteed opening
    // resources must use the land-aware fallback rather than requiring mirrored valid cells.
    strategy::GameSession defaultWaterMatch{gameplay, 0x5EED1234U, "spain", "japan",
        "unassigned", "unassigned", 15};
    std::size_t defaultScrapCount = 0;
    for (const strategy::Entity& entity : defaultWaterMatch.world().entities())
        if (entity.resource && entity.resource.type == "scrap")
            ++defaultScrapCount;
    valid = valid && defaultScrapCount >= 4;
    const auto playerOneStart = playerOneUnit->transform.position;
    valid = session.submit({1, 1, strategy::PossessUnitCommand{playerTwoUnit->id}}) && valid;
    valid = session.submit({1, 2, strategy::PossessUnitCommand{playerOneUnit->id}}) && valid;
    valid = session.submit(
                         {1, 3, strategy::DirectUnitInputCommand{playerOneUnit->id, {1.0F, 0.0F}}}) && valid;
    valid = !session.submit({1, 3, strategy::ReleaseUnitCommand{playerOneUnit->id}}) && valid;
    session.update(strategy::GameSession::fixedTickSeconds);
    valid = valid && playerTwoUnit->authority.directController == 0;
    valid = valid && playerOneUnit->authority.directController == 1;
    valid = valid && playerOneUnit->transform.position.x > playerOneStart.x;
    const strategy::EntityId movingId = playerOneUnit->id;
    const glm::vec3 beforeCollision = playerOneUnit->transform.position;
    strategy::Entity& obstacle = session.world().createEntity("Obstacle", "town_center", 0);
    obstacle.transform.position = {beforeCollision.x +
                                       strategy::collisionRadius(gameplay, "worker") +
                                       strategy::collisionRadius(gameplay, "town_center") + 0.1F,
                                   0.0F,
                                   beforeCollision.z};
    valid =
        session.submit({1, 4, strategy::DirectUnitInputCommand{movingId, {1.0F, 0.0F}}}) && valid;
    session.update(strategy::GameSession::fixedTickSeconds);
    playerOneUnit = session.world().findEntity(movingId);
    valid = valid && std::abs(playerOneUnit->transform.position.x - beforeCollision.x) < 0.001F;
    std::size_t dronesBefore = 0;
    strategy::EntityId hallId = 0;
    for (strategy::Entity& entity : session.world().entities()) {
        if (entity.archetype.value == "construction_drone" && entity.authority.owner == 1)
            ++dronesBefore;
        if (entity.archetype.value == "command_hub" && entity.authority.owner == 1) {
            hallId = entity.id;
            entity.production.productionSpeedMultiplier = 1000.0F;
        }
    }
    const bool startingHubQueued = session.submit(
        {1, 6,
         strategy::StartRecipeCommand{hallId, "command_hub.train_construction_drone"}});
    valid = startingHubQueued && valid;
    for (int tick = 0; tick < 460; ++tick)
        session.update(strategy::GameSession::fixedTickSeconds);
    const strategy::Entity* upgradedHall = session.world().findEntity(hallId);
    std::size_t dronesAfter = 0;
    for (const strategy::Entity& entity : session.world().entities())
        if (entity.archetype.value == "construction_drone" && entity.authority.owner == 1)
            ++dronesAfter;
    valid = valid && upgradedHall && dronesAfter == dronesBefore + 1;
    if (!startingHubQueued || !upgradedHall || dronesAfter != dronesBefore + 1)
        std::cerr << "Starting command hub production validation failed\n";

    strategy::GameSession recipeSession{gameplay, 654U};
    recipeSession.replaceWorld({}, 654U);
    strategy::Entity& commandHubEntity =
        recipeSession.world().createEntity("Command Hub", "command_hub", 1);
    gameplay.initializeEntity(commandHubEntity);
    commandHubEntity.transform.position = {0.0F, 0.0F, 0.0F};
    const auto enabledPowerChecksum = recipeSession.stateChecksum();
    commandHubEntity.power.consumptionEnabled = false;
    valid = valid && recipeSession.stateChecksum() != enabledPowerChecksum;
    commandHubEntity.power.consumptionEnabled = true;
    commandHubEntity.power.outputEnabled = false;
    valid = valid && recipeSession.stateChecksum() != enabledPowerChecksum;
    commandHubEntity.power.outputEnabled = true;
    valid = valid && recipeSession.stateChecksum() == enabledPowerChecksum;
    recipeSession.players().find(1)->resources["alloy"] = 75.0F;
    valid = recipeSession.submit(
                         {1,
                          1,
                          strategy::StartRecipeCommand{
                              commandHubEntity.id,
                              "command_hub.train_construction_drone"}}) && valid;
    valid = recipeSession.submit({1, 2, strategy::SetPowerConsumptionEnabledCommand{commandHubEntity.id, false}}) && valid;
    recipeSession.advanceTicks();
    const auto pausedRemaining = commandHubEntity.production.queue.front().remainingTicks;
    valid = recipeSession.submit({1, 3, strategy::SetPowerOutputEnabledCommand{commandHubEntity.id, false}}) && valid;
    recipeSession.advanceTicks();
    if (commandHubEntity.production.queue.front().remainingTicks != pausedRemaining ||
        commandHubEntity.power.consumptionEnabled || commandHubEntity.power.outputEnabled) {
        std::cerr << "Independent power controls did not pause local production\n";
        valid = false;
    }
    valid = recipeSession.submit({1, 4, strategy::SetPowerConsumptionEnabledCommand{commandHubEntity.id, true}}) && valid;
    recipeSession.advanceTicks();
    if (commandHubEntity.production.queue.front().remainingTicks >= pausedRemaining ||
        commandHubEntity.power.outputEnabled) {
        std::cerr << "Local production did not resume with output still disabled\n";
        valid = false;
    }
    recipeSession.advanceTicks(300);
    std::size_t constructedDrones = 0;
    for (const strategy::Entity& entity : recipeSession.world().entities())
        if (entity.archetype.value == "construction_drone" && entity.authority.owner == 1)
            ++constructedDrones;
    valid = valid && constructedDrones == 1 &&
            recipeSession.players().find(1)->resources.at("alloy") == 0.0F;

    strategy::Entity& researcher =
        recipeSession.world().createEntity("Outpost", "outpost", 1);
    gameplay.initializeEntity(researcher);
    valid = recipeSession.submit(
                {1, 5, strategy::StartUpgradeCommand{researcher.id, "production.efficient_training"}}) && valid;
    recipeSession.advanceTicks(300);
    valid = valid && researcher.upgrades &&
            researcher.upgrades.levels["production.efficient_training"] == 1;
    strategy::ProductionOrder cancellableUpgrade;
    cancellableUpgrade.kind = strategy::ProductionKind::improveTraining;
    cancellableUpgrade.upgradeId = "production.efficient_training";
    cancellableUpgrade.durationTicks = 300;
    cancellableUpgrade.remainingTicks = 200;
    cancellableUpgrade.reservedCosts["alloy"] = 12.0F;
    researcher.production.queue.push_back(cancellableUpgrade);
    const float materialsBeforeRefund =
        recipeSession.players().find(1)->resources["alloy"];
    valid = recipeSession.submit(
                {1, 6, strategy::CancelProductionCommand{researcher.id, 0}}) && valid;
    recipeSession.advanceTicks();
    valid = valid && researcher.production.queue.empty() &&
            recipeSession.players().find(1)->resources["alloy"] ==
                materialsBeforeRefund + 12.0F;

    strategy::ProductionOrder cancellableUnit;
    cancellableUnit.kind = strategy::ProductionKind::trainCharacter;
    cancellableUnit.productId = "construction_drone";
    cancellableUnit.durationTicks = 300;
    cancellableUnit.remainingTicks = 200;
    cancellableUnit.reservedCosts["alloy"] = 25.0F;
    researcher.production.queue.push_back(cancellableUnit);
    const float materialsBeforeUnitRefund =
        recipeSession.players().find(1)->resources["alloy"];
    valid = recipeSession.submit(
                {1, 7, strategy::CancelProductionCommand{researcher.id, 0}}) && valid;
    recipeSession.advanceTicks();
    valid = valid && researcher.production.queue.empty() &&
            recipeSession.players().find(1)->resources["alloy"] ==
                materialsBeforeUnitRefund + 25.0F;

    strategy::GameSession constructionPowerSession{gameplay, 999U};
    constructionPowerSession.replaceWorld({}, 999U);
    strategy::Entity& powerDrone = constructionPowerSession.world().createEntity(
        "Builder", "construction_drone", 1);
    gameplay.initializeEntity(powerDrone);
    powerDrone.transform.position = {0.0F, 6.0F, 0.0F};
    const strategy::EntityId powerDroneId = powerDrone.id;
    strategy::Entity& poweredBuild = constructionPowerSession.world().createEntity(
        "Generator", "basic_generator", 1);
    gameplay.initializeEntity(poweredBuild);
    poweredBuild.transform.position = {0.0F, 0.0F, 0.0F};
    poweredBuild.construction.emplace();
    poweredBuild.construction.recipeId = "construct.basic_generator";
    poweredBuild.construction.powerRequired = 100.0F;
    const strategy::EntityId poweredBuildId = poweredBuild.id;
    const float batteryBeforeConstruction =
        constructionPowerSession.world().findEntity(powerDroneId)->battery.charge;
    valid = constructionPowerSession.submit(
                {1, 1, strategy::ConstructCommand{powerDroneId, poweredBuildId}}) && valid;
    constructionPowerSession.advanceTicks();
    const strategy::Entity* updatedDrone = constructionPowerSession.world().findEntity(powerDroneId);
    const strategy::Entity* updatedBuild = constructionPowerSession.world().findEntity(poweredBuildId);
    valid = valid && updatedDrone && updatedBuild &&
            updatedBuild->construction.powerProgress == 2.0F &&
            updatedBuild->health &&
            std::abs(updatedBuild->health.current - updatedBuild->health.maximum * 0.02F) < 0.001F &&
            updatedDrone->battery.charge == batteryBeforeConstruction - 1.0F;

    strategy::Entity& chargingHub = constructionPowerSession.world().createEntity(
        "Command Hub", "command_hub", 1);
    gameplay.initializeEntity(chargingHub);
    chargingHub.transform.position = {0.0F, 0.0F, 0.0F};
    strategy::Entity* rechargingDrone =
        constructionPowerSession.world().findEntity(powerDroneId);
    rechargingDrone->battery.charge = 98.0F;
    valid = constructionPowerSession.submit(
                {1, 2, strategy::RechargeCommand{powerDroneId}}) && valid;
    constructionPowerSession.advanceTicks();
    rechargingDrone = constructionPowerSession.world().findEntity(powerDroneId);
    valid = valid && !rechargingDrone->battery.returningToCharge &&
            !rechargingDrone->battery.hasSuspendedOrder &&
            rechargingDrone->unitControl.order == strategy::UnitOrderKind::construct;

    rechargingDrone->battery.charge = 10.0F;
    valid = constructionPowerSession.submit(
                {1, 3, strategy::MoveUnitCommand{powerDroneId, {20.0F, 6.0F, 20.0F}}}) && valid;
    constructionPowerSession.advanceTicks();
    rechargingDrone = constructionPowerSession.world().findEntity(powerDroneId);
    valid = valid && !rechargingDrone->battery.returningToCharge &&
            rechargingDrone->unitControl.order == strategy::UnitOrderKind::move;

    strategy::Entity* depletedDrone =
        constructionPowerSession.world().findEntity(powerDroneId);
    depletedDrone->battery.charge = 0.0F;
    const glm::vec3 depletedPosition = depletedDrone->transform.position;
    valid = constructionPowerSession.submit(
                {1, 4, strategy::MoveUnitCommand{powerDroneId, {20.0F, 6.0F, 20.0F}}}) && valid;
    constructionPowerSession.advanceTicks();
    valid = valid && constructionPowerSession.world().findEntity(powerDroneId)->transform.position ==
                           depletedPosition &&
            constructionPowerSession.world().findEntity(powerDroneId)->battery.returningToCharge;
    const strategy::EntityId chargingHubId = chargingHub.id;
    constructionPowerSession.world().destroyEntity(chargingHubId);
    constructionPowerSession.advanceTicks();
    valid = valid &&
            constructionPowerSession.world().findEntity(powerDroneId)->unitControl.order ==
                strategy::UnitOrderKind::stranded;
    strategy::Entity& replacementHub = constructionPowerSession.world().createEntity(
        "Replacement Hub", "command_hub", 1);
    gameplay.initializeEntity(replacementHub);
    replacementHub.transform.position = {30.0F, 0.0F, 0.0F};
    constructionPowerSession.advanceTicks();
    valid = valid &&
            constructionPowerSession.world().findEntity(powerDroneId)->unitControl.order ==
                strategy::UnitOrderKind::returningToCharge;
    valid = constructionPowerSession.submit(
                {1, 5, strategy::StopUnitCommand{powerDroneId}}) && valid;
    constructionPowerSession.advanceTicks();
    valid = valid &&
            constructionPowerSession.world().findEntity(powerDroneId)->unitControl.order ==
                strategy::UnitOrderKind::idle &&
            !constructionPowerSession.world().findEntity(powerDroneId)->battery.returningToCharge;

    strategy::Entity& unfinished =
        recipeSession.world().createEntity("Unfinished Hub", "command_hub", 1);
    gameplay.initializeEntity(unfinished);
    unfinished.construction.emplace();
    unfinished.construction.recipeId = "construct.command_hub";
    unfinished.construction.powerRequired = 120.0F;
    unfinished.construction.powerProgress = 30.0F;
    unfinished.construction.state = strategy::BuildingLifecycleState::underConstruction;
    const strategy::EntityId unfinishedId = unfinished.id;
    valid = valid && !strategy::isOperational(unfinished) &&
            !recipeSession.canStartRecipe(
                1, unfinishedId,
                strategy::RecipeId{"command_hub.train_construction_drone"});
    recipeSession.players().find(1)->resources["alloy"] = 0.0F;
    valid = recipeSession.submit(
                {1, 8, strategy::CancelConstructionCommand{unfinishedId}}) && valid;
    recipeSession.advanceTicks();
    valid = valid && recipeSession.world().findEntity(unfinishedId) == nullptr &&
            std::abs(recipeSession.players().find(1)->resources["alloy"] - 150.0F) < 0.001F;

    strategy::GameSession gatheringSession{gameplay, 321U};
    strategy::Entity* startingWorker = nullptr;
    for (strategy::Entity& entity : gatheringSession.world().entities())
        if (entity.archetype.value == "worker" && entity.authority.owner == 1) {
            startingWorker = &entity;
            break;
        }
    valid = valid && startingWorker != nullptr && !startingWorker->gatherer;
    if (startingWorker) {
        strategy::Entity& tree = gatheringSession.world().createEntity(
            "Test Scrap", "scrap_node_medium", 0);
        tree.transform.position = startingWorker->transform.position;
        tree.resource.emplace();
        tree.resource.type = "scrap";
        tree.resource.remaining = 2.0F;
        valid = gatheringSession.submit(
                    {1, 1,
                     strategy::GatherResourceCommand{startingWorker->id, tree.id}}) && valid;
        gatheringSession.advanceTicks();
        valid = valid && startingWorker->unitControl.order == strategy::UnitOrderKind::idle &&
                tree.resource.remaining == 2.0F;
    }

    strategy::GameSession conversionSession{gameplay, 322U};
    conversionSession.replaceWorld({}, 322U);
    conversionSession.players().find(1)->resources["alloy"] = 0.0F;
    strategy::Entity& conversionHub = conversionSession.world().createEntity(
        "Grid source", "command_hub", 1);
    gameplay.initializeEntity(conversionHub);
    const strategy::EntityId conversionHubId = conversionHub.id;
    strategy::Entity& alloyProcessor = conversionSession.world().createEntity(
        "Alloy Processor", "alloy_processor", 1);
    gameplay.initializeEntity(alloyProcessor);
    const strategy::EntityId alloyProcessorId = alloyProcessor.id;
    strategy::Entity& deliveryDrone = conversionSession.world().createEntity(
        "Delivery Drone", "construction_drone", 1);
    gameplay.initializeEntity(deliveryDrone);
    const strategy::EntityId deliveryDroneId = deliveryDrone.id;
    conversionSession.world().findEntity(alloyProcessorId)->transform.position = {0.0F, 0.0F, 0.0F};
    conversionSession.world().findEntity(conversionHubId)->transform.position = {20.0F, 0.0F, 0.0F};
    strategy::Entity* activeDeliveryDrone = conversionSession.world().findEntity(deliveryDroneId);
    activeDeliveryDrone->transform.position = {0.0F, 6.0F, 0.0F};
    activeDeliveryDrone->gatherer.carriedResource = "scrap";
    activeDeliveryDrone->gatherer.carriedAmount = 10.0F;
    activeDeliveryDrone->unitControl.order = strategy::UnitOrderKind::returnResources;
    valid = conversionSession.submit(
                {1, 90, strategy::ConnectPowerCommand{conversionHubId, alloyProcessorId}}) && valid;
    conversionSession.advanceTicks();
    const strategy::Entity* activeAlloyProcessor = conversionSession.world().findEntity(alloyProcessorId);
    valid = valid && activeAlloyProcessor && activeAlloyProcessor->processor &&
            activeAlloyProcessor->processor.bufferedInputs.empty() &&
            std::abs(conversionSession.players().find(1)->resources.at("alloy") - 10.0F) < 0.001F &&
            !conversionSession.players().find(1)->resources.contains("scrap");
    conversionSession.advanceTicks();
    activeAlloyProcessor = conversionSession.world().findEntity(alloyProcessorId);
    valid = valid && activeAlloyProcessor->processor.bufferedInputs.empty() &&
            activeAlloyProcessor->processor.state == strategy::ProcessorOperationalState::processing &&
            std::abs(conversionSession.players().find(1)->resources.at("alloy") - 10.0F) < 0.001F;
    strategy::Entity* activeConversionHub = conversionSession.world().findEntity(conversionHubId);
    activeConversionHub->processor.bufferedInputs["oil"] = 10.0F;
    conversionSession.advanceTicks();
    valid = valid && activeConversionHub->processor.bufferedInputs.empty() &&
            std::abs(conversionSession.players().find(1)->resources.at("fuel") - 5.0F) < 0.001F;

    strategy::GameSession deliverySelectionSession{gameplay, 325U};
    deliverySelectionSession.replaceWorld({}, 325U);
    deliverySelectionSession.players().find(1)->resources["alloy"] = 0.0F;
    strategy::Entity& nearbyHub = deliverySelectionSession.world().createEntity(
        "Nearby Hub", "command_hub", 1);
    gameplay.initializeEntity(nearbyHub);
    const strategy::EntityId nearbyHubId = nearbyHub.id;
    strategy::Entity& distantProcessor = deliverySelectionSession.world().createEntity(
        "Distant Processor", "alloy_processor", 1);
    gameplay.initializeEntity(distantProcessor);
    const strategy::EntityId distantProcessorId = distantProcessor.id;
    strategy::Entity& selectionDrone = deliverySelectionSession.world().createEntity(
        "Selection Drone", "construction_drone", 1);
    gameplay.initializeEntity(selectionDrone);
    const strategy::EntityId selectionDroneId = selectionDrone.id;
    deliverySelectionSession.world().findEntity(nearbyHubId)->transform.position = {0, 0, 0};
    deliverySelectionSession.world().findEntity(distantProcessorId)->transform.position = {20, 0, 0};
    strategy::Entity* selectedDeliveryDrone = deliverySelectionSession.world().findEntity(selectionDroneId);
    selectedDeliveryDrone->transform.position = {0, 6, 0};
    selectedDeliveryDrone->gatherer.carriedResource = "scrap";
    selectedDeliveryDrone->gatherer.carriedAmount = 10.0F;
    selectedDeliveryDrone->unitControl.order = strategy::UnitOrderKind::returnResources;
    valid = deliverySelectionSession.submit(
                {1, 1, strategy::ConnectPowerCommand{nearbyHubId, distantProcessorId}}) && valid;
    deliverySelectionSession.advanceTicks();
    selectedDeliveryDrone = deliverySelectionSession.world().findEntity(selectionDroneId);
    valid = valid && selectedDeliveryDrone->gatherer.deliveryTarget == distantProcessorId;
    valid = deliverySelectionSession.submit(
                {1, 2, strategy::SetPowerEnabledCommand{distantProcessorId, false}}) && valid;
    deliverySelectionSession.advanceTicks();
    selectedDeliveryDrone = deliverySelectionSession.world().findEntity(selectionDroneId);
    valid = valid && selectedDeliveryDrone->gatherer.deliveryTarget == distantProcessorId &&
            selectedDeliveryDrone->gatherer.carriedAmount == 10.0F;
    deliverySelectionSession.world().destroyEntity(distantProcessorId);
    deliverySelectionSession.advanceTicks(2);
    selectedDeliveryDrone = deliverySelectionSession.world().findEntity(selectionDroneId);
    valid = valid && selectedDeliveryDrone->gatherer.carriedAmount == 0.0F &&
            std::abs(deliverySelectionSession.players().find(1)->resources.at("alloy") - 5.0F) < 0.001F;

    strategy::Entity& syntheticDeliveryDrone = deliverySelectionSession.world().createEntity(
        "Synthetic Delivery", "construction_drone", 1);
    gameplay.initializeEntity(syntheticDeliveryDrone);
    const strategy::EntityId syntheticDeliveryDroneId = syntheticDeliveryDrone.id;
    strategy::Entity* activeSyntheticDelivery =
        deliverySelectionSession.world().findEntity(syntheticDeliveryDroneId);
    activeSyntheticDelivery->gatherer.carriedResource = "synthetic";
    activeSyntheticDelivery->gatherer.carriedAmount = 4.0F;
    activeSyntheticDelivery->unitControl.order = strategy::UnitOrderKind::returnResources;
    deliverySelectionSession.advanceTicks();
    activeSyntheticDelivery = deliverySelectionSession.world().findEntity(syntheticDeliveryDroneId);
    valid = valid && activeSyntheticDelivery->unitControl.order == strategy::UnitOrderKind::idle &&
            activeSyntheticDelivery->gatherer.waitingForProcessor &&
            activeSyntheticDelivery->gatherer.carriedAmount == 4.0F;

    strategy::Entity& routeAlloy = deliverySelectionSession.world().createEntity(
        "Route Alloy", "alloy_processor", 1);
    gameplay.initializeEntity(routeAlloy);
    const strategy::EntityId routeAlloyId = routeAlloy.id;
    strategy::Entity& routeFuel = deliverySelectionSession.world().createEntity(
        "Route Fuel", "fuel_processor", 1);
    gameplay.initializeEntity(routeFuel);
    const strategy::EntityId routeFuelId = routeFuel.id;
    deliverySelectionSession.world().findEntity(routeAlloyId)->transform.position = {2, 0, 0};
    deliverySelectionSession.world().findEntity(routeFuelId)->transform.position = {20, 0, 0};
    activeSyntheticDelivery = deliverySelectionSession.world().findEntity(syntheticDeliveryDroneId);
    activeSyntheticDelivery->unitControl.order = strategy::UnitOrderKind::returnResources;
    valid = deliverySelectionSession.submit(
        {1, 3, strategy::SetDeliveryOutputCommand{syntheticDeliveryDroneId, "fuel"}}) && valid;
    valid = deliverySelectionSession.submit(
                {1, 4, strategy::ConnectPowerCommand{nearbyHubId, routeFuelId}}) && valid;
    deliverySelectionSession.advanceTicks();
    activeSyntheticDelivery = deliverySelectionSession.world().findEntity(syntheticDeliveryDroneId);
    valid = valid && activeSyntheticDelivery->gatherer.preferredOutput == "fuel" &&
            activeSyntheticDelivery->gatherer.deliveryTarget == routeFuelId;

    strategy::GameSession repeatedGatherSession{gameplay, 326U};
    repeatedGatherSession.replaceWorld({}, 326U);
    repeatedGatherSession.players().find(1)->resources["alloy"] = 0.0F;
    strategy::Entity& loopHub = repeatedGatherSession.world().createEntity("Loop Hub", "command_hub", 1);
    gameplay.initializeEntity(loopHub);
    const strategy::EntityId loopHubId = loopHub.id;
    strategy::Entity& loopDrone = repeatedGatherSession.world().createEntity(
        "Loop Drone", "construction_drone", 1);
    gameplay.initializeEntity(loopDrone);
    const strategy::EntityId loopDroneId = loopDrone.id;
    strategy::Entity& loopSource = repeatedGatherSession.world().createEntity(
        "Loop Scrap", "scrap_node_medium", 0);
    gameplay.initializeEntity(loopSource);
    const strategy::EntityId loopSourceId = loopSource.id;
    repeatedGatherSession.world().findEntity(loopHubId)->transform.position = {0, 0, 0};
    repeatedGatherSession.world().findEntity(loopDroneId)->transform.position = {0, 6, 0};
    repeatedGatherSession.world().findEntity(loopSourceId)->transform.position = {0, 0, 0};
    valid = repeatedGatherSession.submit(
                {1, 1, strategy::GatherResourceCommand{loopDroneId, loopSourceId, 0}}) && valid;
    repeatedGatherSession.advanceTicks(500);
    const auto resourceEvents = repeatedGatherSession.consumeResourceEvents();
    const auto hasResourceEvent = [&](strategy::ResourceEventKind kind) {
        return std::any_of(resourceEvents.begin(), resourceEvents.end(),
                           [kind](const strategy::ResourceEvent& event) {
                               return event.kind == kind;
                           });
    };
    valid = valid && repeatedGatherSession.players().find(1)->resources.at("alloy") > 0.0F &&
            repeatedGatherSession.world().findEntity(loopSourceId)->resource.remaining <
                gameplay.resource(strategy::ResourceArchetypeId{"scrap_node_medium"})->resourceCapacity &&
            repeatedGatherSession.world().findEntity(loopDroneId)->gatherer.sourceTarget == loopSourceId &&
            hasResourceEvent(strategy::ResourceEventKind::gatheringStarted) &&
            hasResourceEvent(strategy::ResourceEventKind::deliveryCompleted) &&
            hasResourceEvent(strategy::ResourceEventKind::conversionCompleted);

    strategy::GameSession explicitDeliverySession{gameplay, 327U};
    explicitDeliverySession.replaceWorld({}, 327U);
    explicitDeliverySession.players().find(1)->resources["alloy"] = 0.0F;
    strategy::Entity& explicitHub = explicitDeliverySession.world().createEntity(
        "Explicit Hub", "command_hub", 1);
    gameplay.initializeEntity(explicitHub);
    const strategy::EntityId explicitHubId = explicitHub.id;
    strategy::Entity& availableDedicated = explicitDeliverySession.world().createEntity(
        "Available Dedicated", "alloy_processor", 1);
    gameplay.initializeEntity(availableDedicated);
    strategy::Entity& explicitDrone = explicitDeliverySession.world().createEntity(
        "Explicit Drone", "construction_drone", 1);
    gameplay.initializeEntity(explicitDrone);
    const strategy::EntityId explicitDroneId = explicitDrone.id;
    explicitDeliverySession.world().findEntity(explicitHubId)->transform.position = {0, 0, 0};
    explicitDeliverySession.world().findEntity(explicitDroneId)->transform.position = {0, 6, 0};
    strategy::Entity* commandedDrone = explicitDeliverySession.world().findEntity(explicitDroneId);
    commandedDrone->gatherer.carriedResource = "scrap";
    commandedDrone->gatherer.carriedAmount = 10.0F;
    valid = explicitDeliverySession.submit(
                {1, 1, strategy::DeliverResourceCommand{explicitDroneId, explicitHubId}}) && valid;
    explicitDeliverySession.advanceTicks(2);
    valid = valid &&
            std::abs(explicitDeliverySession.players().find(1)->resources.at("alloy") - 5.0F) < 0.001F;

    strategy::GameSession powerAllocationSession{gameplay, 323U};
    powerAllocationSession.replaceWorld({}, 323U);
    strategy::Entity& allocationHub = powerAllocationSession.world().createEntity(
        "Grid source", "command_hub", 1);
    gameplay.initializeEntity(allocationHub);
    const strategy::EntityId allocationHubId = allocationHub.id;
    strategy::Entity& firstProcessor = powerAllocationSession.world().createEntity(
        "First processor", "alloy_processor", 1);
    gameplay.initializeEntity(firstProcessor);
    const strategy::EntityId firstProcessorId = firstProcessor.id;
    strategy::Entity& secondProcessor = powerAllocationSession.world().createEntity(
        "Second processor", "fuel_processor", 1);
    gameplay.initializeEntity(secondProcessor);
    const strategy::EntityId secondProcessorId = secondProcessor.id;
    valid = powerAllocationSession.submit(
                {1, 1, strategy::ConnectPowerCommand{allocationHubId, firstProcessorId}}) && valid;
    valid = powerAllocationSession.submit(
                {1, 2, strategy::ConnectPowerCommand{allocationHubId, secondProcessorId}}) && valid;
    powerAllocationSession.advanceTicks();
    const strategy::Entity* allocatedFirst = powerAllocationSession.world().findEntity(firstProcessorId);
    const strategy::Entity* allocatedSecond = powerAllocationSession.world().findEntity(secondProcessorId);
    const bool allocationValid = allocatedFirst->power.state == strategy::PowerOperationalState::underpowered &&
            allocatedFirst->power.supplied == 5.0F &&
            allocatedSecond->power.state == strategy::PowerOperationalState::underpowered &&
            allocatedSecond->power.supplied == 5.0F &&
            allocatedFirst->power.gridId == allocationHubId &&
            allocatedSecond->power.gridId == allocationHubId;
    if (!allocationValid)
        std::cerr << "Power priority allocation validation failed: first="
                  << allocatedFirst->power.supplied << " second=" << allocatedSecond->power.supplied << '\n';
    valid = valid && allocationValid;
    powerAllocationSession.world().findEntity(secondProcessorId)->processor.bufferedInputs["oil"] = 4.0F;
    powerAllocationSession.advanceTicks();
    allocatedSecond = powerAllocationSession.world().findEntity(secondProcessorId);
    valid = valid && allocatedSecond->processor.bufferedInputs.at("oil") == 4.0F &&
            allocatedSecond->processor.state == strategy::ProcessorOperationalState::blocked &&
            powerAllocationSession.players().find(1)->resources.at("fuel") == 0.0F;
    powerAllocationSession.advanceTicks(10);
    const auto blockedEvents = powerAllocationSession.consumeResourceEvents();
    valid = valid && std::count_if(blockedEvents.begin(), blockedEvents.end(),
        [](const strategy::ResourceEvent& event) {
            return event.kind == strategy::ResourceEventKind::waitingForPower;
        }) == 1;

    strategy::GameSession capacitySession{gameplay, 328U};
    capacitySession.replaceWorld({}, 328U);
    strategy::Entity& cappedProcessor = capacitySession.world().createEntity(
        "Capped", "alloy_processor", 1);
    gameplay.initializeEntity(cappedProcessor);
    const strategy::EntityId cappedProcessorId = cappedProcessor.id;
    cappedProcessor.processor.bufferedInputs["blocked_input"] = 399.0F;
    cappedProcessor.transform.position = {0, 0, 0};
    strategy::Entity& capacityDrone = capacitySession.world().createEntity(
        "Capacity Drone", "construction_drone", 1);
    gameplay.initializeEntity(capacityDrone);
    const strategy::EntityId capacityDroneId = capacityDrone.id;
    capacityDrone.transform.position = {0, 6, 0};
    capacityDrone.gatherer.carriedResource = "scrap";
    capacityDrone.gatherer.carriedAmount = 10.0F;
    capacityDrone.unitControl.order = strategy::UnitOrderKind::returnResources;
    capacitySession.advanceTicks();
    valid = valid && std::abs(capacitySession.world().findEntity(cappedProcessorId)
                                  ->processor.bufferedInputs.at("blocked_input") - 399.0F) < 0.001F &&
            std::abs(capacitySession.world().findEntity(capacityDroneId)
                                  ->gatherer.carriedAmount - 10.0F) < 0.001F;
    strategy::Entity& capacityHub = capacitySession.world().createEntity(
        "Capacity grid source", "command_hub", 1);
    gameplay.initializeEntity(capacityHub);
    const strategy::EntityId capacityHubId = capacityHub.id;
    capacityHub.transform.position = {0, 0, 0};
    capacitySession.world().findEntity(capacityDroneId)->unitControl.order =
        strategy::UnitOrderKind::returnResources;
    valid = capacitySession.submit(
                {1, 1, strategy::ConnectPowerCommand{capacityHubId, cappedProcessorId}}) && valid;
    const float alloyBeforePartialDelivery = capacitySession.players().find(1)->resources["alloy"];
    capacitySession.advanceTicks();
    const auto& cappedInputs = capacitySession.world().findEntity(cappedProcessorId)
                                   ->processor.bufferedInputs;
    valid = valid && cappedInputs.contains("blocked_input") &&
            std::abs(cappedInputs.at("blocked_input") - 399.0F) < 0.001F &&
            !cappedInputs.contains("scrap") &&
            std::abs(capacitySession.players().find(1)->resources.at("alloy") - alloyBeforePartialDelivery - 1.0F) < 0.001F &&
            std::abs(capacitySession.world().findEntity(capacityDroneId)
                                  ->gatherer.carriedAmount - 9.0F) < 0.001F;
    valid = capacitySession.submit(
                {1, 2, strategy::SetPowerEnabledCommand{cappedProcessorId, false}}) && valid;
    const float alloyBeforeFallback =
        capacitySession.players().find(1)->resources.at("alloy");
    capacitySession.advanceTicks();
    const auto& capacityHubInputs = capacitySession.world().findEntity(capacityHubId)
                                        ->processor.bufferedInputs;
    const float bufferedFallback = capacityHubInputs.contains("scrap")
                                       ? capacityHubInputs.at("scrap")
                                       : 0.0F;
    const float convertedFallback = hubScrapConversion && hubScrapConversion->outputPerInput > 0.0F
        ? (capacitySession.players().find(1)->resources.at("alloy") - alloyBeforeFallback) /
              hubScrapConversion->outputPerInput
        : 0.0F;
    valid = valid &&
            capacitySession.world().findEntity(capacityDroneId)->gatherer.carriedAmount == 0.0F &&
            std::abs(bufferedFallback + convertedFallback - 9.0F) < 0.001F;

    strategy::GameSession syntheticSession{gameplay, 324U};
    syntheticSession.replaceWorld({}, 324U);
    strategy::Entity& syntheticHub = syntheticSession.world().createEntity(
        "Grid source", "command_hub", 1);
    gameplay.initializeEntity(syntheticHub);
    const strategy::EntityId syntheticHubId = syntheticHub.id;
    strategy::Entity& syntheticMine = syntheticSession.world().createEntity(
        "Synthetic Mine", "synthetic_mine", 1);
    gameplay.initializeEntity(syntheticMine);
    const strategy::EntityId syntheticMineId = syntheticMine.id;
    valid = syntheticSession.submit(
                {1, 1, strategy::ConnectPowerCommand{syntheticHubId, syntheticMineId}}) && valid;
    syntheticSession.advanceTicks(5);
    const strategy::Entity* activeSyntheticMine = syntheticSession.world().findEntity(syntheticMineId);
    valid = valid && activeSyntheticMine->resource.type == "synthetic" &&
            std::abs(activeSyntheticMine->resource.remaining - 0.5F) < 0.001F &&
            activeSyntheticMine->power.state == strategy::PowerOperationalState::powered;

    valid = powerAllocationSession.submit(
                {1, 3, strategy::DisconnectPowerCommand{allocationHubId, firstProcessorId}}) && valid;
    powerAllocationSession.advanceTicks();
    allocatedFirst = powerAllocationSession.world().findEntity(firstProcessorId);
    allocatedSecond = powerAllocationSession.world().findEntity(secondProcessorId);
    const bool splitValid = allocatedFirst->power.gridId == firstProcessorId &&
            allocatedFirst->power.state == strategy::PowerOperationalState::offline &&
            allocatedSecond->power.state == strategy::PowerOperationalState::powered;
    if (!splitValid) std::cerr << "Power grid split validation failed\n";
    valid = valid && splitValid;
    valid = powerAllocationSession.submit(
                {1, 4, strategy::SetPowerEnabledCommand{allocationHubId, false}}) && valid;
    powerAllocationSession.advanceTicks();
    valid = valid &&
            powerAllocationSession.world().findEntity(secondProcessorId)->power.state ==
                strategy::PowerOperationalState::offline;

    strategy::GameSession storageBudgetSession{gameplay, 901U};
    storageBudgetSession.replaceWorld({}, 901U);
    auto makePowerEntity = [&](strategy::GameSession& targetSession, const char* name,
                               float generation, float demand, float transfer) {
        strategy::Entity& created = targetSession.world().createEntity(name, "", 1);
        created.power.emplace();
        created.power.generation = generation;
        created.power.demand = demand;
        created.power.transferLimit = transfer;
        created.power.connectionRange = 200.0F;
        created.power.maximumConnections = 8;
        return created.id;
    };
    const auto batteryId = makePowerEntity(storageBudgetSession, "Battery", 0, 0, 100);
    const auto storageConsumerA = makePowerEntity(storageBudgetSession, "Consumer A", 0, 2, 100);
    const auto storageConsumerB = makePowerEntity(storageBudgetSession, "Consumer B", 0, 2, 100);
    auto* battery = storageBudgetSession.world().findEntity(batteryId);
    battery->power.stored = 10.0F;
    battery->power.storageCapacity = 10.0F;
    battery->power.connections = {storageConsumerA, storageConsumerB};
    storageBudgetSession.world().findEntity(storageConsumerA)->power.connections = {batteryId};
    storageBudgetSession.world().findEntity(storageConsumerB)->power.connections = {batteryId};
    // This test device uses the command-hub storage policy: at most two units per tick.
    battery->archetype = strategy::EntityArchetypeId{"command_hub"};
    storageBudgetSession.advanceTicks();
    const bool storageBudgetValid = std::abs(battery->power.stored - 8.0F) < 0.001F &&
        std::abs(storageBudgetSession.world().findEntity(storageConsumerA)->power.supplied +
                 storageBudgetSession.world().findEntity(storageConsumerB)->power.supplied - 2.0F) < 0.001F;
    if (!storageBudgetValid) std::cerr << "Power storage discharge-budget validation failed\n";
    valid = valid && storageBudgetValid;

    strategy::GameSession generatorStorageSession{gameplay, 904U};
    generatorStorageSession.replaceWorld({}, 904U);
    const auto storageGeneratorId =
        makePowerEntity(generatorStorageSession, "Storage generator", 1, 0, 100);
    const auto storageLoadId = makePowerEntity(generatorStorageSession, "Storage load", 0, 3, 100);
    auto* storageGenerator = generatorStorageSession.world().findEntity(storageGeneratorId);
    storageGenerator->archetype = strategy::EntityArchetypeId{"command_hub"};
    storageGenerator->power.stored = 10.0F;
    storageGenerator->power.storageCapacity = 10.0F;
    storageGenerator->power.connections = {storageLoadId};
    generatorStorageSession.world().findEntity(storageLoadId)->power.connections =
        {storageGeneratorId};
    generatorStorageSession.advanceTicks();
    const bool simultaneousChargeDischargeValid =
        std::abs(storageGenerator->power.stored - 8.0F) < 0.001F &&
        std::abs(storageGenerator->transient.powerGeneratedLastTick - 1.0F) < 0.001F &&
        std::abs(storageGenerator->transient.powerDischargedLastTick - 2.0F) < 0.001F &&
        std::abs(storageGenerator->transient.powerSentLastTick - 3.0F) < 0.001F &&
        std::abs(generatorStorageSession.world().findEntity(storageLoadId)->power.supplied - 3.0F) <
            0.001F;
    if (!simultaneousChargeDischargeValid)
        std::cerr << "Generator did not combine generation and storage discharge\n";
    valid = valid && simultaneousChargeDischargeValid;
    valid = generatorStorageSession.submit(
                {1, 1, strategy::SetPowerDischargeEnabledCommand{storageGeneratorId, false}}) &&
            valid;
    generatorStorageSession.advanceTicks();
    const bool disabledDischargeValid = !storageGenerator->power.dischargeEnabled &&
        std::abs(storageGenerator->power.stored - 8.0F) < 0.001F &&
        std::abs(storageGenerator->transient.powerDischargedLastTick) < 0.001F &&
        std::abs(storageGenerator->transient.powerGeneratedLastTick - 1.0F) < 0.001F &&
        std::abs(generatorStorageSession.world().findEntity(storageLoadId)->power.supplied - 1.0F) <
            0.001F;
    if (!disabledDischargeValid)
        std::cerr << "Disabled generator discharge still used stored power\n";
    valid = valid && disabledDischargeValid;

    strategy::GameSession relayBudgetSession{gameplay, 902U};
    relayBudgetSession.replaceWorld({}, 902U);
    const auto sourceId = makePowerEntity(relayBudgetSession, "Source", 10, 0, 100);
    const auto relayId = makePowerEntity(relayBudgetSession, "Relay", 0, 0, 3);
    const auto relayConsumerId = makePowerEntity(relayBudgetSession, "Consumer", 0, 10, 100);
    relayBudgetSession.world().findEntity(sourceId)->power.connections = {relayId};
    relayBudgetSession.world().findEntity(relayId)->power.connections = {sourceId, relayConsumerId};
    relayBudgetSession.world().findEntity(relayConsumerId)->power.connections = {relayId};
    relayBudgetSession.advanceTicks(2);
    const bool relayBudgetValid =
        std::abs(relayBudgetSession.world().findEntity(relayConsumerId)->power.supplied - 3.0F) < 0.001F;
    if (!relayBudgetValid) std::cerr << "Power relay throughput validation failed\n";
    valid = valid && relayBudgetValid;

    strategy::GameSession rejectionSession{gameplay, 903U};
    rejectionSession.replaceWorld({}, 903U);
    const auto nearId = makePowerEntity(rejectionSession, "Near", 10, 0, 10);
    const auto farId = makePowerEntity(rejectionSession, "Far", 0, 5, 10);
    rejectionSession.world().findEntity(farId)->transform.position.x = 500.0F;
    valid = rejectionSession.submit(
                {1, 1, strategy::ConnectPowerCommand{nearId, farId}}) && valid;
    rejectionSession.advanceTicks();
    const auto rejectionEvents = rejectionSession.consumePowerEvents();
    const bool rejectionValid = std::any_of(rejectionEvents.begin(), rejectionEvents.end(),
        [](const strategy::PowerEvent& event) {
            return event.kind == strategy::PowerEventKind::commandRejected &&
                   event.reason == strategy::PowerFailureReason::outOfRange;
        });
    if (!rejectionValid) std::cerr << "Power command-rejection validation failed\n";
    valid = valid && rejectionValid;

    strategy::GameSession intelligenceSession{gameplay, 777U};
    strategy::Entity* scout = nullptr;
    strategy::Entity* observed = nullptr;
    for (strategy::Entity& entity : intelligenceSession.world().entities()) {
        if (entity.archetype.value == "worker" && entity.authority.owner == 1)
            scout = &entity;
        if (entity.archetype.value == "worker" && entity.authority.owner == 2)
            observed = &entity;
    }
    if (scout && observed) {
        observed->transform.position = scout->transform.position + glm::vec3{2, 0, 0};
        intelligenceSession.update(strategy::GameSession::fixedTickSeconds);
        const auto& records = intelligenceSession.players().find(1)->intelligence;
        const auto known = std::find_if(
            records.begin(), records.end(), [&](const strategy::LastKnownEntity& item) {
                return item.id == observed->id;
            });
        valid = valid && known != records.end();
        const glm::vec3 remembered = known != records.end() ? known->position : glm::vec3{};
        observed->transform.position = {65, 0, 65};
        intelligenceSession.update(strategy::GameSession::fixedTickSeconds);
        const auto& after = intelligenceSession.players().find(1)->intelligence;
        const auto stale =
            std::find_if(after.begin(), after.end(), [&](const strategy::LastKnownEntity& item) {
                return item.id == observed->id;
            });
        valid = valid && stale != after.end() && stale->position == remembered;
    } else
        valid = false;

    if (!valid) {
        std::cerr << "Game system validation failed\n";
        return 1;
    }
    std::cout << "Game system validation passed\n";
    return 0;
    } catch (const std::exception& error) {
        std::cerr << "Game system validation threw: " << error.what() << '\n';
        return 2;
    }
}
