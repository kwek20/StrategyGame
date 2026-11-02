#include "gameplay/GameplayCatalogue.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <rapidjson/document.h>
#include <rapidjson/istreamwrapper.h>
#include <stdexcept>
#include <tuple>
namespace strategy {
namespace {
rapidjson::Document document(const std::filesystem::path& path) {
    std::ifstream stream(path);
    if (!stream)
        throw std::runtime_error("Could not open gameplay data: " + path.string());
    rapidjson::IStreamWrapper input(stream);
    rapidjson::Document result;
    result.ParseStream(input);
    if (result.HasParseError() || !result.IsObject())
        throw std::runtime_error("Invalid gameplay data: " + path.string());
    return result;
}
std::vector<std::string> strings(const rapidjson::Value& object, const char* key) {
    std::vector<std::string> result;
    if (object.HasMember(key) && object[key].IsArray())
        for (const auto& value : object[key].GetArray())
            if (value.IsString())
                result.emplace_back(value.GetString());
    return result;
}

TerrainTagMask
terrainTags(const rapidjson::Value& object, const char* key, const std::string& context) {
    TerrainTagMask result = 0;
    if (!object.HasMember(key))
        return result;
    if (!object[key].IsArray())
        throw std::runtime_error(context + " requires an array field '" + key + "'");
    for (const auto& value : object[key].GetArray()) {
        if (!value.IsString())
            throw std::runtime_error(context + " contains a non-string terrain tag");
        const TerrainTagMask tag = terrainTagFromName(value.GetString());
        if (tag == 0)
            throw std::runtime_error(context + " contains unknown terrain tag '" +
                                     std::string(value.GetString()) + "'");
        result |= tag;
    }
    return result;
}

float requiredNumber(const rapidjson::Value& object, const char* key, const std::string& context) {
    if (!object.HasMember(key) || !object[key].IsNumber())
        throw std::runtime_error(context + " requires numeric field '" + key + "'");
    return object[key].GetFloat();
}

void applyModifier(float& result, const GameplayModifier& modifier) {
    switch (modifier.operation) {
    case ModifierOperation::add:
        result += modifier.value;
        break;
    case ModifierOperation::multiply:
        result *= modifier.value;
        break;
    case ModifierOperation::overrideValue:
        result = modifier.value;
        break;
    case ModifierOperation::minimum:
        result = std::max(result, modifier.value);
        break;
    case ModifierOperation::maximum:
        result = std::min(result, modifier.value);
        break;
    }
}
} // namespace
GameplayStat DefinitionRegistry::parseStat(const std::string& value) {
    static const std::unordered_map<std::string, GameplayStat> values{
        {"health", GameplayStat::health},
        {"movementSpeed", GameplayStat::movementSpeed},
        {"sightRange", GameplayStat::sightRange},
        {"attackDamage", GameplayStat::attackDamage},
        {"attackRange", GameplayStat::attackRange},
        {"attackCooldown", GameplayStat::attackCooldown},
        {"gatherRate", GameplayStat::gatherRate},
        {"carryCapacity", GameplayStat::carryCapacity},
        {"trainingTime", GameplayStat::trainingTime},
        {"productionSpeed", GameplayStat::productionSpeed},
        {"upgradeTime", GameplayStat::upgradeTime},
        {"researchTime", GameplayStat::researchTime},
        {"productionUpgradeAmount", GameplayStat::productionUpgradeAmount},
        {"maximumProductionUpgrades", GameplayStat::maximumProductionUpgrades}};
    const auto found = values.find(value);
    if (found == values.end())
        throw std::runtime_error("Unknown gameplay stat: " + value);
    return found->second;
}
ModifierOperation DefinitionRegistry::parseOperation(const std::string& value) {
    if (value == "add")
        return ModifierOperation::add;
    if (value == "multiply")
        return ModifierOperation::multiply;
    if (value == "override")
        return ModifierOperation::overrideValue;
    if (value == "minimum")
        return ModifierOperation::minimum;
    if (value == "maximum")
        return ModifierOperation::maximum;
    throw std::runtime_error("Unknown modifier operation: " + value);
}
void DefinitionRegistry::loadArchetypes(const std::filesystem::path& path,
                                        const char* collection,
                                        EntityKind kind) {
    auto data = document(path);
    if (!data.HasMember(collection) || !data[collection].IsObject())
        throw std::runtime_error("Gameplay definition file has no '" + std::string(collection) +
                                 "' object: " + path.string());
    const auto parsePlacement = [&](const rapidjson::Value& value, const std::string& context) {
        TerrainPlacementProfile result;
        if (!value.IsObject() || !value.HasMember("domains") || !value["domains"].IsArray() ||
            value["domains"].Empty())
            throw std::runtime_error(context + " requires a non-empty domains array");
        result.domains = 0;
        for (const auto& item : value["domains"].GetArray()) {
            if (!item.IsString())
                throw std::runtime_error(context + " contains a non-string domain");
            const std::string_view domain{item.GetString()};
            if (domain == "land")
                result.domains |= terrainPlacementBit(TerrainPlacementDomain::land);
            else if (domain == "shallow_water")
                result.domains |= terrainPlacementBit(TerrainPlacementDomain::shallowWater);
            else if (domain == "deep_water")
                result.domains |= terrainPlacementBit(TerrainPlacementDomain::deepWater);
            else
                throw std::runtime_error(context + " contains unknown domain '" +
                                         std::string(domain) + "'");
        }
        if (value.HasMember("requiresShore")) {
            if (!value["requiresShore"].IsBool())
                throw std::runtime_error(context + " requires boolean requiresShore");
            result.requiresShore = value["requiresShore"].GetBool();
        }
        if (value.HasMember("v2")) {
            const auto& support = value["v2"];
            if (!support.IsObject() || !support.HasMember("type") || !support["type"].IsString())
                throw std::runtime_error(context + " requires a V2 support type");
            const std::string_view type = support["type"].GetString();
            if (type == "land")
                result.support = TerrainBuildingSupport::land;
            else if (type == "floating")
                result.support = TerrainBuildingSupport::floating;
            else if (type == "bed")
                result.support = TerrainBuildingSupport::bed;
            else if (type == "shore")
                result.support = TerrainBuildingSupport::shore;
            else
                throw std::runtime_error(context + " has an unknown V2 support type");
            for (const char* key :
                 {"maximumFoundationDepth", "waterClearance", "minimumWaterDepth"})
                if (!support.HasMember(key) || !support[key].IsNumber() ||
                    !std::isfinite(support[key].GetFloat()) || support[key].GetFloat() < 0)
                    throw std::runtime_error(context +
                                             " requires nonnegative V2 support dimensions");
            result.maximumFoundationDepth = support["maximumFoundationDepth"].GetFloat();
            if (support.HasMember("supportHeightTolerance")) {
                const auto& tolerance = support["supportHeightTolerance"];
                if (!tolerance.IsNumber() || !std::isfinite(tolerance.GetFloat()) ||
                    tolerance.GetFloat() < 0 || tolerance.GetFloat() > 1)
                    throw std::runtime_error(context + " has invalid supportHeightTolerance");
                result.supportHeightTolerance = tolerance.GetFloat();
            }
            result.waterClearance = support["waterClearance"].GetFloat();
            if (support.HasMember("maximumTiltDegrees")) {
                const auto& tilt = support["maximumTiltDegrees"];
                if (!tilt.IsNumber() || !std::isfinite(tilt.GetFloat()) || tilt.GetFloat() < 0 ||
                    tilt.GetFloat() > TerrainPlacementProfile::maximumAllowedTiltDegrees)
                    throw std::runtime_error(context + " has invalid building tilt limit");
                result.maximumBuildingTiltDegrees = tilt.GetFloat();
            }
            if (support.HasMember("leveling")) {
                const auto& leveling = support["leveling"];
                if (!leveling.IsObject())
                    throw std::runtime_error(context + " requires a leveling object");
                const auto dimension = [&](const char* key) {
                    if (!leveling.HasMember(key) || !leveling[key].IsNumber() ||
                        !std::isfinite(leveling[key].GetFloat()) || leveling[key].GetFloat() < 0 ||
                        leveling[key].GetFloat() > 2)
                        throw std::runtime_error(context + " has invalid leveling limits");
                    return leveling[key].GetFloat();
                };
                result.levelingMaximumRelief = dimension("maximumRelief");
                result.levelingMaximumCut = dimension("maximumCut");
                result.levelingMaximumAverageCut = dimension("maximumAverageCut");
                result.levelingMaximumFill = dimension("maximumFill");
                result.levelingMaximumAverageEarthwork = dimension("maximumAverageEarthwork");
                result.levelingBlendWidth = dimension("blendWidth");
                if (result.levelingMaximumCut > result.levelingMaximumRelief ||
                    result.levelingMaximumAverageCut > result.levelingMaximumCut ||
                    result.levelingMaximumFill > result.levelingMaximumRelief ||
                    (result.levelingMaximumFill > 0 &&
                     result.levelingMaximumAverageEarthwork <= 0) ||
                    result.levelingBlendWidth < Terrain::spacing * 2)
                    throw std::runtime_error(context + " has incompatible leveling limits");
            }
            result.minimumWaterDepth = support["minimumWaterDepth"].GetFloat();
            if (result.support == TerrainBuildingSupport::shore) {
                if (!support.HasMember("wetFraction") || !support["wetFraction"].IsArray() ||
                    support["wetFraction"].Size() != 2 || !support["wetFraction"][0].IsNumber() ||
                    !support["wetFraction"][1].IsNumber() ||
                    !support.HasMember("minimumConnectedDrySupportFraction") ||
                    !support["minimumConnectedDrySupportFraction"].IsNumber())
                    throw std::runtime_error(context + " requires an explicit Shore area contract");
                result.shore =
                    TerrainShoreSupport{support["wetFraction"][0].GetFloat(),
                                        support["wetFraction"][1].GetFloat(),
                                        support["minimumConnectedDrySupportFraction"].GetFloat()};
                if (!result.shore->valid())
                    throw std::runtime_error(context + " has incompatible Shore area fractions");
            }
        }
        return result;
    };
    TerrainPlacementProfile defaultPlacement;
    if (kind == EntityKind::building) {
        if (!data.HasMember("defaultPlacement"))
            throw std::runtime_error("Building definitions require defaultPlacement in " +
                                     path.string());
        defaultPlacement = parsePlacement(data["defaultPlacement"], "defaultPlacement");
    }
    for (auto item = data[collection].MemberBegin(); item != data[collection].MemberEnd(); ++item) {
        EntityArchetype archetype;
        archetype.id = item->name.GetString();
        archetype.kind = kind;
        archetype.placement = defaultPlacement;
        if (!item->value.IsObject())
            throw std::runtime_error("Invalid definition '" + archetype.id + "' in " +
                                     path.string());
        if (kind == EntityKind::building) {
            if (!item->value.HasMember("descriptionKey") ||
                !item->value["descriptionKey"].IsString() ||
                !item->value.HasMember("requiredUpgrades") ||
                !item->value["requiredUpgrades"].IsArray())
                throw std::runtime_error("Building '" + archetype.id +
                                         "' requires descriptionKey and requiredUpgrades");
            archetype.descriptionKey = item->value["descriptionKey"].GetString();
            for (const auto& required : item->value["requiredUpgrades"].GetArray()) {
                if (!required.IsString() || required.GetStringLength() == 0)
                    throw std::runtime_error("Building '" + archetype.id +
                                             "' has invalid requiredUpgrades");
                archetype.requiredUpgrades.emplace_back(required.GetString());
            }
            std::sort(archetype.requiredUpgrades.begin(), archetype.requiredUpgrades.end());
            if (std::adjacent_find(archetype.requiredUpgrades.begin(),
                                   archetype.requiredUpgrades.end()) !=
                archetype.requiredUpgrades.end())
                throw std::runtime_error("Building '" + archetype.id +
                                         "' has duplicate requiredUpgrades");
        }
        if (!item->value.HasMember("collisionRadius") ||
            !item->value["collisionRadius"].IsNumber() ||
            item->value["collisionRadius"].GetFloat() < 0.0F)
            throw std::runtime_error("Definition '" + archetype.id +
                                     "' requires a non-negative collisionRadius in " +
                                     path.string());
        archetype.collisionRadius = item->value["collisionRadius"].GetFloat();
        if (item->value.HasMember("footprint") && item->value["footprint"].IsObject()) {
            const auto& footprint = item->value["footprint"];
            TerrainFootprint definition;
            if (!footprint.HasMember("shape") || !footprint["shape"].IsString())
                throw std::runtime_error("Definition '" + archetype.id +
                                         "' has invalid footprint shape");
            const std::string_view shape{footprint["shape"].GetString()};
            if (shape == "rectangle")
                definition.shape = FootprintShape::rectangle;
            else if (shape == "circle")
                definition.shape = FootprintShape::circle;
            else
                throw std::runtime_error("Definition '" + archetype.id +
                                         "' has unsupported footprint shape");
            if (footprint.HasMember("halfExtents") && footprint["halfExtents"].IsArray() &&
                footprint["halfExtents"].Size() == 2)
                definition.halfExtents = {footprint["halfExtents"][0].GetFloat(),
                                          footprint["halfExtents"][1].GetFloat()};
            if (footprint.HasMember("radius") && footprint["radius"].IsNumber())
                definition.radius = footprint["radius"].GetFloat();
            if (footprint.HasMember("edgeFalloff") && footprint["edgeFalloff"].IsNumber())
                definition.edgeFalloff = footprint["edgeFalloff"].GetFloat();
            if (footprint.HasMember("maximumTiltDegrees") &&
                footprint["maximumTiltDegrees"].IsNumber())
                definition.maximumTiltDegrees = footprint["maximumTiltDegrees"].GetFloat();
            if (definition.radius <= 0.0F || definition.halfExtents.x <= 0.0F ||
                definition.halfExtents.y <= 0.0F || definition.edgeFalloff <= 0.0F ||
                definition.maximumTiltDegrees < 0.0F || definition.maximumTiltDegrees > 10.0F)
                throw std::runtime_error("Definition '" + archetype.id +
                                         "' has invalid footprint dimensions");
            archetype.footprint = definition;
        }
        if (item->value.HasMember("placement"))
            archetype.placement = parsePlacement(item->value["placement"],
                                                 "Definition '" + archetype.id + "' placement");
        if (item->value.HasMember("interactionMargin"))
            archetype.interactionMargin = requiredNumber(
                item->value, "interactionMargin", "Definition '" + archetype.id + "'");
        if (item->value.HasMember("interactionRanges")) {
            const auto& ranges = item->value["interactionRanges"];
            if (!ranges.IsObject())
                throw std::runtime_error("Definition '" + archetype.id +
                                         "' has invalid interactionRanges");
            for (auto range = ranges.MemberBegin(); range != ranges.MemberEnd(); ++range) {
                if (!range->value.IsNumber() || range->value.GetFloat() < 0.0F)
                    throw std::runtime_error("Definition '" + archetype.id +
                                             "' has invalid interaction range");
                archetype.interactionRanges.emplace(range->name.GetString(),
                                                    range->value.GetFloat());
            }
        }
        if (item->value.HasMember("spawn")) {
            const auto& spawn = item->value["spawn"];
            if (!spawn.IsObject() || !spawn.HasMember("clearance") ||
                !spawn["clearance"].IsNumber() || !spawn.HasMember("candidateCount") ||
                !spawn["candidateCount"].IsUint() || spawn["candidateCount"].GetUint() == 0)
                throw std::runtime_error("Definition '" + archetype.id + "' has invalid spawn");
            archetype.spawnClearance = spawn["clearance"].GetFloat();
            archetype.spawnCandidateCount = spawn["candidateCount"].GetUint();
        }
        if (item->value.HasMember("upgradeTo") && item->value["upgradeTo"].IsString())
            archetype.upgradeTo = item->value["upgradeTo"].GetString();
        if (item->value.HasMember("resourceType") && item->value["resourceType"].IsString())
            archetype.resourceType = item->value["resourceType"].GetString();
        if (item->value.HasMember("capacity"))
            archetype.resourceCapacity =
                requiredNumber(item->value, "capacity", "Definition '" + archetype.id + "'");
        if (item->value.HasMember("rawProductionPerTick")) {
            archetype.rawProductionPerTick = requiredNumber(
                item->value, "rawProductionPerTick", "Definition '" + archetype.id + "'");
            if (archetype.rawProductionPerTick <= 0.0F || archetype.resourceCapacity <= 0.0F ||
                archetype.resourceType.empty())
                throw std::runtime_error("Definition '" + archetype.id +
                                         "' has invalid raw resource production");
        }
        if (item->value.HasMember("processorCapacity")) {
            archetype.processorCapacity = requiredNumber(
                item->value, "processorCapacity", "Definition '" + archetype.id + "'");
            if (archetype.processorCapacity <= 0.0F)
                throw std::runtime_error("Definition '" + archetype.id +
                                         "' has invalid processorCapacity");
        }
        if (item->value.HasMember("generation"))
            throw std::runtime_error("Entity definition '" + archetype.id +
                                     "' cannot contain generation; use resource_fields.json");
#if 0 // Removed entity-generation parser retained outside the compiled implementation.
        if (item->value.HasMember("generation")) {
            const auto& generation = item->value["generation"];
            if (!generation.IsObject() || !generation.HasMember("stream") ||
                !generation["stream"].IsString())
                throw std::runtime_error("Definition '" + archetype.id +
                                         "' has invalid generation settings");
            const std::string context = "Definition '" + archetype.id + "' generation";
            const auto numberRange = [&](const char* key) {
                if (!generation.HasMember(key) || !generation[key].IsArray() ||
                    generation[key].Size() != 2 || !generation[key][0].IsNumber() ||
                    !generation[key][1].IsNumber())
                    throw std::runtime_error(context + " requires two-number range '" + key + "'");
                return std::pair{generation[key][0].GetFloat(), generation[key][1].GetFloat()};
            };
            const auto unsignedRange = [&](const char* key) {
                if (!generation.HasMember(key) || !generation[key].IsArray() ||
                    generation[key].Size() != 2 || !generation[key][0].IsUint() ||
                    !generation[key][1].IsUint())
                    throw std::runtime_error(context + " requires two-unsigned range '" + key + "'");
                return std::pair{generation[key][0].GetUint(), generation[key][1].GetUint()};
            };
            EntityArchetype::Generation settings;
            settings.stream = generation["stream"].GetString();
            for (const std::string& biome : strings(generation, "allowedBiomes"))
                settings.allowedBiomes.emplace_back(biome);
            const auto [minimumMoisture, maximumMoisture] = numberRange("moistureRange");
            const auto [minimumClusters, maximumClusters] =
                numberRange("clustersPerSquareChunk");
            const auto [minimumRadius, maximumRadius] = numberRange("clusterRadius");
            const auto [minimumNodes, maximumNodes] = unsignedRange("nodesPerCluster");
            const auto [minimumCapacity, maximumCapacity] = numberRange("capacityMultiplier");
            settings.minimumMoisture = minimumMoisture;
            settings.maximumMoisture = maximumMoisture;
            settings.regionScale = requiredNumber(generation, "regionScale", context);
            settings.regionThreshold = requiredNumber(generation, "regionThreshold", context);
            settings.minimumClustersPerSquareChunk = minimumClusters;
            settings.maximumClustersPerSquareChunk = maximumClusters;
            settings.minimumClusterRadius = minimumRadius;
            settings.maximumClusterRadius = maximumRadius;
            settings.minimumNodesPerCluster = minimumNodes;
            settings.maximumNodesPerCluster = maximumNodes;
            if (!generation.HasMember("placementAttemptsPerCluster") ||
                !generation["placementAttemptsPerCluster"].IsUint())
                throw std::runtime_error(context + " requires unsigned placementAttemptsPerCluster");
            settings.placementAttemptsPerCluster =
                generation["placementAttemptsPerCluster"].GetUint();
            settings.minimumNodeSpacing = requiredNumber(generation, "minimumNodeSpacing", context);
            settings.minimumClusterSpacing =
                requiredNumber(generation, "minimumClusterSpacing", context);
            settings.minimumCapacityMultiplier = minimumCapacity;
            settings.maximumCapacityMultiplier = maximumCapacity;
            settings.startingNodesPerPlayer =
                generation.HasMember("startingNodesPerPlayer") && generation["startingNodesPerPlayer"].IsUint()
                    ? generation["startingNodesPerPlayer"].GetUint() : 0U;
            settings.startingMinimumDistance =
                generation.HasMember("startingMinimumDistance") && generation["startingMinimumDistance"].IsNumber()
                    ? generation["startingMinimumDistance"].GetFloat() : 0.0F;
            settings.startingMaximumDistance =
                generation.HasMember("startingMaximumDistance") && generation["startingMaximumDistance"].IsNumber()
                    ? generation["startingMaximumDistance"].GetFloat() : 0.0F;
            if (generation.HasMember("fairness")) {
                const auto& fairness = generation["fairness"];
                if (!fairness.IsObject() || !fairness.HasMember("travelCostBands") ||
                    !fairness["travelCostBands"].IsArray())
                    throw std::runtime_error(context + " has invalid fairness settings");
                EntityArchetype::Generation::Fairness policy;
                for (const auto& band : fairness["travelCostBands"].GetArray()) {
                    if (!band.IsNumber() || band.GetFloat() <= 0.0F)
                        throw std::runtime_error(context + " has invalid fairness travel-cost band");
                    policy.travelCostBands.push_back(band.GetFloat());
                }
                policy.minimumCapacityRatio = requiredNumber(
                    fairness, "minimumCapacityRatio", context + " fairness");
                policy.minimumComparedCapacity = requiredNumber(
                    fairness, "minimumComparedCapacity", context + " fairness");
                policy.minimumReachableCapacity = requiredNumber(
                    fairness, "minimumReachableCapacity", context + " fairness");
                if (!fairness.HasMember("maximumLayoutAttempts") ||
                    !fairness["maximumLayoutAttempts"].IsUint() ||
                    !fairness.HasMember("compensationNodesPerAttempt") ||
                    !fairness["compensationNodesPerAttempt"].IsUint())
                    throw std::runtime_error(context + " has invalid fairness attempt settings");
                policy.maximumLayoutAttempts = fairness["maximumLayoutAttempts"].GetUint();
                policy.compensationNodesPerAttempt = fairness["compensationNodesPerAttempt"].GetUint();
                if (policy.travelCostBands.empty() ||
                    !std::is_sorted(policy.travelCostBands.begin(), policy.travelCostBands.end()) ||
                    policy.minimumCapacityRatio <= 0.0F || policy.minimumCapacityRatio > 1.0F ||
                    policy.minimumComparedCapacity < 0.0F ||
                    policy.minimumReachableCapacity < 0.0F || policy.maximumLayoutAttempts == 0)
                    throw std::runtime_error(context + " has invalid fairness settings");
                settings.fairness = std::move(policy);
            }
            archetype.generation = std::move(settings);
            if (generation.HasMember("requiredTerrainTags"))
                archetype.generation->requiredTerrainTags =
                    terrainTags(generation, "requiredTerrainTags", context);
            archetype.generation->forbiddenTerrainTags =
                terrainTags(generation, "forbiddenTerrainTags", context);
            if (generation.HasMember("minimumHeight"))
                archetype.generation->minimumHeight =
                    requiredNumber(generation, "minimumHeight", context);
            if (generation.HasMember("maximumHeight"))
                archetype.generation->maximumHeight =
                    requiredNumber(generation, "maximumHeight", context);
            if (generation.HasMember("maximumSlopeDegrees"))
                archetype.generation->maximumSlope =
                    requiredNumber(generation, "maximumSlopeDegrees", context);
            if ((archetype.generation->minimumHeight >= 0.0F &&
                 archetype.generation->minimumHeight > 1.0F) ||
                (archetype.generation->maximumHeight >= 0.0F &&
                 archetype.generation->maximumHeight > 1.0F) ||
                (archetype.generation->minimumHeight >= 0.0F &&
                 archetype.generation->maximumHeight >= 0.0F &&
                 archetype.generation->minimumHeight > archetype.generation->maximumHeight) ||
                archetype.generation->maximumSlope > 90.0F)
                throw std::runtime_error(context + " has invalid terrain limits");
            if (archetype.generation->allowedBiomes.empty() ||
                archetype.generation->minimumMoisture < 0.0F ||
                archetype.generation->maximumMoisture > 1.0F ||
                archetype.generation->minimumMoisture > archetype.generation->maximumMoisture ||
                archetype.generation->regionScale <= 0.0F ||
                archetype.generation->regionThreshold < 0.0F ||
                archetype.generation->regionThreshold > 1.0F ||
                archetype.generation->minimumClustersPerSquareChunk < 0.0F ||
                archetype.generation->minimumClustersPerSquareChunk >
                    archetype.generation->maximumClustersPerSquareChunk ||
                archetype.generation->minimumClusterRadius <= 0.0F ||
                archetype.generation->minimumClusterRadius >
                    archetype.generation->maximumClusterRadius ||
                archetype.generation->minimumNodesPerCluster == 0 ||
                archetype.generation->minimumNodesPerCluster >
                    archetype.generation->maximumNodesPerCluster ||
                archetype.generation->placementAttemptsPerCluster == 0 ||
                archetype.generation->minimumNodeSpacing <= 0.0F ||
                archetype.generation->minimumClusterSpacing <= 0.0F ||
                archetype.generation->minimumCapacityMultiplier <= 0.0F ||
                archetype.generation->minimumCapacityMultiplier >
                    archetype.generation->maximumCapacityMultiplier)
                throw std::runtime_error(context + " has invalid region/cluster settings");
            if (archetype.generation->startingNodesPerPlayer > 0 &&
                (archetype.generation->startingMinimumDistance <= 0.0F ||
                 archetype.generation->startingMaximumDistance < archetype.generation->startingMinimumDistance))
                throw std::runtime_error("Definition '" + archetype.id +
                                         "' has invalid starting resource guarantee");
        }
#endif
        archetype.bodyHeight = kind == EntityKind::building ? 5.F : 2.F;
        if (item->value.HasMember("bodyHeight")) {
            archetype.bodyHeight = requiredNumber(item->value, "bodyHeight", "Entity body height");
            if (!std::isfinite(archetype.bodyHeight) || archetype.bodyHeight <= 0)
                throw std::runtime_error("Invalid entity bodyHeight");
        }
        if (item->value.HasMember("nameKey") && item->value["nameKey"].IsString())
            archetype.nameKey = item->value["nameKey"].GetString();
        if (item->value.HasMember("presentation") && item->value["presentation"].IsString())
            archetype.presentation = item->value["presentation"].GetString();
        if (archetype.presentation.empty())
            archetype.presentation = archetype.id;
        if (archetype.nameKey.empty())
            archetype.nameKey = "entity." + archetype.id;
        for (const std::string& tag : strings(item->value, "tags"))
            archetype.tags.insert(tag);
        for (const std::string& component : strings(item->value, "components"))
            archetype.components.insert(component);
        static const std::unordered_set<std::string> knownComponents{"health",
                                                                     "vision",
                                                                     "unit",
                                                                     "gatherer",
                                                                     "combat",
                                                                     "resource",
                                                                     "processor",
                                                                     "production",
                                                                     "buildingUpgrades",
                                                                     "upgrades"};
        for (const std::string& component : archetype.components)
            if (!knownComponents.contains(component))
                throw std::runtime_error("Definition '" + archetype.id +
                                         "' has unknown component '" + component + "' in " +
                                         path.string());
        archetype.availableUpgrades = strings(item->value, "availableUpgrades");
        for (const std::string& weapon : strings(item->value, "weapons"))
            archetype.weapons.emplace_back(weapon);
        if (item->value.HasMember("health") && item->value["health"].IsNumber())
            archetype.stats[GameplayStat::health] = item->value["health"].GetFloat();
        if (item->value.HasMember("vision") && item->value["vision"].IsObject()) {
            const auto& vision = item->value["vision"];
            if (vision.HasMember("heightBonus")) {
                if (!vision["heightBonus"].IsBool())
                    throw std::runtime_error("Vision heightBonus must be a boolean");
                archetype.visionHeightBonus = vision["heightBonus"].GetBool();
            }
            archetype.stats[GameplayStat::sightRange] =
                requiredNumber(vision, "range", "Definition '" + archetype.id + "' vision");
        }
        if (item->value.HasMember("movement") && item->value["movement"].IsObject()) {
            const auto& movement = item->value["movement"];
            if (movement.HasMember("type") && movement["type"].IsString())
                archetype.movement.type = movement["type"].GetString();
            if (archetype.movement.type != "ground" && archetype.movement.type != "flying")
                throw std::runtime_error("Definition '" + archetype.id +
                                         "' has unsupported movement type '" +
                                         archetype.movement.type + "'");
            archetype.movement.speed =
                requiredNumber(movement, "speed", "Definition '" + archetype.id + "' movement");
            if (!movement.HasMember("domains") || !movement["domains"].IsArray() ||
                movement["domains"].Empty())
                throw std::runtime_error("Definition '" + archetype.id +
                                         "' movement requires at least one domain");
            archetype.movement.domains = 0;
            for (const auto& domainValue : movement["domains"].GetArray()) {
                if (!domainValue.IsString())
                    throw std::runtime_error("Definition '" + archetype.id +
                                             "' has a non-string movement domain");
                const std::string_view domain = domainValue.GetString();
                if (domain == "land")
                    archetype.movement.domains |= movementDomainBit(MovementDomain::land);
                else if (domain == "water")
                    archetype.movement.domains |= movementDomainBit(MovementDomain::water);
                else if (domain == "air")
                    archetype.movement.domains |= movementDomainBit(MovementDomain::air);
                else
                    throw std::runtime_error("Definition '" + archetype.id +
                                             "' has unknown movement domain '" +
                                             std::string(domain) + "'");
            }
            if (movement.HasMember("ignoreEntityObstacles")) {
                if (!movement["ignoreEntityObstacles"].IsBool())
                    throw std::runtime_error("Definition '" + archetype.id +
                                             "' ignoreEntityObstacles must be boolean");
                archetype.movement.ignoresEntityObstacles =
                    movement["ignoreEntityObstacles"].GetBool();
            }
            if (movement.HasMember("turnRateDegrees")) {
                archetype.movement.turnRateDegrees =
                    requiredNumber(movement, "turnRateDegrees", "Movement turning");
                if (!std::isfinite(archetype.movement.turnRateDegrees) ||
                    archetype.movement.turnRateDegrees < 0)
                    throw std::runtime_error("Invalid movement turnRateDegrees");
            }
            for (const auto& [name, value] : {
                     std::pair{"reverseSpeedScale", &archetype.movement.reverseSpeedScale},
                     std::pair{"acceleration", &archetype.movement.acceleration},
                     std::pair{"braking", &archetype.movement.braking},
                     std::pair{"coastingDeceleration", &archetype.movement.coastingDeceleration}}) {
                if (movement.HasMember(name))
                    *value = requiredNumber(movement, name, "Vehicle movement");
                if (!std::isfinite(*value) || *value <= 0 ||
                    (std::string_view{name} == "reverseSpeedScale" && *value > 1))
                    throw std::runtime_error(std::string{"Invalid vehicle movement "} + name);
            }
            archetype.stats[GameplayStat::movementSpeed] = archetype.movement.speed;
        }
        if (item->value.HasMember("cargo") && item->value["cargo"].IsObject())
            archetype.stats[GameplayStat::carryCapacity] = requiredNumber(
                item->value["cargo"], "capacity", "Definition '" + archetype.id + "' cargo");
        if (item->value.HasMember("battery") && item->value["battery"].IsObject()) {
            const auto& battery = item->value["battery"];
            archetype.battery = BatteryDefinition{
                requiredNumber(battery, "capacity", "Definition '" + archetype.id + "' battery"),
                requiredNumber(
                    battery, "movementDrainPerSecond", "Definition '" + archetype.id + "' battery"),
                requiredNumber(
                    battery, "reserveThreshold", "Definition '" + archetype.id + "' battery")};
            if (archetype.battery->capacity <= 0.0F ||
                archetype.battery->movementDrainPerSecond < 0.0F ||
                archetype.battery->reserveThreshold < 0.0F ||
                archetype.battery->reserveThreshold > archetype.battery->capacity)
                throw std::runtime_error("Definition '" + archetype.id +
                                         "' has invalid battery values");
        }
        if (item->value.HasMember("repair")) {
            const auto& repair = item->value["repair"];
            if (!repair.IsObject())
                throw std::runtime_error("Definition '" + archetype.id +
                                         "' has invalid repair values");
            archetype.repair = RepairDefinition{
                requiredNumber(repair, "healthPerTick", "Repair '" + archetype.id + "'"),
                requiredNumber(repair, "batteryPerTick", "Repair '" + archetype.id + "'")};
            if (!std::isfinite(archetype.repair->healthPerTick) ||
                !std::isfinite(archetype.repair->batteryPerTick) ||
                archetype.repair->healthPerTick <= 0.0F ||
                archetype.repair->batteryPerTick <= 0.0F || !archetype.battery ||
                !std::isfinite(archetype.battery->capacity) ||
                archetype.repair->batteryPerTick > archetype.battery->capacity)
                throw std::runtime_error("Definition '" + archetype.id +
                                         "' has invalid repair values");
        }
        if (item->value.HasMember("powerDevice") && item->value["powerDevice"].IsString())
            archetype.powerDevice.emplace(item->value["powerDevice"].GetString());
        if (item->value.HasMember("stats") && item->value["stats"].IsObject())
            for (auto stat = item->value["stats"].MemberBegin();
                 stat != item->value["stats"].MemberEnd();
                 ++stat)
                if (stat->value.IsNumber())
                    archetype.stats[parseStat(stat->name.GetString())] = stat->value.GetFloat();
        const std::string id = archetype.id;
        if (!entities_.emplace(id, std::move(archetype)).second)
            throw std::runtime_error("Duplicate gameplay definition id '" + id + "'");
        auto& ids = kind == EntityKind::unit       ? unitIds_
                    : kind == EntityKind::building ? buildingIds_
                                                   : resourceIds_;
        ids.insert(id);
    }
}

void DefinitionRegistry::loadResources(const std::filesystem::path& path) {
    auto data = document(path);
    if (!data.HasMember("resources") || !data["resources"].IsObject())
        throw std::runtime_error("Resource definition file has no 'resources' object: " +
                                 path.string());
    for (auto item = data["resources"].MemberBegin(); item != data["resources"].MemberEnd();
         ++item) {
        if (!item->value.IsObject())
            throw std::runtime_error("Invalid resource definition in " + path.string());
        ResourceDefinition definition;
        definition.id = item->name.GetString();
        const auto& value = item->value;
        if (!value.HasMember("nameKey") || !value["nameKey"].IsString() ||
            !value.HasMember("icon") || !value["icon"].IsString() || !value.HasMember("storage") ||
            !value["storage"].IsString())
            throw std::runtime_error("Resource '" + definition.id +
                                     "' requires nameKey, icon, and storage");
        definition.nameKey = value["nameKey"].GetString();
        definition.icon = value["icon"].GetString();
        for (const std::string& tag : strings(value, "tags"))
            definition.tags.insert(tag);
        const std::string storage = value["storage"].GetString();
        if (storage == "cargo")
            definition.storage = ResourceStorageKind::cargo;
        else if (storage == "stockpile")
            definition.storage = ResourceStorageKind::stockpile;
        else if (storage == "network")
            definition.storage = ResourceStorageKind::network;
        else
            throw std::runtime_error("Resource '" + definition.id + "' has unknown storage kind '" +
                                     storage + "'");
        if (!value.HasMember("category") || !value["category"].IsString())
            throw std::runtime_error("Resource '" + definition.id + "' requires category");
        const std::string category = value["category"].GetString();
        if (category == "raw")
            definition.category = ResourceCategory::raw;
        else if (category == "processed")
            definition.category = ResourceCategory::processed;
        else if (category == "strategic")
            definition.category = ResourceCategory::strategic;
        else if (category == "infrastructure")
            definition.category = ResourceCategory::infrastructure;
        else
            throw std::runtime_error("Resource '" + definition.id + "' has unknown category '" +
                                     category + "'");
        if ((definition.storage == ResourceStorageKind::cargo) !=
            (definition.category == ResourceCategory::raw))
            throw std::runtime_error("Resource '" + definition.id +
                                     "' must use cargo storage exactly when category is raw");
        if (value.HasMember("enabled") && value["enabled"].IsBool())
            definition.enabled = value["enabled"].GetBool();
        resourceOrder_.push_back(definition.id);
        if (!resourceTypes_.emplace(definition.id, std::move(definition)).second)
            throw std::runtime_error("Duplicate resource definition id '" +
                                     std::string(item->name.GetString()) + "'");
    }
}

void DefinitionRegistry::loadResourceFields(const std::filesystem::path& path) {
    const auto data = document(path);
    if (!data.HasMember("resourceFields") || !data["resourceFields"].IsObject())
        throw std::runtime_error("Missing resourceFields collection");
    for (auto item = data["resourceFields"].MemberBegin();
         item != data["resourceFields"].MemberEnd();
         ++item) {
        if (!item->value.IsObject())
            throw std::runtime_error("Invalid resource field definition");
        ResourceFieldDefinition field;
        field.id = item->name.GetString();
        const auto& value = item->value;
        const std::string context = "Resource field '" + field.id + "'";
        if (!value.HasMember("resourceType") || !value["resourceType"].IsString() ||
            !value.HasMember("variants") || !value["variants"].IsArray() ||
            value["variants"].Empty() || !value.HasMember("generation") ||
            !value["generation"].IsObject())
            throw std::runtime_error(context + " is incomplete");
        field.resourceType = ResourceId{value["resourceType"].GetString()};
        for (const auto& variant : value["variants"].GetArray()) {
            if (!variant.IsString())
                throw std::runtime_error(context + " has an invalid node variant");
            field.variants.push_back({ResourceArchetypeId{variant.GetString()}});
        }
        if (value.HasMember("terrainV2Composition")) {
            const auto& composition = value["terrainV2Composition"];
            if (composition.IsObject() && composition.HasMember("decorativeFringe")) {
                const auto& fringe = composition["decorativeFringe"];
                auto& settings = field.decorativeFringe;
                if (!fringe.IsObject() || !fringe.HasMember("variants") ||
                    !fringe["variants"].IsArray() || fringe["variants"].Empty() ||
                    !fringe.HasMember("maximumPieces") || !fringe["maximumPieces"].IsUint())
                    throw std::runtime_error(context + " has invalid decorative fringe");
                for (const auto& variant : fringe["variants"].GetArray()) {
                    if (!variant.IsString())
                        throw std::runtime_error(context + " has invalid rubble variant");
                    settings.variants.emplace_back(variant.GetString());
                }
                settings.chance = requiredNumber(fringe, "chance", context);
                settings.minimumDistance = requiredNumber(fringe, "minimumDistance", context);
                settings.maximumDistance = requiredNumber(fringe, "maximumDistance", context);
                settings.minimumScale = requiredNumber(fringe, "minimumScale", context);
                settings.maximumScale = requiredNumber(fringe, "maximumScale", context);
                settings.maximumPieces = fringe["maximumPieces"].GetUint();
                if (fringe.HasMember("connectionSpacing")) {
                    settings.connectionSpacing =
                        requiredNumber(fringe, "connectionSpacing", context);
                    settings.connectionWidth = requiredNumber(fringe, "connectionWidth", context);
                    settings.maximumConnectionLength =
                        requiredNumber(fringe, "maximumConnectionLength", context);
                    if (!std::isfinite(settings.connectionSpacing) ||
                        settings.connectionSpacing < .4F || settings.connectionSpacing > 4 ||
                        !std::isfinite(settings.connectionWidth) ||
                        settings.connectionWidth < .1F || settings.connectionWidth > 1.5F ||
                        !std::isfinite(settings.maximumConnectionLength) ||
                        settings.maximumConnectionLength < 1 ||
                        settings.maximumConnectionLength > 32)
                        throw std::runtime_error(context + " has invalid rubble connections");
                }
                for (const float number : {settings.chance,
                                           settings.minimumDistance,
                                           settings.maximumDistance,
                                           settings.minimumScale,
                                           settings.maximumScale})
                    if (!std::isfinite(number))
                        throw std::runtime_error(context + " has nonfinite rubble settings");
                if (settings.chance < 0 || settings.chance > 1 || settings.minimumDistance < .3F ||
                    settings.maximumDistance < settings.minimumDistance ||
                    settings.maximumDistance > 3 || settings.minimumScale <= 0 ||
                    settings.maximumScale < settings.minimumScale || settings.maximumScale > .5F ||
                    settings.maximumPieces == 0 || settings.maximumPieces > 3)
                    throw std::runtime_error(context + " has excessive decorative fringe");
            }
            if (composition.IsObject() && composition.HasMember("harvestNodes")) {
                const auto& harvestNodes = composition["harvestNodes"];
                if (!harvestNodes.IsArray() || harvestNodes.Empty() || harvestNodes.Size() > 32)
                    throw std::runtime_error(context + " has invalid harvest nodes");
                for (const auto& node : harvestNodes.GetArray()) {
                    if (!node.IsString())
                        throw std::runtime_error(context + " has invalid harvest node");
                    field.terrainV2HarvestNodes.emplace_back(node.GetString());
                }
            }
            if (!composition.IsObject() || !composition.HasMember("fieldRadius") ||
                !composition["fieldRadius"].IsArray() || composition["fieldRadius"].Size() != 2 ||
                !composition["fieldRadius"][0].IsNumber() ||
                !composition["fieldRadius"][1].IsNumber() || !composition.HasMember("nodes") ||
                !composition["nodes"].IsObject())
                throw std::runtime_error(context + " has invalid V2 composition");
            field.terrainV2MinimumRadius = composition["fieldRadius"][0].GetFloat();
            field.terrainV2MaximumRadius = composition["fieldRadius"][1].GetFloat();
            field.terrainV2NodeSpacing = requiredNumber(composition, "minimumNodeSpacing", context);
            field.terrainV2DirectionalBias =
                requiredNumber(composition, "directionalBias", context);
            if (!std::isfinite(field.terrainV2MinimumRadius) ||
                !std::isfinite(field.terrainV2MaximumRadius) || field.terrainV2MinimumRadius <= 0 ||
                field.terrainV2MaximumRadius < field.terrainV2MinimumRadius ||
                !std::isfinite(field.terrainV2NodeSpacing) || field.terrainV2NodeSpacing <= 0 ||
                !std::isfinite(field.terrainV2DirectionalBias) ||
                field.terrainV2DirectionalBias < 0 || field.terrainV2DirectionalBias > 1)
                throw std::runtime_error(context + " has invalid V2 radius range");
            for (auto node = composition["nodes"].MemberBegin();
                 node != composition["nodes"].MemberEnd();
                 ++node) {
                const auto found = std::find_if(
                    field.variants.begin(), field.variants.end(), [&](const auto& variant) {
                        return variant.node.value == node->name.GetString();
                    });
                if (found == field.variants.end() || !node->value.IsString() ||
                    node->value.GetStringLength() == 0)
                    throw std::runtime_error(context + " has invalid V2 node mapping");
                found->terrainV2Node = ResourceArchetypeId{node->value.GetString()};
            }
        }
        const auto& generation = value["generation"];
        auto& settings = field.generation;
        if (!generation.HasMember("stream") || !generation["stream"].IsString())
            throw std::runtime_error(context + " requires stream");
        settings.stream = generation["stream"].GetString();
        for (const std::string& biome : strings(generation, "preferredBiomes"))
            settings.preferredBiomes.emplace_back(biome);
        const auto range = [&](const char* key) {
            if (!generation.HasMember(key) || !generation[key].IsArray() ||
                generation[key].Size() != 2 || !generation[key][0].IsNumber() ||
                !generation[key][1].IsNumber())
                throw std::runtime_error(context + " requires two-number range '" + key + "'");
            return std::pair{generation[key][0].GetFloat(), generation[key][1].GetFloat()};
        };
        std::tie(settings.minimumMoisture, settings.maximumMoisture) = range("preferredMoisture");
        std::tie(settings.minimumHeight, settings.maximumHeight) = range("preferredHeight");
        std::tie(settings.minimumFieldRadius, settings.maximumFieldRadius) = range("fieldRadius");
        const auto inventory = [&](const char* key, auto& output) {
            if (!generation.HasMember(key) || !generation[key].IsArray())
                throw std::runtime_error(context + " requires node inventory '" + key + "'");
            for (const auto& value : generation[key].GetArray()) {
                if (!value.IsString())
                    throw std::runtime_error(context + " has invalid node inventory");
                const ResourceArchetypeId node{value.GetString()};
                if (std::none_of(field.variants.begin(),
                                 field.variants.end(),
                                 [&](const auto& variant) { return variant.node == node; }))
                    throw std::runtime_error(context + " inventory references unknown variant");
                output.push_back(node);
            }
        };
        inventory("startingNodes", settings.startingNodes);
        inventory("expansionNodes", settings.expansionNodes);
        settings.regionScale = requiredNumber(generation, "regionScale", context);
        settings.fieldsPerSquareChunk = requiredNumber(generation, "fieldsPerSquareChunk", context);
        settings.minimumNodeSpacing = requiredNumber(generation, "minimumNodeSpacing", context);
        settings.minimumFieldSeparation =
            requiredNumber(generation, "minimumFieldSeparation", context);
        settings.localCapacityRadius = requiredNumber(generation, "localCapacityRadius", context);
        settings.maximumLocalCapacity = requiredNumber(generation, "maximumLocalCapacity", context);
        settings.minimumExpansionTravelCost =
            requiredNumber(generation, "minimumExpansionTravelCost", context);
        settings.minimumAccessRatio = requiredNumber(generation, "minimumAccessRatio", context);
        settings.accessCostTolerance = requiredNumber(generation, "accessCostTolerance", context);
        settings.maximumSlope = requiredNumber(generation, "maximumSlopeDegrees", context);
        for (const auto key : {"placementAttemptsPerField", "maximumLayoutAttempts"})
            if (!generation.HasMember(key) || !generation[key].IsUint() ||
                generation[key].GetUint() == 0)
                throw std::runtime_error(context + " requires positive unsigned field '" + key +
                                         "'");
        settings.placementAttemptsPerField = generation["placementAttemptsPerField"].GetUint();
        settings.maximumLayoutAttempts = generation["maximumLayoutAttempts"].GetUint();
        if (!generation.HasMember("contested") || !generation["contested"].IsBool())
            throw std::runtime_error(context + " requires contested flag");
        settings.contested = generation["contested"].GetBool();
        settings.requiredTerrainTags = terrainTags(generation, "requiredTerrainTags", context);
        settings.forbiddenTerrainTags = terrainTags(generation, "forbiddenTerrainTags", context);
        const auto finite = [](float value) { return std::isfinite(value); };
        if (settings.preferredBiomes.empty() || settings.expansionNodes.empty() ||
            !finite(settings.fieldsPerSquareChunk) || settings.fieldsPerSquareChunk <= 0 ||
            settings.fieldsPerSquareChunk > 1 || !finite(settings.regionScale) ||
            settings.regionScale <= 0 || !finite(settings.minimumMoisture) ||
            !finite(settings.maximumMoisture) || settings.minimumMoisture < 0 ||
            settings.maximumMoisture > 1 || settings.minimumMoisture > settings.maximumMoisture ||
            !finite(settings.minimumHeight) || !finite(settings.maximumHeight) ||
            settings.minimumHeight < 0 || settings.maximumHeight > 1 ||
            settings.minimumHeight > settings.maximumHeight ||
            !finite(settings.minimumFieldRadius) || !finite(settings.maximumFieldRadius) ||
            settings.minimumFieldRadius <= 0 ||
            settings.minimumFieldRadius > settings.maximumFieldRadius ||
            !finite(settings.minimumNodeSpacing) || settings.minimumNodeSpacing <= 0 ||
            !finite(settings.minimumFieldSeparation) || settings.minimumFieldSeparation < 0 ||
            !finite(settings.localCapacityRadius) || settings.localCapacityRadius <= 0 ||
            !finite(settings.maximumLocalCapacity) || settings.maximumLocalCapacity <= 0 ||
            !finite(settings.minimumExpansionTravelCost) ||
            settings.minimumExpansionTravelCost < 0 || !finite(settings.minimumAccessRatio) ||
            settings.minimumAccessRatio <= 0 || settings.minimumAccessRatio > 1 ||
            !finite(settings.accessCostTolerance) || settings.accessCostTolerance < 0 ||
            !finite(settings.maximumSlope) || settings.maximumSlope <= 0 ||
            settings.maximumSlope > 90 || (settings.contested && !settings.startingNodes.empty()))
            throw std::runtime_error(context + " has invalid generation settings");
        if (resourceFields_.contains(field.id))
            throw std::runtime_error("Duplicate resource field '" + field.id + "'");
        resourceFields_.emplace(field.id, std::move(field));
    }
}

void DefinitionRegistry::loadConversions(const std::filesystem::path& path) {
    const auto data = document(path);
    if (!data.HasMember("conversions") || !data["conversions"].IsArray())
        throw std::runtime_error("Conversion definitions require a conversions array: " +
                                 path.string());
    for (const auto& value : data["conversions"].GetArray()) {
        if (!value.IsObject() || !value.HasMember("id") || !value["id"].IsString() ||
            !value.HasMember("processor") || !value["processor"].IsString() ||
            !value.HasMember("input") || !value["input"].IsString() || !value.HasMember("output") ||
            !value["output"].IsString())
            throw std::runtime_error("Invalid resource conversion in " + path.string());
        ResourceConversionDefinition definition;
        definition.id = value["id"].GetString();
        definition.processor = BuildingArchetypeId{value["processor"].GetString()};
        definition.input = ResourceId{value["input"].GetString()};
        definition.output = ResourceId{value["output"].GetString()};
        definition.outputPerInput =
            requiredNumber(value, "outputPerInput", "Conversion '" + definition.id + "'");
        definition.requiredPower =
            requiredNumber(value, "requiredPower", "Conversion '" + definition.id + "'");
        if (value.HasMember("priority")) {
            if (!value["priority"].IsInt())
                throw std::runtime_error("Conversion '" + definition.id +
                                         "' priority must be an integer");
            definition.priority = value["priority"].GetInt();
        }
        if (definition.outputPerInput <= 0.0F || definition.requiredPower < 0.0F)
            throw std::runtime_error("Conversion '" + definition.id + "' has invalid values");
        if (!conversions_.emplace(definition.id, std::move(definition)).second)
            throw std::runtime_error("Duplicate conversion definition id");
    }
}

std::vector<const ResourceDefinition*> DefinitionRegistry::enabledResources() const {
    std::vector<const ResourceDefinition*> result;
    for (const std::string& id : resourceOrder_) {
        const auto found = resourceTypes_.find(id);
        if (found != resourceTypes_.end() && found->second.enabled)
            result.push_back(&found->second);
    }
    return result;
}

void DefinitionRegistry::loadWeapons(const std::filesystem::path& path) {
    auto data = document(path);
    if (!data.HasMember("weapons") || !data["weapons"].IsObject())
        throw std::runtime_error("Weapon definition file has no 'weapons' object: " +
                                 path.string());
    for (auto item = data["weapons"].MemberBegin(); item != data["weapons"].MemberEnd(); ++item) {
        if (!item->value.IsObject())
            throw std::runtime_error("Invalid weapon definition in " + path.string());
        WeaponDefinition definition;
        definition.id = item->name.GetString();
        const auto& value = item->value;
        if (!value.HasMember("damage") || !value["damage"].IsObject())
            throw std::runtime_error("Weapon '" + definition.id + "' requires damage");
        const auto& damage = value["damage"];
        if (!damage.HasMember("type") || !damage["type"].IsString())
            throw std::runtime_error("Weapon '" + definition.id + "' requires damage.type");
        definition.damageType = damage["type"].GetString();
        static const std::unordered_set<std::string> damageTypes{
            "kinetic", "explosive", "incendiary", "electronic"};
        if (!damageTypes.contains(definition.damageType))
            throw std::runtime_error("Weapon '" + definition.id + "' has unknown damage type '" +
                                     definition.damageType + "'");
        for (const std::string& tag : strings(value, "tags"))
            definition.tags.insert(tag);
        definition.damage = requiredNumber(damage, "amount", "Weapon '" + definition.id + "'");
        definition.range = requiredNumber(value, "range", "Weapon '" + definition.id + "'");
        if (!value.HasMember("cooldownTicks") || !value["cooldownTicks"].IsUint() ||
            value["cooldownTicks"].GetUint() == 0)
            throw std::runtime_error("Weapon '" + definition.id +
                                     "' requires positive cooldownTicks");
        definition.cooldownTicks = value["cooldownTicks"].GetUint();
        definition.accuracy = requiredNumber(value, "accuracy", "Weapon '" + definition.id + "'");
        const auto geometry = [&](const char* name, float& field) {
            if (value.HasMember(name)) field=requiredNumber(value,name,"Weapon geometry");
            if (!std::isfinite(field)) throw std::runtime_error("Nonfinite weapon geometry");
        };
        geometry("turretTurnRateDegrees",definition.turretTurnRateDegrees);
        geometry("turretPitchRateDegrees",definition.turretPitchRateDegrees);
        geometry("minimumPitchDegrees",definition.minimumPitchDegrees);
        geometry("maximumPitchDegrees",definition.maximumPitchDegrees);
        geometry("pitchPivotForward",definition.pitchPivotForward);
        geometry("muzzleSide",definition.muzzleSide);
        if (definition.turretTurnRateDegrees<0 || definition.turretPitchRateDegrees<=0 ||
            definition.minimumPitchDegrees>definition.maximumPitchDegrees ||
            definition.minimumPitchDegrees< -89 || definition.maximumPitchDegrees>89 || definition.pitchPivotForward<0)
            throw std::runtime_error("Invalid turret geometry");
        if (value.HasMember("muzzleHeight"))
            definition.muzzleHeight = requiredNumber(value, "muzzleHeight", "Weapon muzzle");
        if (value.HasMember("muzzleForward"))
            definition.muzzleForward = requiredNumber(value, "muzzleForward", "Weapon muzzle");
        if (!std::isfinite(definition.muzzleHeight) || !std::isfinite(definition.muzzleForward) ||
            definition.muzzleHeight < 0 || definition.muzzleForward < 0)
            throw std::runtime_error("Invalid weapon muzzle geometry");
        if (definition.damage < 0.0F || definition.range < 0.0F || definition.accuracy < 0.0F ||
            definition.accuracy > 1.0F)
            throw std::runtime_error("Weapon '" + definition.id + "' has an invalid value");
        for (const std::string& target : strings(value, "validTargets"))
            definition.validTargets.insert(target);
        static const std::unordered_set<std::string> targetTypes{"ground", "air", "structure"};
        for (const std::string& target : definition.validTargets)
            if (!targetTypes.contains(target))
                throw std::runtime_error("Weapon '" + definition.id +
                                         "' has unknown target type '" + target + "'");
        if (definition.validTargets.empty())
            throw std::runtime_error("Weapon '" + definition.id + "' requires validTargets");
        if (!weapons_.emplace(definition.id, std::move(definition)).second)
            throw std::runtime_error("Duplicate weapon definition id '" +
                                     std::string(item->name.GetString()) + "'");
    }
}

void DefinitionRegistry::loadPowerDevices(const std::filesystem::path& path) {
    auto data = document(path);
    if (!data.HasMember("devices") || !data["devices"].IsObject())
        throw std::runtime_error("Power definition file has no 'devices' object: " + path.string());
    for (auto item = data["devices"].MemberBegin(); item != data["devices"].MemberEnd(); ++item) {
        if (!item->value.IsObject())
            throw std::runtime_error("Invalid power device definition in " + path.string());
        PowerDeviceDefinition definition;
        definition.id = item->name.GetString();
        for (const std::string& tag : strings(item->value, "tags"))
            definition.tags.insert(tag);
        const auto optional = [&item](const char* key) {
            return item->value.HasMember(key) && item->value[key].IsNumber()
                       ? item->value[key].GetFloat()
                       : 0.0F;
        };
        definition.production = optional("production");
        definition.consumption = optional("consumption");
        definition.storage = optional("storage");
        definition.connectionRange = optional("connectionRange");
        definition.transferLimit = optional("transferLimit");
        definition.chargePerTick = optional("chargePerTick");
        definition.storageChargePerTick = optional("storageChargePerTick");
        definition.storageDischargePerTick = optional("storageDischargePerTick");
        if (item->value.HasMember("maximumConnections")) {
            if (!item->value["maximumConnections"].IsUint())
                throw std::runtime_error("Power device maximumConnections must be unsigned");
            definition.maximumConnections = item->value["maximumConnections"].GetUint();
        }
        if (item->value.HasMember("chargingSlots")) {
            if (!item->value["chargingSlots"].IsUint())
                throw std::runtime_error("Power device chargingSlots must be unsigned");
            definition.chargingSlots = item->value["chargingSlots"].GetUint();
        }
        if (item->value.HasMember("priority")) {
            if (!item->value["priority"].IsString())
                throw std::runtime_error("Power device priority must be low, medium, or high");
            const std::string priority = item->value["priority"].GetString();
            if (priority == "low")
                definition.priority = PowerPriority::low;
            else if (priority == "medium")
                definition.priority = PowerPriority::medium;
            else if (priority == "high")
                definition.priority = PowerPriority::high;
            else
                throw std::runtime_error("Power device priority must be low, medium, or high");
        }
        for (const float value : {definition.production,
                                  definition.consumption,
                                  definition.storage,
                                  definition.connectionRange,
                                  definition.transferLimit,
                                  definition.chargePerTick,
                                  definition.storageChargePerTick,
                                  definition.storageDischargePerTick})
            if (!std::isfinite(value))
                throw std::runtime_error("Power device '" + definition.id +
                                         "' requires finite values");
        if (definition.production < 0.0F || definition.consumption < 0.0F ||
            definition.storage < 0.0F || definition.connectionRange < 0.0F ||
            definition.transferLimit < 0.0F || definition.chargePerTick < 0.0F ||
            definition.storageChargePerTick < 0.0F || definition.storageDischargePerTick < 0.0F)
            throw std::runtime_error("Power device '" + definition.id + "' has a negative value");
        if (definition.connectionRange > 0.0F && definition.maximumConnections == 0)
            throw std::runtime_error("Power device '" + definition.id +
                                     "' requires maximumConnections when connectable");
        if (definition.tags.contains("charger") &&
            (definition.chargePerTick <= 0.0F || definition.chargingSlots == 0))
            throw std::runtime_error("Charger power device '" + definition.id +
                                     "' requires chargePerTick and chargingSlots");
        if (!powerDevices_.emplace(definition.id, std::move(definition)).second)
            throw std::runtime_error("Duplicate power device definition id '" +
                                     std::string(item->name.GetString()) + "'");
    }
}

void DefinitionRegistry::loadRecipes(const std::filesystem::path& path) {
    auto data = document(path);
    if (!data.HasMember("recipes") || !data["recipes"].IsArray())
        throw std::runtime_error("Recipe definition file has no 'recipes' array: " + path.string());
    for (const auto& value : data["recipes"].GetArray()) {
        if (!value.IsObject() || !value.HasMember("id") || !value["id"].IsString() ||
            !value.HasMember("product") || !value["product"].IsObject() ||
            !value.HasMember("durationTicks") || !value["durationTicks"].IsUint() ||
            value["durationTicks"].GetUint() == 0)
            throw std::runtime_error("Invalid recipe definition in " + path.string());
        RecipeDefinition definition;
        definition.id = value["id"].GetString();
        if (value.HasMember("producer")) {
            if (!value["producer"].IsString())
                throw std::runtime_error("Recipe producer must be a string");
            definition.producer = value["producer"].GetString();
        }
        definition.durationTicks = value["durationTicks"].GetUint();
        if (value.HasMember("constructionPower"))
            definition.constructionPower =
                requiredNumber(value, "constructionPower", "Recipe '" + definition.id + "'");
        if (value.HasMember("workStep"))
            definition.workStep =
                requiredNumber(value, "workStep", "Recipe '" + definition.id + "'");
        if (value.HasMember("dronePowerPerStep"))
            definition.dronePowerPerStep =
                requiredNumber(value, "dronePowerPerStep", "Recipe '" + definition.id + "'");
        for (const std::string& tag : strings(value, "tags"))
            definition.tags.insert(tag);
        const auto& product = value["product"];
        if (product.HasMember("unit") && product["unit"].IsString()) {
            definition.product.kind = RecipeProductKind::unit;
            definition.product.id = product["unit"].GetString();
        } else if (product.HasMember("building") && product["building"].IsString()) {
            definition.product.kind = RecipeProductKind::building;
            definition.product.id = product["building"].GetString();
        } else if (product.HasMember("resource") && product["resource"].IsString()) {
            definition.product.kind = RecipeProductKind::resource;
            definition.product.id = product["resource"].GetString();
        } else
            throw std::runtime_error("Recipe '" + definition.id + "' has an invalid product");
        if (product.HasMember("amount")) {
            if (!product["amount"].IsUint() || product["amount"].GetUint() == 0)
                throw std::runtime_error("Recipe '" + definition.id + "' has invalid amount");
            definition.product.amount = product["amount"].GetUint();
        }
        if (value.HasMember("cost")) {
            if (!value["cost"].IsObject())
                throw std::runtime_error("Recipe '" + definition.id + "' has invalid cost");
            for (auto cost = value["cost"].MemberBegin(); cost != value["cost"].MemberEnd();
                 ++cost) {
                if (!cost->value.IsNumber() || cost->value.GetFloat() < 0.0F)
                    throw std::runtime_error("Recipe '" + definition.id + "' has invalid cost");
                definition.cost.emplace(cost->name.GetString(), cost->value.GetFloat());
            }
        }
        if (definition.product.kind == RecipeProductKind::building &&
            definition.tags.contains("construction") &&
            (definition.constructionPower <= 0.0F || definition.workStep <= 0.0F ||
             definition.dronePowerPerStep <= 0.0F))
            throw std::runtime_error(
                "Construction recipe '" + definition.id +
                "' requires positive constructionPower, workStep, and dronePowerPerStep");
        if (!recipes_.emplace(definition.id, std::move(definition)).second)
            throw std::runtime_error("Duplicate recipe definition id '" +
                                     std::string(value["id"].GetString()) + "'");
    }
}

void DefinitionRegistry::loadReferenceKeys(const std::filesystem::path& presentationPath,
                                           const std::filesystem::path& localizationPath) {
    auto presentations = document(presentationPath);
    if (!presentations.HasMember("entities") || !presentations["entities"].IsObject())
        throw std::runtime_error("Presentation catalogue has no 'entities' object: " +
                                 presentationPath.string());
    for (auto item = presentations["entities"].MemberBegin();
         item != presentations["entities"].MemberEnd();
         ++item) {
        presentationIds_.insert(item->name.GetString());
        if (item->value.IsObject() && item->value.HasMember("icon") &&
            item->value["icon"].IsString())
            presentationIcons_.insert_or_assign(item->name.GetString(),
                                                item->value["icon"].GetString());
    }
    auto localization = document(localizationPath);
    for (auto item = localization.MemberBegin(); item != localization.MemberEnd(); ++item)
        localizationKeys_.insert(item->name.GetString());
}

const std::string& DefinitionRegistry::presentationIcon(PresentationId id) const {
    static const std::string missing{"status_asset_failed"};
    const auto found = presentationIcons_.find(id.value);
    return found == presentationIcons_.end() ? missing : found->second;
}

void DefinitionRegistry::validateReferences() const {
    for (const auto& [id, entity] : entities_) {
        if (entity.kind == EntityKind::building &&
            !localizationKeys_.contains(entity.descriptionKey))
            throw std::runtime_error("Building '" + id + "' references unknown descriptionKey");
        for (const auto& required : entity.requiredUpgrades)
            if (!upgrades_.contains(required))
                throw std::runtime_error(
                    "Building '" + id + "' references unknown required upgrade '" + required + "'");
        if (!presentationIds_.contains(entity.presentation))
            throw std::runtime_error("Entity '" + id + "' references unknown presentation '" +
                                     entity.presentation + "'");
        if (!localizationKeys_.contains(entity.nameKey))
            throw std::runtime_error("Entity '" + id + "' references unknown localization key '" +
                                     entity.nameKey + "'");
        for (const WeaponId& weaponId : entity.weapons)
            if (!weapons_.contains(weaponId.value))
                throw std::runtime_error("Entity '" + id + "' references unknown weapon '" +
                                         weaponId.value + "'");
        if (entity.powerDevice && !powerDevices_.contains(entity.powerDevice->value))
            throw std::runtime_error("Entity '" + id + "' references unknown power device '" +
                                     entity.powerDevice->value + "'");
        if (!entity.upgradeTo.empty() && !buildingIds_.contains(entity.upgradeTo))
            throw std::runtime_error("Entity '" + id + "' references unknown upgrade target '" +
                                     entity.upgradeTo + "'");
        if (!entity.resourceType.empty() && !resourceTypes_.contains(entity.resourceType))
            throw std::runtime_error("Entity '" + id + "' references unknown resource type '" +
                                     entity.resourceType + "'");
    }
    if (!unitIds_.contains(matchRules_.trainingUpgradeProduct))
        throw std::runtime_error("Match rules reference unknown training upgrade product '" +
                                 matchRules_.trainingUpgradeProduct + "'");
    for (const std::string& id : matchRules_.buildPalette)
        if (!entities_.contains(id))
            throw std::runtime_error("Build palette references unknown entity '" + id + "'");
    for (const std::string& id : matchRules_.generatedResourceFields) {
        const auto found = resourceFields_.find(id);
        if (found == resourceFields_.end())
            throw std::runtime_error("Generated resource list references invalid field '" + id +
                                     "'");
        if (!resourceTypes_.contains(found->second.resourceType.value))
            throw std::runtime_error("Resource field '" + id +
                                     "' references unknown resource type");
        for (const ResourceNodeVariant& variant : found->second.variants) {
            const auto node = entities_.find(variant.node.value);
            if (node == entities_.end() || node->second.kind != EntityKind::resource ||
                node->second.resourceType != found->second.resourceType.value)
                throw std::runtime_error("Resource field '" + id +
                                         "' references an incompatible node variant '" +
                                         variant.node.value + "'");
            if (!variant.terrainV2Node.value.empty()) {
                const auto cluster = entities_.find(variant.terrainV2Node.value);
                if (cluster == entities_.end() || cluster->second.kind != EntityKind::resource ||
                    cluster->second.resourceType != node->second.resourceType ||
                    cluster->second.resourceCapacity != node->second.resourceCapacity ||
                    cluster->second.collisionRadius > found->second.terrainV2MinimumRadius)
                    throw std::runtime_error(
                        "Resource field '" + id +
                        "' V2 composition changes capacity or exceeds its field");
            }
        }
        const auto& settings = found->second.generation;
        float smallestHarvest = std::numeric_limits<float>::max();
        for (const auto& rubbleId : found->second.decorativeFringe.variants) {
            const auto rubble = entities_.find(rubbleId.value);
            if (rubble == entities_.end() || rubble->second.kind != EntityKind::decoration ||
                rubble->second.collisionRadius != 0 ||
                !rubble->second.tags.contains("clear-on-build"))
                throw std::runtime_error(
                    "Resource rubble must be nonblocking clearable decoration");
        }
        for (const auto& nodeId : found->second.terrainV2HarvestNodes) {
            const auto node = entities_.find(nodeId.value);
            if (node == entities_.end() || node->second.kind != EntityKind::resource ||
                node->second.resourceType != found->second.resourceType.value ||
                !std::isfinite(node->second.resourceCapacity) ||
                node->second.resourceCapacity <= 0 ||
                node->second.collisionRadius > found->second.terrainV2MinimumRadius)
                throw std::runtime_error("Invalid V2 field harvest node: " + nodeId.value);
            smallestHarvest = std::min(smallestHarvest, node->second.resourceCapacity);
        }
        for (const auto& nodeId : found->second.terrainV2HarvestNodes)
            if (std::fmod(entities_.at(nodeId.value).resourceCapacity, smallestHarvest) != 0)
                throw std::runtime_error("V2 harvest capacities must use a common quantum");
        for (const auto* inventory : {&settings.startingNodes, &settings.expansionNodes}) {
            float capacity = 0;
            for (const auto& node : *inventory)
                capacity += entities_.at(node.value).resourceCapacity;
            if (!found->second.terrainV2HarvestNodes.empty() &&
                (std::fmod(capacity, smallestHarvest) != 0 || capacity / smallestHarvest > 128))
                throw std::runtime_error("V2 field budget cannot be partitioned safely");
            if (!std::isfinite(capacity) || capacity > settings.maximumLocalCapacity)
                throw std::runtime_error("Resource field '" + id +
                                         "' inventory exceeds local capacity limit");
        }
    }
    for (const VegetationGenerationDefinition& vegetation : matchRules_.vegetation) {
        const auto found = entities_.find(vegetation.archetype);
        if (found == entities_.end() || found->second.kind != EntityKind::decoration ||
            !found->second.tags.contains("vegetation") ||
            !found->second.tags.contains("clear-on-build"))
            throw std::runtime_error("Vegetation rules reference invalid clearable decoration '" +
                                     vegetation.archetype + "'");
    }
    for (const auto* starts : {&matchRules_.playerOne, &matchRules_.playerTwo})
        for (const StartingEntityDefinition& start : *starts) {
            if (!entities_.contains(start.archetype))
                throw std::runtime_error("Starting entity references unknown archetype '" +
                                         start.archetype + "'");
            if (!localizationKeys_.contains(start.nameKey))
                throw std::runtime_error("Starting entity references unknown localization key '" +
                                         start.nameKey + "'");
        }
    std::unordered_set<std::string> atlasIcons;
    const std::filesystem::path atlasPath = textureRoot_.parent_path() / "icons_atlas.json";
    if (std::filesystem::exists(atlasPath)) {
        const rapidjson::Document atlas = document(atlasPath);
        if (atlas.HasMember("regions") && atlas["regions"].IsObject())
            for (auto member = atlas["regions"].MemberBegin();
                 member != atlas["regions"].MemberEnd();
                 ++member)
                atlasIcons.emplace(member->name.GetString());
    }
    const auto iconExists = [&](const std::string& icon) {
        if (atlasIcons.contains(icon))
            return true;
        for (const char* extension : {".png", ".ppm", ".jpg", ".jpeg"})
            if (std::filesystem::exists(textureRoot_ / (icon + extension)))
                return true;
        return false;
    };
    for (const auto& [id, resource] : resourceTypes_) {
        if (!localizationKeys_.contains(resource.nameKey))
            throw std::runtime_error("Resource '" + id + "' references unknown localization key '" +
                                     resource.nameKey + "'");
        if (!iconExists(resource.icon))
            throw std::runtime_error("Resource '" + id + "' references missing icon '" +
                                     resource.icon + "'");
    }
    for (const auto& [id, definition] : upgrades_) {
        if (!definition.descriptionKey.empty() &&
            !localizationKeys_.contains(definition.descriptionKey))
            throw std::runtime_error("Upgrade '" + id + "' references unknown descriptionKey");
        // Research recipes are validated when the recipe catalogue is present; fixture-specific
        // catalogues may intentionally omit unrelated upgrades.
        if (!localizationKeys_.contains(definition.nameKey))
            throw std::runtime_error("Upgrade '" + id + "' references unknown localization key");
        if (!iconExists(definition.icon))
            throw std::runtime_error("Upgrade '" + id + "' references missing icon '" +
                                     definition.icon + "'");
        if (definition.satelliteCoverage != SatelliteCoverage::none) {
            bool lowerCoverage = definition.satelliteCoverage == SatelliteCoverage::lowResolution;
            for (const auto& prerequisite : definition.prerequisites) {
                const auto* required = upgrade(prerequisite);
                if (!required || required->satelliteCoverage >= definition.satelliteCoverage)
                    throw std::runtime_error("Satellite research requires a lower coverage tier");
                lowerCoverage = lowerCoverage || required->satelliteCoverage == SatelliteCoverage::lowResolution;
            }
            if (!lowerCoverage)
                throw std::runtime_error("High-resolution satellite requires low-resolution research");
            for (const auto& researcher : definition.allowedResearchers)
                if (!buildingIds_.contains(researcher))
                    throw std::runtime_error("Satellite research references unknown researcher");
        }
        for (const auto& modifier : definition.modifiers)
            if (!modifier.target.entity.empty() && !entities_.contains(modifier.target.entity))
                throw std::runtime_error("Upgrade '" + id + "' modifier targets unknown entity");
    }
    std::unordered_set<std::string> productionRelationships;
    for (const auto& [id, definition] : recipes_) {
        if (definition.product.kind == RecipeProductKind::unit && definition.producer.empty())
            throw std::runtime_error("Unit recipe '" + id + "' requires a producer");
        if (!definition.producer.empty() && !buildingIds_.contains(definition.producer))
            throw std::runtime_error("Recipe '" + id + "' references unknown producer '" +
                                     definition.producer + "'");
        const bool validProduct = definition.product.kind == RecipeProductKind::unit
                                      ? unitIds_.contains(definition.product.id)
                                  : definition.product.kind == RecipeProductKind::building
                                      ? buildingIds_.contains(definition.product.id)
                                      : resourceTypes_.contains(definition.product.id);
        if (!validProduct)
            throw std::runtime_error("Recipe '" + id + "' references unknown product '" +
                                     definition.product.id + "'");
        if (!definition.producer.empty()) {
            const std::string relationship = definition.producer + "\n" + definition.product.id;
            if (!productionRelationships.insert(relationship).second)
                throw std::runtime_error("Duplicate producer/product recipe for '" +
                                         definition.producer + "' and '" + definition.product.id +
                                         "'");
        }
        for (const auto& [resource, amount] : definition.cost) {
            (void)amount;
            const auto found = resourceTypes_.find(resource);
            if (found == resourceTypes_.end())
                throw std::runtime_error("Recipe '" + id + "' references unknown resource '" +
                                         resource + "'");
            if (!found->second.enabled || found->second.storage != ResourceStorageKind::stockpile)
                throw std::runtime_error("Recipe '" + id + "' cannot reserve resource '" +
                                         resource + "'");
        }
    }
    std::unordered_set<std::string> conversionRelationships;
    for (const auto& [id, definition] : conversions_) {
        if (!buildingIds_.contains(definition.processor.value))
            throw std::runtime_error("Conversion '" + id + "' references unknown processor '" +
                                     definition.processor.value + "'");
        const EntityArchetype& processor = entities_.at(definition.processor.value);
        if (!processor.components.contains("processor"))
            throw std::runtime_error("Conversion '" + id + "' processor lacks processor component");
        const auto input = resourceTypes_.find(definition.input.value);
        const auto output = resourceTypes_.find(definition.output.value);
        if (input == resourceTypes_.end() || input->second.storage != ResourceStorageKind::cargo)
            throw std::runtime_error("Conversion '" + id + "' input must be a cargo resource");
        if (output == resourceTypes_.end() ||
            output->second.storage != ResourceStorageKind::stockpile)
            throw std::runtime_error("Conversion '" + id + "' output must be a stockpile resource");
        const std::string relationship = definition.processor.value + "\n" + definition.input.value;
        if (!conversionRelationships.insert(relationship).second)
            throw std::runtime_error("Duplicate processor/input conversion for '" +
                                     definition.processor.value + "' and '" +
                                     definition.input.value + "'");
    }
    for (const auto& [source, groups] :
         {std::pair{"country", &countries_}, std::pair{"specialization", &specializations_}})
        for (const auto& [group, modifiers] : *groups)
            for (const GameplayModifier& modifier : modifiers) {
                const auto& target = modifier.target;
                if (!target.entity.empty() && !entities_.contains(target.entity))
                    throw std::runtime_error(std::string(source) + " '" + group + "' modifier '" +
                                             modifier.id + "' targets unknown entity '" +
                                             target.entity + "'");
                if (!target.producer.empty() && !buildingIds_.contains(target.producer))
                    throw std::runtime_error(std::string(source) + " '" + group + "' modifier '" +
                                             modifier.id + "' targets unknown producer '" +
                                             target.producer + "'");
                for (const std::string& resource : target.resourceTypes)
                    if (!resourceTypes_.contains(resource))
                        throw std::runtime_error(std::string(source) + " '" + group +
                                                 "' modifier '" + modifier.id +
                                                 "' targets unknown resource '" + resource + "'");
                for (const std::string& tag : target.weaponTags) {
                    const bool known =
                        std::any_of(weapons_.begin(), weapons_.end(), [&](const auto& entry) {
                            return entry.second.tags.contains(tag);
                        });
                    if (!known)
                        throw std::runtime_error(std::string(source) + " '" + group +
                                                 "' modifier '" + modifier.id +
                                                 "' targets unknown weapon tag '" + tag + "'");
                }
                for (const std::string& tag : target.recipeTags) {
                    const bool known =
                        std::any_of(recipes_.begin(), recipes_.end(), [&](const auto& entry) {
                            return entry.second.tags.contains(tag);
                        });
                    if (!known)
                        throw std::runtime_error(std::string(source) + " '" + group +
                                                 "' modifier '" + modifier.id +
                                                 "' targets unknown recipe tag '" + tag + "'");
                }
                for (const std::string& tag : target.powerDeviceTags) {
                    const bool known = std::any_of(
                        powerDevices_.begin(), powerDevices_.end(), [&](const auto& entry) {
                            return entry.second.tags.contains(tag);
                        });
                    if (!known)
                        throw std::runtime_error(
                            std::string(source) + " '" + group + "' modifier '" + modifier.id +
                            "' targets unknown power-device tag '" + tag + "'");
                }
            }
    for (const CountryDefinition& country : countryList_)
        if (!localizationKeys_.contains(country.nameKey))
            throw std::runtime_error("Country '" + country.id +
                                     "' references unknown localization key '" + country.nameKey +
                                     "'");
        else if (!specializations_.contains(country.specializationId))
            throw std::runtime_error("Country '" + country.id +
                                     "' references unknown specialization '" +
                                     country.specializationId + "'");
}

void DefinitionRegistry::loadUpgrades(const std::filesystem::path& path) {
    const auto data = document(path);
    if (!data.HasMember("upgrades") || !data["upgrades"].IsArray())
        throw std::runtime_error("Upgrade definitions require an upgrades array");
    for (const auto& value : data["upgrades"].GetArray()) {
        if (!value.IsObject() || !value.HasMember("id") || !value["id"].IsString() ||
            !value.HasMember("researchRecipe") || !value["researchRecipe"].IsString() ||
            !value.HasMember("maximumLevel") || !value["maximumLevel"].IsUint() ||
            !value.HasMember("nameKey") || !value["nameKey"].IsString() ||
            !value.HasMember("icon") || !value["icon"].IsString() ||
            !value.HasMember("modifiers") || !value["modifiers"].IsArray())
            throw std::runtime_error("Invalid upgrade definition");
        UpgradeDefinition upgrade;
        upgrade.id = value["id"].GetString();
        upgrade.researchRecipe = value["researchRecipe"].GetString();
        upgrade.maximumLevel = value["maximumLevel"].GetUint();
        upgrade.affectsProducer = value.HasMember("affectsProducer") &&
                                  value["affectsProducer"].IsBool() &&
                                  value["affectsProducer"].GetBool();
        if (value.HasMember("satelliteCoverage")) {
            if (!value["satelliteCoverage"].IsString())
                throw std::runtime_error("Invalid satellite coverage");
            const std::string coverage = value["satelliteCoverage"].GetString();
            if (coverage == "lowResolution")
                upgrade.satelliteCoverage = SatelliteCoverage::lowResolution;
            else if (coverage == "highResolution")
                upgrade.satelliteCoverage = SatelliteCoverage::highResolution;
            else
                throw std::runtime_error("Unknown satellite coverage: " + coverage);
            if (upgrade.maximumLevel != 1 || !value["modifiers"].Empty() || upgrade.affectsProducer)
                throw std::runtime_error("Satellite research must be a single player capability");
        }
        upgrade.nameKey = value["nameKey"].GetString();
        if (value.HasMember("descriptionKey")) {
            if (!value["descriptionKey"].IsString())
                throw std::runtime_error("Invalid upgrade descriptionKey");
            upgrade.descriptionKey = value["descriptionKey"].GetString();
        }
        upgrade.icon = value["icon"].GetString();
        if (value.HasMember("exclusiveGroup") && value["exclusiveGroup"].IsString())
            upgrade.exclusiveGroup = value["exclusiveGroup"].GetString();
        upgrade.prerequisites = strings(value, "prerequisites");
        upgrade.allowedResearchers = strings(value, "allowedResearchers");
        for (const auto& item : value["modifiers"].GetArray()) {
            if (!item.IsObject() || !item.HasMember("id") || !item["id"].IsString() ||
                !item.HasMember("stat") || !item["stat"].IsString() ||
                !item.HasMember("operation") || !item["operation"].IsString() ||
                !item.HasMember("value") || !item["value"].IsNumber())
                throw std::runtime_error("Invalid modifier in upgrade '" + upgrade.id + "'");
            GameplayModifier modifier{item["id"].GetString(),
                                      parseStat(item["stat"].GetString()),
                                      {},
                                      parseOperation(item["operation"].GetString()),
                                      item["value"].GetFloat()};
            if (item.HasMember("priority"))
                modifier.priority = item["priority"].GetInt();
            if (item.HasMember("target") && item["target"].IsObject()) {
                const auto& target = item["target"];
                if (target.HasMember("entity") && target["entity"].IsString())
                    modifier.target.entity = target["entity"].GetString();
                modifier.target.tags = strings(target, "tags");
                modifier.target.producerTags = strings(target, "producerTags");
                modifier.target.productTags = strings(target, "productTags");
            }
            upgrade.modifiers.push_back(std::move(modifier));
        }
        if (!upgrades_.emplace(upgrade.id, std::move(upgrade)).second)
            throw std::runtime_error("Duplicate upgrade definition");
    }
}

void DefinitionRegistry::loadRules(const std::filesystem::path& path) {
    const auto data = document(path);
    const auto number = [&](const char* key) { return requiredNumber(data, key, "Match rules"); };
    matchRules_.terrainEdgeMargin = number("terrainEdgeMargin");
    matchRules_.minimumResourceHeight = number("minimumResourceHeight");
    matchRules_.maximumResourceHeight = number("maximumResourceHeight");
    matchRules_.maximumResourceSlope = number("maximumResourceSlope");
    matchRules_.baseExclusionRadius = number("baseExclusionRadius");
    matchRules_.foliageDensityMultiplier = number("foliageDensityMultiplier");
    matchRules_.aggressivePursuitRangeMultiplier = number("aggressivePursuitRangeMultiplier");
    if (!std::isfinite(matchRules_.aggressivePursuitRangeMultiplier) || matchRules_.aggressivePursuitRangeMultiplier < 1 ||
        !data.HasMember("combatAcquisitionIntervalTicks") || !data["combatAcquisitionIntervalTicks"].IsUint() ||
        data["combatAcquisitionIntervalTicks"].GetUint() == 0 || data["combatAcquisitionIntervalTicks"].GetUint() > 30)
        throw std::runtime_error("Invalid combat stance rules");
    matchRules_.combatAcquisitionIntervalTicks = data["combatAcquisitionIntervalTicks"].GetUint();
    if (matchRules_.foliageDensityMultiplier <= 0.0F)
        throw std::runtime_error("Match rules require a positive foliageDensityMultiplier");
    if (!data.HasMember("unitLimit") || !data["unitLimit"].IsUint() ||
        data["unitLimit"].GetUint() == 0)
        throw std::runtime_error("Match rules require a positive unitLimit");
    matchRules_.unitLimit = data["unitLimit"].GetUint();
    if (!data.HasMember("trainingUpgradeProduct") || !data["trainingUpgradeProduct"].IsString())
        throw std::runtime_error("Match rules require trainingUpgradeProduct");
    matchRules_.trainingUpgradeProduct = data["trainingUpgradeProduct"].GetString();
    matchRules_.buildPalette = strings(data, "buildPalette");
    matchRules_.generatedResourceFields = strings(data, "generatedResourceFields");
    if (!data.HasMember("vegetation") || !data["vegetation"].IsArray())
        throw std::runtime_error("Match rules require vegetation array");
    for (const auto& value : data["vegetation"].GetArray()) {
        if (!value.IsObject() || !value.HasMember("archetype") || !value["archetype"].IsString() ||
            !value.HasMember("stream") || !value["stream"].IsString())
            throw std::runtime_error("Match rules contain invalid vegetation definition");
        VegetationGenerationDefinition vegetation;
        vegetation.archetype = value["archetype"].GetString();
        vegetation.stream = value["stream"].GetString();
        if (!value.HasMember("spacingGroup") || !value["spacingGroup"].IsString() ||
            std::string_view{value["spacingGroup"].GetString()}.empty())
            throw std::runtime_error("Vegetation '" + vegetation.archetype +
                                     "' requires spacingGroup");
        vegetation.spacingGroup = value["spacingGroup"].GetString();
        const auto field = [&](const char* name) {
            if (!value.HasMember(name) || !value[name].IsNumber())
                throw std::runtime_error("Vegetation '" + vegetation.archetype +
                                         "' requires numeric " + name);
            return value[name].GetFloat();
        };
        const auto count = [&](const char* name) {
            if (!value.HasMember(name) || !value[name].IsUint())
                throw std::runtime_error("Vegetation '" + vegetation.archetype +
                                         "' requires unsigned " + name);
            return value[name].GetUint();
        };
        const auto optionalField = [&](const char* name, float fallback) {
            if (!value.HasMember(name))
                return fallback;
            if (!value[name].IsNumber())
                throw std::runtime_error("Vegetation '" + vegetation.archetype +
                                         "' requires numeric " + name);
            return value[name].GetFloat();
        };
        vegetation.coverage = field("coverage");
        vegetation.densityScale = field("densityScale");
        vegetation.clustersPerChunk = field("clustersPerChunk");
        vegetation.minimumInstancesPerCluster = count("minimumInstancesPerCluster");
        vegetation.maximumInstancesPerCluster = count("maximumInstancesPerCluster");
        vegetation.minimumClusterRadius = field("minimumClusterRadius");
        vegetation.maximumClusterRadius = field("maximumClusterRadius");
        vegetation.minimumMoisture = optionalField("minimumMoisture", 0.0F);
        vegetation.maximumMoisture = optionalField("maximumMoisture", 1.0F);
        vegetation.minimumHeight = optionalField("minimumHeight", 0.0F);
        vegetation.maximumHeight = optionalField("maximumHeight", 1.0F);
        vegetation.maximumSlopeDegrees = field("maximumSlopeDegrees");
        vegetation.minimumSpacing = field("minimumSpacing");
        vegetation.minimumScale = field("minimumScale");
        vegetation.maximumScale = field("maximumScale");
        if (!value.HasMember("allowedBiomes") || !value["allowedBiomes"].IsArray() ||
            !value.HasMember("allowedSurfaces") || !value["allowedSurfaces"].IsArray())
            throw std::runtime_error("Vegetation '" + vegetation.archetype +
                                     "' requires biome and surface rules");
        for (const auto& biome : value["allowedBiomes"].GetArray()) {
            if (!biome.IsString())
                throw std::runtime_error("Vegetation biome IDs must be strings");
            vegetation.allowedBiomes.emplace_back(biome.GetString());
        }
        for (const auto& surface : value["allowedSurfaces"].GetArray()) {
            if (!surface.IsString())
                throw std::runtime_error("Vegetation surface IDs must be strings");
            vegetation.allowedSurfaces.emplace_back(surface.GetString());
        }
        const auto parseTerrainTags = [&](const char* name, TerrainTagMask& mask) {
            if (!value.HasMember(name))
                return;
            if (!value[name].IsArray())
                throw std::runtime_error("Vegetation '" + vegetation.archetype +
                                         "' requires an array for " + name);
            for (const auto& tag : value[name].GetArray()) {
                if (!tag.IsString())
                    throw std::runtime_error("Vegetation terrain tags must be strings");
                const TerrainTagMask bit = terrainTagFromName(tag.GetString());
                if (bit == 0)
                    throw std::runtime_error("Vegetation '" + vegetation.archetype +
                                             "' references unknown terrain tag '" +
                                             tag.GetString() + "'");
                mask |= bit;
            }
        };
        parseTerrainTags("requiredTerrainTags", vegetation.requiredTerrainTags);
        parseTerrainTags("forbiddenTerrainTags", vegetation.forbiddenTerrainTags);
        if (vegetation.allowedBiomes.empty() || vegetation.allowedSurfaces.empty() ||
            vegetation.coverage <= 0.0F || vegetation.coverage > 1.0F ||
            vegetation.densityScale <= 0.0F || vegetation.clustersPerChunk < 0.0F ||
            vegetation.minimumInstancesPerCluster == 0 ||
            vegetation.maximumInstancesPerCluster < vegetation.minimumInstancesPerCluster ||
            vegetation.minimumClusterRadius < 0.0F ||
            vegetation.maximumClusterRadius < vegetation.minimumClusterRadius ||
            vegetation.minimumMoisture < 0.0F || vegetation.maximumMoisture > 1.0F ||
            vegetation.maximumMoisture < vegetation.minimumMoisture ||
            vegetation.minimumHeight < 0.0F || vegetation.maximumHeight > 1.0F ||
            vegetation.maximumHeight < vegetation.minimumHeight ||
            vegetation.maximumSlopeDegrees < 0.0F || vegetation.maximumSlopeDegrees > 90.0F ||
            vegetation.minimumSpacing < 0.0F || vegetation.minimumScale <= 0.0F ||
            vegetation.maximumScale < vegetation.minimumScale)
            throw std::runtime_error("Vegetation '" + vegetation.archetype +
                                     "' has invalid ranges");
        matchRules_.vegetation.push_back(std::move(vegetation));
    }
    if (!data.HasMember("startingPlacement") || !data["startingPlacement"].IsObject())
        throw std::runtime_error("Match rules require startingPlacement object");
    const auto& placement = data["startingPlacement"];
    if (!placement.HasMember("minimumOpponentSeparationNormalized") ||
        !placement["minimumOpponentSeparationNormalized"].IsNumber() ||
        placement["minimumOpponentSeparationNormalized"].GetFloat() <= 0.0F ||
        placement["minimumOpponentSeparationNormalized"].GetFloat() > 1.0F)
        throw std::runtime_error("Match rules have invalid startingPlacement");
    matchRules_.minimumOpponentSeparationNormalized =
        placement["minimumOpponentSeparationNormalized"].GetFloat();
    if (!data.HasMember("startingResources") || !data["startingResources"].IsObject())
        throw std::runtime_error("Match rules require startingResources object");
    for (auto item = data["startingResources"].MemberBegin();
         item != data["startingResources"].MemberEnd();
         ++item) {
        if (!item->value.IsNumber() || item->value.GetFloat() < 0.0F)
            throw std::runtime_error("Starting resources must be non-negative numbers");
        matchRules_.startingResources.emplace(item->name.GetString(), item->value.GetFloat());
    }
    const auto loadStart = [&](const char* key, std::vector<StartingEntityDefinition>& output) {
        if (!data.HasMember(key) || !data[key].IsArray())
            throw std::runtime_error("Match rules require array '" + std::string(key) + "'");
        for (const auto& value : data[key].GetArray()) {
            if (!value.IsObject() || !value.HasMember("archetype") ||
                !value["archetype"].IsString() || !value.HasMember("nameKey") ||
                !value["nameKey"].IsString() || !value.HasMember("position") ||
                !value["position"].IsArray() || value["position"].Size() != 3)
                throw std::runtime_error("Invalid starting entity in '" + std::string(key) + "'");
            StartingEntityDefinition start;
            start.archetype = value["archetype"].GetString();
            start.nameKey = value["nameKey"].GetString();
            start.position = {value["position"][0].GetFloat(),
                              value["position"][1].GetFloat(),
                              value["position"][2].GetFloat()};
            if (value.HasMember("gatheringEnabled")) {
                if (!value["gatheringEnabled"].IsBool())
                    throw std::runtime_error("Starting entity gatheringEnabled must be a boolean");
                start.gatheringEnabled = value["gatheringEnabled"].GetBool();
            }
            output.push_back(std::move(start));
        }
    };
    loadStart("playerOneStart", matchRules_.playerOne);
    loadStart("playerTwoStart", matchRules_.playerTwo);
}

DefinitionRegistry::DefinitionRegistry(const std::filesystem::path& unitPath,
                                       const std::filesystem::path& buildingPath,
                                       const std::filesystem::path& resourceNodePath,
                                       const std::filesystem::path& resourcePath,
                                       const std::filesystem::path& weaponPath,
                                       const std::filesystem::path& powerDevicePath,
                                       const std::filesystem::path& recipePath,
                                       const std::filesystem::path& countryPath,
                                       const std::filesystem::path& specializationPath,
                                       const std::filesystem::path& presentationPath,
                                       const std::filesystem::path& localizationPath,
                                       const std::filesystem::path& textureRoot,
                                       const std::filesystem::path& rulesPath,
                                       const std::filesystem::path& upgradePath,
                                       const std::filesystem::path& conversionPath,
                                       const std::filesystem::path& decorationPath,
                                       const std::filesystem::path& resourceFieldPath)
    : textureRoot_(textureRoot) {
    loadReferenceKeys(presentationPath, localizationPath);
    loadArchetypes(unitPath, "units", EntityKind::unit);
    loadArchetypes(buildingPath, "buildings", EntityKind::building);
    loadArchetypes(resourceNodePath, "resourceNodes", EntityKind::resource);
    loadResourceFields(resourceFieldPath);
    loadArchetypes(decorationPath, "decorations", EntityKind::decoration);
    loadResources(resourcePath);
    loadWeapons(weaponPath);
    loadPowerDevices(powerDevicePath);
    loadRecipes(recipePath);
    loadConversions(conversionPath);
    loadRules(rulesPath);
    loadUpgrades(upgradePath);
    const auto loadModifiers =
        [this](const std::filesystem::path& path,
               const char* collection,
               std::unordered_map<std::string, std::vector<GameplayModifier>>& output) {
            auto data = document(path);
            if (!data.HasMember(collection) || !data[collection].IsArray())
                throw std::runtime_error("Missing modifier collection: " + std::string(collection));
            for (const auto& entry : data[collection].GetArray()) {
                if (!entry.IsObject() || !entry.HasMember("id") || !entry["id"].IsString())
                    continue;
                const std::string definitionId = entry["id"].GetString();
                if (output.contains(definitionId))
                    throw std::runtime_error("Duplicate " + std::string(collection) +
                                             " definition id '" + definitionId + "'");
                auto& list = output[definitionId];
                if (std::string_view(collection) == "countries") {
                    if (!entry.HasMember("nameKey") || !entry["nameKey"].IsString())
                        throw std::runtime_error("Country requires nameKey");
                    CountryDefinition country;
                    country.id = entry["id"].GetString();
                    country.nameKey = entry["nameKey"].GetString();
                    if (entry.HasMember("specialization") && entry["specialization"].IsString())
                        country.specializationId = entry["specialization"].GetString();
                    countryList_.push_back(std::move(country));
                }
                if (!entry.HasMember("modifiers") || !entry["modifiers"].IsArray())
                    continue;
                for (const auto& value : entry["modifiers"].GetArray()) {
                    if (!value.IsObject() || !value.HasMember("id") || !value["id"].IsString() ||
                        !value.HasMember("stat") || !value["stat"].IsString() ||
                        !value.HasMember("operation") || !value["operation"].IsString() ||
                        !value.HasMember("value") || !value["value"].IsNumber())
                        throw std::runtime_error("Invalid gameplay modifier");
                    GameplayModifier modifier{value["id"].GetString(),
                                              parseStat(value["stat"].GetString()),
                                              {},
                                              parseOperation(value["operation"].GetString()),
                                              value["value"].GetFloat()};
                    if (!modifierIds_.insert(modifier.id).second)
                        throw std::runtime_error("Duplicate gameplay modifier id '" + modifier.id +
                                                 "'");
                    if (value.HasMember("priority")) {
                        if (!value["priority"].IsInt())
                            throw std::runtime_error(
                                "Gameplay modifier priority must be an integer");
                        modifier.priority = value["priority"].GetInt();
                    }
                    if (value.HasMember("target") && value["target"].IsObject()) {
                        const auto& target = value["target"];
                        if (target.HasMember("entity") && target["entity"].IsString())
                            modifier.target.entity = target["entity"].GetString();
                        if (target.HasMember("producer") && target["producer"].IsString())
                            modifier.target.producer = target["producer"].GetString();
                        modifier.target.tags = strings(target, "tags");
                        modifier.target.producerTags = strings(target, "producerTags");
                        modifier.target.productTags = strings(target, "productTags");
                        modifier.target.weaponTags = strings(target, "weaponTags");
                        modifier.target.recipeTags = strings(target, "recipeTags");
                        modifier.target.resourceTypes = strings(target, "resourceTypes");
                        modifier.target.powerDeviceTags = strings(target, "powerDeviceTags");
                    }
                    list.push_back(std::move(modifier));
                }
                std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) {
                    return a.priority != b.priority ? a.priority < b.priority : a.id < b.id;
                });
            }
        };
    loadModifiers(countryPath, "countries", countries_);
    loadModifiers(specializationPath, "specializations", specializations_);
    if (countryList_.empty())
        throw std::runtime_error("Country catalogue contains no countries: " +
                                 countryPath.string());
    validateReferences();
}
bool DefinitionRegistry::matches(const GameplayModifier& modifier,
                                 const EntityArchetype& subject,
                                 const EntityArchetype* producer,
                                 const WeaponDefinition* weaponDefinition,
                                 const RecipeDefinition* recipeDefinition,
                                 const ResourceDefinition* resourceDefinition,
                                 const PowerDeviceDefinition* powerDefinition) const {
    if (!modifier.target.entity.empty() && modifier.target.entity != subject.id)
        return false;
    for (const auto& tag : modifier.target.tags)
        if (!subject.tags.contains(tag))
            return false;
    if (!modifier.target.productTags.empty())
        for (const auto& tag : modifier.target.productTags)
            if (!subject.tags.contains(tag))
                return false;
    if (!modifier.target.producer.empty() &&
        (!producer || producer->id != modifier.target.producer))
        return false;
    for (const auto& tag : modifier.target.producerTags)
        if (!producer || !producer->tags.contains(tag))
            return false;
    for (const auto& tag : modifier.target.weaponTags)
        if (!weaponDefinition || !weaponDefinition->tags.contains(tag))
            return false;
    for (const auto& tag : modifier.target.recipeTags)
        if (!recipeDefinition || !recipeDefinition->tags.contains(tag))
            return false;
    for (const auto& type : modifier.target.resourceTypes)
        if (!resourceDefinition || resourceDefinition->id != type)
            return false;
    for (const auto& tag : modifier.target.powerDeviceTags)
        if (!powerDefinition || !powerDefinition->tags.contains(tag))
            return false;
    return true;
}
float DefinitionRegistry::resolve(GameplayStat stat,
                                  const std::string& country,
                                  const std::string& specialization,
                                  const std::string& entity,
                                  const std::string& producer,
                                  const RuntimeModifierLayers& layers,
                                  ResourceId resourceContext) const {
    const auto subjectIt = entities_.find(entity);
    if (subjectIt == entities_.end())
        return 0.0F;
    const auto base = subjectIt->second.stats.find(stat);
    float result = base == subjectIt->second.stats.end() ? 0.0F : base->second;
    if (base == subjectIt->second.stats.end() && !subjectIt->second.weapons.empty()) {
        if (const WeaponDefinition* definition = weapon(subjectIt->second.weapons.front())) {
            if (stat == GameplayStat::attackDamage)
                result = definition->damage;
            else if (stat == GameplayStat::attackRange)
                result = definition->range;
            else if (stat == GameplayStat::attackCooldown)
                result = static_cast<float>(definition->cooldownTicks) / 30.0F;
        }
    }
    const EntityArchetype* producerType = nullptr;
    if (!producer.empty()) {
        const auto found = entities_.find(producer);
        if (found != entities_.end())
            producerType = &found->second;
    }
    const WeaponDefinition* weaponDefinition =
        subjectIt->second.weapons.empty() ? nullptr : weapon(subjectIt->second.weapons.front());
    const PowerDeviceDefinition* powerDefinition =
        subjectIt->second.powerDevice ? powerDevice(*subjectIt->second.powerDevice) : nullptr;
    const ResourceDefinition* resourceDefinition =
        resourceContext.empty() ? nullptr : resourceType(resourceContext);
    const auto applySource = [&](const auto& source, const std::string& id) {
        if (const auto found = source.find(id); found != source.end())
            for (const auto& modifier : found->second)
                if (modifier.stat == stat && matches(modifier,
                                                     subjectIt->second,
                                                     producerType,
                                                     weaponDefinition,
                                                     nullptr,
                                                     resourceDefinition,
                                                     powerDefinition))
                    applyModifier(result, modifier);
    };
    // Modifier layers are intentionally applied independently and in authoritative order.
    // Upgrade, temporary-effect, and power-state layers plug in after these two catalogues.
    applySource(countries_, country);
    applySource(specializations_, specialization);
    const auto applyRuntimeLayer = [&](const std::vector<GameplayModifier>& source) {
        std::vector<const GameplayModifier*> ordered;
        ordered.reserve(source.size());
        for (const GameplayModifier& modifier : source)
            ordered.push_back(&modifier);
        std::sort(ordered.begin(), ordered.end(), [](const auto* left, const auto* right) {
            return left->priority != right->priority ? left->priority < right->priority
                                                     : left->id < right->id;
        });
        for (const GameplayModifier* modifier : ordered)
            if (modifier->stat == stat && matches(*modifier,
                                                  subjectIt->second,
                                                  producerType,
                                                  weaponDefinition,
                                                  nullptr,
                                                  resourceDefinition,
                                                  powerDefinition))
                applyModifier(result, *modifier);
    };
    applyRuntimeLayer(layers.permanentUpgrades);
    applyRuntimeLayer(layers.producingBuildingUpgrades);
    applyRuntimeLayer(layers.temporaryEffects);
    applyRuntimeLayer(layers.powerState);
    return result;
}
float DefinitionRegistry::productionDuration(const std::string& country,
                                             const std::string& specialization,
                                             const std::string& producer,
                                             const std::string& product,
                                             float producerMultiplier,
                                             const RuntimeModifierLayers& layers) const {
    const RecipeDefinition* production = productionRecipe(producer, product);
    if (!production)
        return 0.0F;
    const EntityArchetype* productType = archetype(product);
    const EntityArchetype* producerType = archetype(producer);
    float time = static_cast<float>(production->durationTicks) / 30.0F;
    const auto applySource = [&](const auto& source, const std::string& id) {
        if (const auto found = source.find(id); found != source.end())
            for (const auto& modifier : found->second)
                if (modifier.stat == GameplayStat::trainingTime && productType &&
                    matches(modifier, *productType, producerType, nullptr, production))
                    applyModifier(time, modifier);
    };
    applySource(countries_, country);
    applySource(specializations_, specialization);
    const auto applyRuntimeLayer = [&](const std::vector<GameplayModifier>& source) {
        std::vector<const GameplayModifier*> ordered;
        ordered.reserve(source.size());
        for (const GameplayModifier& modifier : source)
            ordered.push_back(&modifier);
        std::sort(ordered.begin(), ordered.end(), [](const auto* left, const auto* right) {
            return left->priority != right->priority ? left->priority < right->priority
                                                     : left->id < right->id;
        });
        for (const GameplayModifier* modifier : ordered)
            if (modifier->stat == GameplayStat::trainingTime && productType &&
                matches(*modifier, *productType, producerType, nullptr, production))
                applyModifier(time, *modifier);
    };
    applyRuntimeLayer(layers.permanentUpgrades);
    applyRuntimeLayer(layers.producingBuildingUpgrades);
    applyRuntimeLayer(layers.temporaryEffects);
    applyRuntimeLayer(layers.powerState);
    const float speed =
        resolve(GameplayStat::productionSpeed, country, specialization, producer, producer) *
        producerMultiplier;
    return speed > 0.0F ? time / speed : time;
}
bool DefinitionRegistry::canTrain(const std::string& producer, const std::string& product) const {
    const RecipeDefinition* definition = productionRecipe(producer, product);
    return definition && definition->product.kind == RecipeProductKind::unit;
}
const EntityArchetype* DefinitionRegistry::archetype(const std::string& entity) const {
    const auto found = entities_.find(entity);
    return found == entities_.end() ? nullptr : &found->second;
}
const UpgradeDefinition* DefinitionRegistry::upgrade(const std::string& id) const {
    const auto found = upgrades_.find(id);
    return found == upgrades_.end() ? nullptr : &found->second;
}
const UnitDefinition* DefinitionRegistry::unit(UnitArchetypeId id) const {
    return unitIds_.contains(id.value) ? archetype(id.value) : nullptr;
}

const BuildingDefinition* DefinitionRegistry::building(BuildingArchetypeId id) const {
    return buildingIds_.contains(id.value) ? archetype(id.value) : nullptr;
}

const ResourceNodeDefinition* DefinitionRegistry::resource(ResourceArchetypeId id) const {
    return resourceIds_.contains(id.value) ? archetype(id.value) : nullptr;
}

const ResourceFieldDefinition* DefinitionRegistry::resourceField(ResourceFieldId id) const {
    const auto found = resourceFields_.find(id.value);
    return found == resourceFields_.end() ? nullptr : &found->second;
}

const ResourceFieldDefinition*
DefinitionRegistry::resourceFieldForNode(ResourceArchetypeId id) const {
    for (const auto& [fieldId, field] : resourceFields_)
        if (std::find(field.terrainV2HarvestNodes.begin(), field.terrainV2HarvestNodes.end(), id) !=
                field.terrainV2HarvestNodes.end() ||
            std::any_of(field.variants.begin(), field.variants.end(), [&](const auto& variant) {
                return variant.node == id ||
                       (!variant.terrainV2Node.value.empty() && variant.terrainV2Node == id);
            }))
            return &field;
    return nullptr;
}

float ResourceFieldDefinition::maximumRadiusForNode(ResourceArchetypeId nodeId) const {
    if (std::find(terrainV2HarvestNodes.begin(), terrainV2HarvestNodes.end(), nodeId) !=
        terrainV2HarvestNodes.end())
        return terrainV2MaximumRadius;
    for (const auto& variant : variants)
        if (!variant.terrainV2Node.value.empty() && variant.terrainV2Node == nodeId)
            return terrainV2MaximumRadius;
    return generation.maximumFieldRadius;
}

const ResourceDefinition* DefinitionRegistry::resourceType(ResourceId id) const {
    const auto found = resourceTypes_.find(id.value);
    return found == resourceTypes_.end() ? nullptr : &found->second;
}

const WeaponDefinition* DefinitionRegistry::weapon(WeaponId id) const {
    const auto found = weapons_.find(id.value);
    return found == weapons_.end() ? nullptr : &found->second;
}

const PowerDeviceDefinition* DefinitionRegistry::powerDevice(PowerDeviceId id) const {
    const auto found = powerDevices_.find(id.value);
    return found == powerDevices_.end() ? nullptr : &found->second;
}

const RecipeDefinition* DefinitionRegistry::recipe(RecipeId id) const {
    const auto found = recipes_.find(id.value);
    return found == recipes_.end() ? nullptr : &found->second;
}

const ResourceConversionDefinition* DefinitionRegistry::conversion(ConversionId id) const {
    const auto found = conversions_.find(id.value);
    return found == conversions_.end() ? nullptr : &found->second;
}

const ResourceConversionDefinition* DefinitionRegistry::conversionFor(BuildingArchetypeId processor,
                                                                      ResourceId input) const {
    const ResourceConversionDefinition* result = nullptr;
    for (const auto& [id, definition] : conversions_) {
        (void)id;
        if (definition.processor == processor && definition.input == input) {
            if (result)
                throw std::runtime_error("Ambiguous resource conversion for processor/input");
            result = &definition;
        }
    }
    return result;
}

bool DefinitionRegistry::acceptsResource(BuildingArchetypeId processor, ResourceId input) const {
    return conversionFor(processor, input) != nullptr;
}

std::vector<const ResourceConversionDefinition*>
DefinitionRegistry::conversionsForProcessor(BuildingArchetypeId processor) const {
    std::vector<const ResourceConversionDefinition*> result;
    for (const auto& [id, conversion] : conversions_)
        if (conversion.processor == processor)
            result.push_back(&conversion);
    std::sort(result.begin(), result.end(), [](const auto* left, const auto* right) {
        if (left->priority != right->priority)
            return left->priority < right->priority;
        return left->id < right->id;
    });
    return result;
}

const RecipeDefinition* DefinitionRegistry::productionRecipe(const std::string& producer,
                                                             const std::string& product) const {
    const RecipeDefinition* result = nullptr;
    for (const auto& [id, definition] : recipes_) {
        (void)id;
        if (definition.producer != producer || definition.product.id != product)
            continue;
        if (result != nullptr)
            throw std::runtime_error("Multiple recipes produce '" + product + "' in '" + producer +
                                     "'");
        result = &definition;
    }
    return result;
}

std::vector<const RecipeDefinition*>
DefinitionRegistry::recipesForProducer(const std::string& producer) const {
    std::vector<const RecipeDefinition*> result;
    for (const auto& [id, recipe] : recipes_)
        if (recipe.producer == producer && (recipe.product.kind == RecipeProductKind::unit ||
                                            recipe.product.kind == RecipeProductKind::resource))
            result.push_back(&recipe);
    std::sort(
        result.begin(), result.end(), [](const auto* a, const auto* b) { return a->id < b->id; });
    return result;
}

std::vector<const UpgradeDefinition*>
DefinitionRegistry::upgradesForResearcher(const std::string& researcher) const {
    std::vector<const UpgradeDefinition*> result;
    for (const auto& [id, upgrade] : upgrades_)
        if (std::find(upgrade.allowedResearchers.begin(),
                      upgrade.allowedResearchers.end(),
                      researcher) != upgrade.allowedResearchers.end())
            result.push_back(&upgrade);
    std::sort(result.begin(), result.end(), [](const auto* a, const auto* b) {
        if (a->satelliteCoverage != b->satelliteCoverage)
            return a->satelliteCoverage < b->satelliteCoverage;
        return a->id < b->id;
    });
    return result;
}

float DefinitionRegistry::collisionRadius(const std::string& entity) const {
    const EntityArchetype* definition = archetype(entity);
    if (!definition)
        throw std::runtime_error("Unknown entity definition for collision: " + entity);
    return definition->collisionRadius;
}

bool DefinitionRegistry::permitsDirectControl(const Entity& entity) const {
    const auto* type = archetype(entity.archetype);
    return entity.kind == EntityKind::unit && entity.unitControl && type &&
           !type->tags.contains("drone");
}

bool DefinitionRegistry::producesUnits(const Entity& entity) const {
    if (entity.kind != EntityKind::building || !entity.production)
        return false;
    const auto recipes = recipesForProducer(entity.archetype.value);
    return std::any_of(recipes.begin(), recipes.end(), [](const auto* recipe) {
        return recipe->product.kind == RecipeProductKind::unit;
    });
}

void DefinitionRegistry::initializeEntity(Entity& entity) const {
    const auto found = entities_.find(entity.archetype.value);
    if (found == entities_.end())
        return;
    const EntityArchetype& type = found->second;
    entity.archetype = EntityArchetypeId{type.id};
    entity.presentation = PresentationId{type.presentation};
    entity.kind = type.kind;
    const auto has = [&](const char* name) { return type.components.contains(name); };
    const auto value = [&](GameplayStat stat, float fallback) {
        const auto item = type.stats.find(stat);
        return item == type.stats.end() ? fallback : item->second;
    };
    if (has("health")) {
        entity.health.emplace();
        entity.health.maximum = value(GameplayStat::health, entity.health.maximum);
        entity.health.current = entity.health.maximum;
    }
    if (has("vision")) {
        entity.vision.emplace();
        entity.vision.sightRange = value(GameplayStat::sightRange, entity.vision.sightRange);
        entity.vision.heightBonus = type.visionHeightBonus;
    }
    if (has("unit")) {
        entity.unitControl.emplace();
        entity.unitControl.movementSpeed =
            value(GameplayStat::movementSpeed, entity.unitControl.movementSpeed);
    }
    if (has("gatherer")) {
        entity.gatherer.emplace();
        entity.gatherer.gatherPerSecond =
            value(GameplayStat::gatherRate, entity.gatherer.gatherPerSecond);
        entity.gatherer.carryCapacity =
            value(GameplayStat::carryCapacity, entity.gatherer.carryCapacity);
    }
    if (type.movement.type == "flying") {
        entity.flight.emplace();
        entity.flight.altitude =
            std::max(entity.transform.position.y, entity.flight.minimumAltitude);
        entity.transform.position.y = entity.flight.altitude;
    }
    if (type.battery) {
        entity.battery.emplace();
        entity.battery.capacity = type.battery->capacity;
        entity.battery.charge = type.battery->capacity;
        entity.battery.movementDrainPerSecond = type.battery->movementDrainPerSecond;
        entity.battery.reserveThreshold = type.battery->reserveThreshold;
    }
    if (has("combat")) {
        entity.combat.emplace();
        entity.combat.damage = resolve(GameplayStat::attackDamage, {}, {}, type.id);
        entity.combat.range = resolve(GameplayStat::attackRange, {}, {}, type.id);
        entity.combat.cooldownSeconds = resolve(GameplayStat::attackCooldown, {}, {}, type.id);
    }
    if (has("resource")) {
        entity.resource.emplace();
        entity.resource.type = type.resourceType;
        entity.resource.remaining = type.rawProductionPerTick > 0.0F ? 0.0F : type.resourceCapacity;
    }
    if (has("processor"))
        entity.processor.emplace();
    if (type.powerDevice) {
        if (const PowerDeviceDefinition* device = powerDevice(*type.powerDevice)) {
            entity.power.emplace();
            entity.power.generation = device->production;
            entity.power.demand = device->consumption;
            entity.power.priority = device->priority;
            entity.power.storageCapacity = device->storage;
            entity.power.connectionRange = device->connectionRange;
            entity.power.transferLimit = device->transferLimit;
            entity.power.maximumConnections = device->maximumConnections;
            entity.power.state = device->consumption <= 0.0F ? PowerOperationalState::powered
                                                             : PowerOperationalState::offline;
        }
    }
    if (has("production")) {
        entity.production.emplace();
    }
    if (has("buildingUpgrades")) {
        entity.buildingUpgrades.emplace();
    }
    if (has("upgrades"))
        entity.upgrades.emplace();
}
} // namespace strategy
