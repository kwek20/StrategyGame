#include "persistence/SaveGame.hpp"

#include "gameplay/GameplayCatalogue.hpp"
#include "players/PlayerRegistry.hpp"
#include "world/World.hpp"

#include <cmath>
#include <fstream>
#include <glm/trigonometric.hpp>
#include <rapidjson/document.h>
#include <rapidjson/istreamwrapper.h>
#include <rapidjson/ostreamwrapper.h>
#include <rapidjson/prettywriter.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace strategy {
namespace {

template <class Writer> void writeVector(Writer& writer, const char* name, const glm::vec3& value) {
    writer.Key(name);
    writer.StartArray();
    writer.Double(value.x);
    writer.Double(value.y);
    writer.Double(value.z);
    writer.EndArray();
}

glm::vec3 readVector(const rapidjson::Value& object, const char* name) {
    if (!object.HasMember(name) || !object[name].IsArray() || object[name].Size() != 3 ||
        !object[name][0].IsNumber() || !object[name][1].IsNumber() || !object[name][2].IsNumber()) {
        throw std::runtime_error(std::string("Invalid entity vector: ") + name);
    }
    return {object[name][0].GetFloat(), object[name][1].GetFloat(), object[name][2].GetFloat()};
}

template <class Writer> void writeTacticalOrder(Writer& writer, const TacticalOrder& order) {
    writer.StartObject();
    writer.Key("kind"); writer.Uint(static_cast<unsigned>(order.kind));
    writeVector(writer, "destination", order.destination);
    writer.Key("target"); writer.Uint64(order.target);
    writer.Key("facingDegrees");
    if (order.facingDegrees) writer.Double(*order.facingDegrees); else writer.Null();
    writer.EndObject();
}
TacticalOrder readTacticalOrder(const rapidjson::Value& value) {
    if (!value.IsObject() || !value.HasMember("kind") || !value["kind"].IsUint() ||
        value["kind"].GetUint() > static_cast<unsigned>(TacticalOrderKind::hold) ||
        !value.HasMember("target") || !value["target"].IsUint64())
        throw std::runtime_error("Invalid tactical order");
    const auto destination = readVector(value, "destination");
    if (!std::isfinite(destination.x) || !std::isfinite(destination.y) || !std::isfinite(destination.z))
        throw std::runtime_error("Invalid tactical order position");
    const auto kind = static_cast<TacticalOrderKind>(value["kind"].GetUint());
    if (kind == TacticalOrderKind::attack && value["target"].GetUint64() == 0)
        throw std::runtime_error("Invalid tactical attack target");
    if (!value.HasMember("facingDegrees")) throw std::runtime_error("Missing tactical facing");
    std::optional<float> facing;
    if (!value["facingDegrees"].IsNull()) {
        if (!value["facingDegrees"].IsNumber() || !std::isfinite(value["facingDegrees"].GetFloat()) ||
            std::abs(value["facingDegrees"].GetFloat())>360) throw std::runtime_error("Invalid tactical facing");
        facing=value["facingDegrees"].GetFloat();
    }
    return {kind, destination, value["target"].GetUint64(),facing};
}

const char* powerPriorityName(PowerPriority priority) {
    switch (priority) {
    case PowerPriority::low: return "low";
    case PowerPriority::medium: return "medium";
    case PowerPriority::high: return "high";
    }
    return "medium";
}

PowerPriority readPowerPriority(const rapidjson::Value& value) {
    if (!value.IsString()) throw std::runtime_error("Invalid saved power priority");
    const std::string priority = value.GetString();
    if (priority == "low") return PowerPriority::low;
    if (priority == "medium") return PowerPriority::medium;
    if (priority == "high") return PowerPriority::high;
    throw std::runtime_error("Invalid saved power priority");
}

} // namespace

void SaveGame::write(const std::filesystem::path& path,
                     std::uint32_t terrainSeed,
                     const World& world,
                     const PlayerRegistry* players,
                     std::uint32_t mapChunksPerSide,
                     std::string terrainLayout,
                     TerrainMode terrainMode,
                     std::uint32_t terrainRepairLevel) {
    if (terrainRepairLevel > 2 || (terrainMode == TerrainMode::v1 && terrainRepairLevel != 0))
        throw std::runtime_error("Invalid terrain repair metadata");
    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::trunc);
    if (!stream) {
        throw std::runtime_error("Could not write save file: " + path.string());
    }
    rapidjson::OStreamWrapper output{stream};
    rapidjson::PrettyWriter<rapidjson::OStreamWrapper> writer{output};
    writer.StartObject();
    writer.Key("formatVersion");
    writer.Uint(formatVersion);
    writer.Key("terrainSeed");
    writer.Uint(terrainSeed);
    writer.Key("mapChunksPerSide");
    writer.Uint(mapChunksPerSide);
    writer.Key("terrainLayout");
    writer.String(terrainLayout.c_str());
    writer.Key("terrainGeneration");
    writer.String(terrainModeName(terrainMode).data());
    if (terrainMode == TerrainMode::v2) {
        writer.Key("terrainV2Revision");
        writer.Uint(TerrainV2Generator::revision);
        writer.Key("terrainRepairLevel");
        writer.Uint(terrainRepairLevel);
    }
    writer.Key("foundations");
    writer.StartArray();
    for (const TerrainFoundation& foundation : world.foundations()) {
        writer.StartObject();
        writeVector(writer, "center", foundation.center);
        writer.Key("innerRadius");
        writer.Double(foundation.innerRadius);
        writer.Key("outerRadius");
        writer.Double(foundation.outerRadius);
        writer.Key("sourceEntity");
        writer.Uint64(foundation.sourceEntity);
        writer.Key("shape");
        writer.String(foundation.shape == FootprintShape::rectangle ? "rectangle" : "circle");
        writeVector(writer, "halfExtents", {foundation.halfExtents.x, 0, foundation.halfExtents.y});
        writeVector(writer, "gradient", {foundation.gradient.x, 0, foundation.gradient.y});
        writer.Key("rotationDegrees");
        writer.Double(foundation.rotationDegrees);
        writer.Key("edgeFalloff");
        writer.Double(foundation.edgeFalloff);
        writer.Key("influence");
        writer.Double(foundation.influence);
        writer.Key("sourceSlopeDegrees");
        writer.Double(foundation.sourceSlopeDegrees);
        writer.Key("requiresSlab");
        writer.Bool(foundation.requiresSlab);
        writer.Key("levelsTerrain");
        writer.Bool(foundation.levelsTerrain);
        writer.Key("levelingBlendWidth");
        writer.Double(foundation.levelingBlendWidth);
        writer.Key("levelingMaximumCut");
        writer.Double(foundation.levelingMaximumCut);
        writer.Key("levelingMaximumFill");
        writer.Double(foundation.levelingMaximumFill);
        writer.EndObject();
    }
    writer.EndArray();
    writer.Key("players");
    writer.StartArray();
    if (players)
        for (const Player& player : players->players()) {
            writer.StartObject();
            writer.Key("id");
            writer.Uint64(player.id);
            writer.Key("country");
            writer.String(player.countryId.c_str());
            writer.Key("specialization");
            writer.String(player.specializationId.c_str());
            writer.Key("resources");
            writer.StartObject();
            for (const auto& [id, amount] : player.resources) {
                writer.Key(id.c_str());
                writer.Double(amount);
            }
            writer.EndObject();
            writer.Key("researchedUpgrades");
            writer.StartObject();
            for (const auto& [id, level] : player.researchedUpgrades) {
                writer.Key(id.c_str());
                writer.Uint(level);
            }
            writer.EndObject();
            writer.Key("visibility");
            writer.StartObject();
            writer.Key("cellSize"); writer.Double(player.visibility.cellSize());
            writer.Key("chunks"); writer.StartArray();
            for (const auto& [key, cells] : player.visibility.chunks()) {
                writer.StartObject();
                writer.Key("x"); writer.Int(key.first);
                writer.Key("z"); writer.Int(key.second);
                std::string explored;
                explored.reserve(VisibilityGrid::chunkCells);
                for (auto cell : cells) explored.push_back(cell & VisibilityGrid::explored ? '1' : '0');
                writer.Key("explored"); writer.String(explored.c_str());
                writer.EndObject();
            }
            writer.EndArray(); writer.EndObject();
            writer.Key("intelligence");
            writer.StartArray();
            for (const LastKnownEntity& known : player.intelligence) {
                writer.StartObject();
                writer.Key("id");
                writer.Uint64(known.id);
                writer.Key("model");
                writer.String(known.modelKey.c_str());
                writeVector(writer, "position", known.position);
                writeVector(writer, "rotation", known.rotationDegrees);
                writeVector(writer, "scale", known.scale);
                writer.Key("building");
                writer.Bool(known.building);
                writer.EndObject();
            }
            writer.EndArray();
            writer.EndObject();
        }
    writer.EndArray();
    writer.Key("entities");
    writer.StartArray();
    for (const Entity& entity : world.entities()) {
        writer.StartObject();
        writer.Key("id");
        writer.Uint64(entity.id);
        writer.Key("name");
        writer.String(entity.name.c_str());
        const std::string& archetypeId = entity.archetype.value;
        const std::string& presentationId = entity.presentation.value;
        writer.Key("archetype");
        writer.String(archetypeId.c_str());
        writer.Key("presentation");
        writer.String(presentationId.c_str());
        writer.Key("owner");
        writer.Uint64(entity.authority.owner);
        writer.Key("directController");
        writer.Uint64(entity.authority.directController);
        writeVector(writer, "position", entity.transform.position);
        writeVector(writer, "rotation", entity.transform.rotationDegrees);
        writeVector(writer, "scale", entity.transform.scale);
        writer.Key("components");
        writer.StartObject();
        if (entity.health) {
            writer.Key("health");
            writer.StartObject();
            writer.Key("current");
            writer.Double(entity.health.current);
            writer.Key("maximum");
            writer.Double(entity.health.maximum);
            writer.EndObject();
        }
        if (entity.vision) {
            writer.Key("vision");
            writer.StartObject();
            writer.EndObject();
        }
        if (entity.unitControl) {
            writer.Key("unit");
            writer.StartObject();
            writer.Key("directInput");
            writer.StartArray();
            writer.Double(entity.unitControl.directInput.x);
            writer.Double(entity.unitControl.directInput.y);
            writer.EndArray();
            writer.Key("running");
            writer.Bool(entity.unitControl.running);
            writer.Key("vehicleBrake");
            writer.Bool(entity.unitControl.vehicleBrake);
            writer.Key("driveSpeed");
            writer.Double(entity.unitControl.driveSpeed);
            writeVector(writer, "destination", entity.unitControl.strategicDestination);
            writer.Key("hasDestination");
            writer.Bool(entity.unitControl.hasStrategicDestination);
            writer.Key("order");
            writer.Uint(static_cast<unsigned>(entity.unitControl.order));
            writer.Key("orderTarget");
            writer.Uint64(entity.unitControl.orderTarget);
            writer.Key("tacticalOrder");
            if (entity.unitControl.tacticalOrder) writeTacticalOrder(writer, *entity.unitControl.tacticalOrder);
            else writer.Null();
            writer.Key("orderQueue"); writer.StartArray();
            for (const auto& order : entity.unitControl.orderQueue) writeTacticalOrder(writer, order);
            writer.EndArray();
            writeVector(writer, "engagementAnchor", entity.unitControl.engagementAnchor);
            writer.Key("tacticalEngaged"); writer.Bool(entity.unitControl.tacticalEngaged);
            writer.Key("combatStance"); writer.Uint(static_cast<unsigned>(entity.unitControl.combatStance));
            writer.Key("returningToAnchor"); writer.Bool(entity.unitControl.returningToAnchor);
            writer.Key("constructionQueue");
            writer.StartArray();
            for (auto target : entity.unitControl.constructionQueue)
                writer.Uint64(target);
            writer.EndArray();
            writer.EndObject();
        }
        if (entity.gatherer) {
            writer.Key("gatherer");
            writer.StartObject();
            writer.Key("carriedResource");
            writer.String(entity.gatherer.carriedResource.c_str());
            writer.Key("carriedAmount");
            writer.Double(entity.gatherer.carriedAmount);
            writer.Key("sourceTarget"); writer.Uint64(entity.gatherer.sourceTarget);
            writer.Key("deliveryTarget"); writer.Uint64(entity.gatherer.deliveryTarget);
            writer.Key("preferredProcessor"); writer.Uint64(entity.gatherer.preferredProcessor);
            writer.Key("preferredOutput"); writer.String(entity.gatherer.preferredOutput.c_str());
            writer.Key("repeatGathering"); writer.Bool(entity.gatherer.repeatGathering);
            writer.Key("waitingForProcessor"); writer.Bool(entity.gatherer.waitingForProcessor);
            writer.EndObject();
        }
        if (entity.flight) {
            writer.Key("flight");
            writer.StartObject();
            writer.Key("altitude"); writer.Double(entity.flight.altitude);
            writer.EndObject();
        }
        if (entity.battery) {
            writer.Key("battery");
            writer.StartObject();
            writer.Key("charge"); writer.Double(entity.battery.charge);
            writer.Key("returningToCharge"); writer.Bool(entity.battery.returningToCharge);
            writer.Key("hasSuspendedOrder"); writer.Bool(entity.battery.hasSuspendedOrder);
            writer.Key("suspendedOrder");
            writer.Uint(static_cast<unsigned>(entity.battery.suspendedOrder));
            writer.Key("suspendedTarget"); writer.Uint64(entity.battery.suspendedTarget);
            writeVector(writer, "suspendedDestination", entity.battery.suspendedDestination);
            writer.Key("suspendedHasDestination");
            writer.Bool(entity.battery.suspendedHasDestination);
            writer.Key("chargerTarget"); writer.Uint64(entity.battery.chargerTarget);
            writer.Key("recoveryReason");
            writer.Uint(static_cast<unsigned>(entity.battery.recoveryReason));
            writer.EndObject();
        }
        if (entity.combat) {
            writer.Key("combat");
            writer.StartObject();
            writer.Key("shotsFired");
            writer.Uint64(entity.combat.shotsFired);
            writer.Key("turretYawDegrees");
            writer.Double(entity.combat.turretYawDegrees);
            writer.Key("turretPitchDegrees");
            writer.Double(entity.combat.turretPitchDegrees);
            writer.Key("triggerHeld");
            writer.Bool(entity.combat.triggerHeld);
            writer.Key("directAim");
            if (entity.combat.directAim) {
                writer.StartArray();
                writer.Double(entity.combat.directAim->x);
                writer.Double(entity.combat.directAim->y);
                writer.Double(entity.combat.directAim->z);
                writer.EndArray();
            } else
                writer.Null();
            writer.Key("lastSeenTarget");
            if (entity.combat.lastSeenTarget) {
                writer.StartArray();
                writer.Double(entity.combat.lastSeenTarget->x);
                writer.Double(entity.combat.lastSeenTarget->y);
                writer.EndArray();
            } else
                writer.Null();
            writer.Key("cooldownRemaining");
            writer.Double(entity.combat.cooldownRemaining);
            writer.EndObject();
        }
        if (entity.resource) {
            writer.Key("resource");
            writer.StartObject();
            writer.Key("type");
            writer.String(entity.resource.type.c_str());
            writer.Key("remaining");
            writer.Double(entity.resource.remaining);
            writer.Key("fieldId");
            writer.Uint64(entity.resource.fieldId);
            writer.EndObject();
        }
        if (entity.processor) {
            writer.Key("processor");
            writer.StartObject();
            writer.Key("bufferedInputs");
            writer.StartObject();
            for (const auto& [id, amount] : entity.processor.bufferedInputs) {
                writer.Key(id.c_str());
                writer.Double(amount);
            }
            writer.EndObject();
            writer.Key("waitingForPower"); writer.Bool(entity.processor.waitingForPower);
            writer.Key("lastConversionTick"); writer.Uint64(entity.processor.lastConversionTick);
            writer.Key("activityTicksRemaining"); writer.Uint(entity.processor.activityTicksRemaining);
            writer.Key("state"); writer.Uint(static_cast<unsigned>(entity.processor.state));
            writer.EndObject();
        }
        if (entity.power) {
            writer.Key("power");
            writer.StartObject();
            writer.Key("generation"); writer.Double(entity.power.generation);
            writer.Key("demand"); writer.Double(entity.power.demand);
            writer.Key("supplied"); writer.Double(entity.power.supplied);
            writer.Key("stored"); writer.Double(entity.power.stored);
            writer.Key("storageCapacity"); writer.Double(entity.power.storageCapacity);
            writer.Key("connectionRange"); writer.Double(entity.power.connectionRange);
            writer.Key("transferLimit"); writer.Double(entity.power.transferLimit);
            writer.Key("maximumConnections"); writer.Uint(entity.power.maximumConnections);
            writer.Key("gridId"); writer.Uint64(entity.power.gridId);
            writer.Key("connections"); writer.StartArray();
            for (EntityId connection : entity.power.connections) writer.Uint64(connection);
            writer.EndArray();
            writer.Key("priority"); writer.String(powerPriorityName(entity.power.priority));
            writer.Key("enabled"); writer.Bool(entity.power.enabled);
            writer.Key("consumptionEnabled"); writer.Bool(entity.power.consumptionEnabled);
            writer.Key("outputEnabled"); writer.Bool(entity.power.outputEnabled);
            writer.Key("dischargeEnabled"); writer.Bool(entity.power.dischargeEnabled);
            writer.Key("state"); writer.Uint(static_cast<unsigned>(entity.power.state));
            writer.EndObject();
        }
        if (entity.construction) {
            writer.Key("construction");
            writer.StartObject();
            writer.Key("recipe"); writer.String(entity.construction.recipeId.c_str());
            writer.Key("powerRequired"); writer.Double(entity.construction.powerRequired);
            writer.Key("powerProgress"); writer.Double(entity.construction.powerProgress);
            writer.Key("state"); writer.Uint(static_cast<unsigned>(entity.construction.state));
            writer.Key("placementValid"); writer.Bool(entity.construction.placementValid);
            writer.EndObject();
        }
        if (entity.production) {
            writer.Key("production");
            writer.StartObject();
            writer.Key("rallyPoint");
            if (entity.production.rallyPoint) {
                writer.StartArray();
                writer.Double(entity.production.rallyPoint->x);
                writer.Double(entity.production.rallyPoint->y);
                writer.EndArray();
            } else
                writer.Null();
            writer.Key("speedMultiplier");
            writer.Double(entity.production.productionSpeedMultiplier);
            writer.Key("speedUpgrades");
            writer.Uint(entity.production.productionSpeedUpgrades);
            writer.Key("powerProgressPermille");
            writer.Uint(entity.production.powerProgressPermille);
            writer.Key("queue");
            writer.StartArray();
            for (const ProductionOrder& order : entity.production.queue) {
                writer.StartObject();
                writer.Key("kind");
                writer.Uint(static_cast<unsigned>(order.kind));
                writer.Key("recipe");
                writer.String(order.recipeId.c_str());
                writer.Key("product");
                writer.String(order.productId.c_str());
                writer.Key("upgrade");
                writer.String(order.upgradeId.c_str());
                writer.Key("icon");
                writer.String(order.iconId.c_str());
                writer.Key("amount");
                writer.Uint(order.amount);
                writer.Key("durationTicks");
                writer.Uint(order.durationTicks);
                writer.Key("remainingTicks");
                writer.Uint(order.remainingTicks);
                writer.Key("reservedCosts");
                writer.StartObject();
                for (const auto& [id, amount] : order.reservedCosts) {
                    writer.Key(id.c_str());
                    writer.Double(amount);
                }
                writer.EndObject();
                writer.EndObject();
            }
            writer.EndArray();
            writer.EndObject();
        }
        if (entity.buildingUpgrades) {
            writer.Key("buildingUpgrades");
            writer.StartObject();
            writer.Key("level");
            writer.Uint(entity.buildingUpgrades.level);
            writer.EndObject();
        }
        if (entity.upgrades) {
            writer.Key("upgrades");
            writer.StartObject();
            writer.Key("levels");
            writer.StartObject();
            for (const auto& [id, level] : entity.upgrades.levels) {
                writer.Key(id.c_str());
                writer.Uint(level);
            }
            writer.EndObject();
            writer.EndObject();
        }
        writer.EndObject();
        writer.EndObject();
    }
    writer.EndArray();
    writer.EndObject();
}

SaveData SaveGame::read(const std::filesystem::path& path) {
    std::ifstream stream(path);
    if (!stream) {
        throw std::runtime_error("Could not open save file: " + path.string());
    }
    rapidjson::IStreamWrapper input{stream};
    rapidjson::Document document;
    document.ParseStream(input);
    if (document.HasParseError() || !document.IsObject() || !document.HasMember("formatVersion") ||
        !document["formatVersion"].IsUint() ||
        document["formatVersion"].GetUint() != formatVersion ||
        !document.HasMember("terrainSeed") || !document["terrainSeed"].IsUint() ||
        !document.HasMember("mapChunksPerSide") || !document["mapChunksPerSide"].IsUint() ||
        !document.HasMember("terrainLayout") || !document["terrainLayout"].IsString() ||
        !document.HasMember("players") || !document["players"].IsArray() ||
        !document.HasMember("entities") || !document["entities"].IsArray()) {
        throw std::runtime_error("Save file does not match the current format: " + path.string());
    }

    SaveData result;
    if (document.HasMember("terrainGeneration")) {
        if (!document["terrainGeneration"].IsString())
            throw std::runtime_error("Invalid saved terrain generation mode");
        result.terrainMode = terrainModeFromName(document["terrainGeneration"].GetString());
    }
    if (result.terrainMode == TerrainMode::v2) {
        if (!document.HasMember("terrainV2Revision") || !document["terrainV2Revision"].IsUint() ||
            document["terrainV2Revision"].GetUint() != TerrainV2Generator::revision)
            throw std::runtime_error(
                "This save uses an obsolete V2 terrain recipe; start a new match");
        if (!document.HasMember("terrainRepairLevel") || !document["terrainRepairLevel"].IsUint() ||
            document["terrainRepairLevel"].GetUint() > 2)
            throw std::runtime_error("Invalid V2 terrain repair level");
        result.terrainRepairLevel = document["terrainRepairLevel"].GetUint();
    }

    result.terrainSeed = document["terrainSeed"].GetUint();
    result.mapChunksPerSide = document["mapChunksPerSide"].GetUint();
    result.terrainLayout = document["terrainLayout"].GetString();
    if (result.mapChunksPerSide < 10 || result.mapChunksPerSide > 20)
        throw std::runtime_error("Invalid save map chunk count");
    if (!document.HasMember("foundations") || !document["foundations"].IsArray())
        throw std::runtime_error("Invalid save foundations");
    for (const auto& item : document["foundations"].GetArray()) {
        if (!item.IsObject() || !item.HasMember("innerRadius") ||
            !item["innerRadius"].IsNumber() || !item.HasMember("outerRadius") ||
            !item["outerRadius"].IsNumber())
            throw std::runtime_error("Invalid terrain foundation");
        TerrainFoundation foundation;
        foundation.center = readVector(item, "center");
        foundation.innerRadius = item["innerRadius"].GetFloat();
        foundation.outerRadius = item["outerRadius"].GetFloat();
        if (!item.HasMember("sourceEntity") || !item["sourceEntity"].IsUint64() ||
            !item.HasMember("shape") || !item["shape"].IsString() ||
            !item.HasMember("requiresSlab") || !item["requiresSlab"].IsBool())
            throw std::runtime_error("Invalid terrain foundation shape/identity");
        foundation.sourceEntity = item["sourceEntity"].GetUint64();
        const std::string_view shape = item["shape"].GetString();
        if (shape == "rectangle")
            foundation.shape = FootprintShape::rectangle;
        else if (shape != "circle")
            throw std::runtime_error("Unknown foundation shape");
        const auto extents = readVector(item, "halfExtents"),
                   gradient = readVector(item, "gradient");
        foundation.halfExtents = {extents.x, extents.z};
        foundation.gradient = {gradient.x, gradient.z};
        const auto number = [&](const char* key) {
            if (!item.HasMember(key) || !item[key].IsNumber() ||
                !std::isfinite(item[key].GetFloat()))
                throw std::runtime_error(std::string{"Invalid foundation field: "} + key);
            return item[key].GetFloat();
        };
        foundation.rotationDegrees = number("rotationDegrees");
        foundation.edgeFalloff = number("edgeFalloff");
        foundation.influence = number("influence");
        foundation.sourceSlopeDegrees = number("sourceSlopeDegrees");
        foundation.requiresSlab = item["requiresSlab"].GetBool();
        if (item.HasMember("levelsTerrain")) {
            if (!item["levelsTerrain"].IsBool())
                throw std::runtime_error("Invalid foundation leveling flag");
            foundation.levelsTerrain = item["levelsTerrain"].GetBool();
            foundation.levelingBlendWidth = number("levelingBlendWidth");
            foundation.levelingMaximumCut = number("levelingMaximumCut");
            foundation.levelingMaximumFill = number("levelingMaximumFill");
            if (foundation.levelingBlendWidth < Terrain::spacing * 2 ||
                foundation.levelingBlendWidth > 2 || foundation.levelingMaximumCut < 0 ||
                foundation.levelingMaximumCut > 2 || foundation.levelingMaximumFill < 0 ||
                foundation.levelingMaximumFill > 2 ||
                (foundation.levelsTerrain &&
                 (result.terrainMode != TerrainMode::v2 ||
                  glm::length(foundation.gradient) >
                      std::tan(glm::radians(TerrainPlacementProfile::maximumAllowedTiltDegrees)) +
                          1e-6F)))
                throw std::runtime_error("Invalid foundation leveling dimensions");
        }
        if (foundation.innerRadius < 0 || foundation.outerRadius <= 0 ||
            foundation.outerRadius < foundation.innerRadius || foundation.edgeFalloff < 0 ||
            foundation.influence < 0 || foundation.influence > 1 ||
            (foundation.shape == FootprintShape::rectangle && (extents.x <= 0 || extents.z <= 0)))
            throw std::runtime_error("Invalid terrain foundation dimensions");
        result.foundations.push_back(foundation);
    }
    if (document["players"].Size() != 2)
        throw std::runtime_error("Current save format requires exactly two players");
    std::array<bool, 2> loadedPlayers{};
    for (const auto& player : document["players"].GetArray()) {
        if (!player.IsObject() || !player.HasMember("id") || !player["id"].IsUint64() ||
            !player.HasMember("country") || !player["country"].IsString() ||
            !player.HasMember("specialization") || !player["specialization"].IsString() ||
            !player.HasMember("resources") || !player["resources"].IsObject() ||
            !player.HasMember("researchedUpgrades") || !player["researchedUpgrades"].IsObject() ||
            !player.HasMember("visibility") || !player["visibility"].IsObject() ||
            !player.HasMember("intelligence") || !player["intelligence"].IsArray())
            throw std::runtime_error("Invalid player in current save format");
        const auto id = player["id"].GetUint64();
        if (id < 1 || id > 2 || loadedPlayers[static_cast<std::size_t>(id - 1)])
            throw std::runtime_error("Invalid or duplicate saved player ID");
        const std::size_t index = static_cast<std::size_t>(id - 1);
        loadedPlayers[index] = true;
        if (id == 1) {
            result.playerOneCountry = player["country"].GetString();
            result.playerOneSpecialization = player["specialization"].GetString();
        } else {
            result.playerTwoCountry = player["country"].GetString();
            result.playerTwoSpecialization = player["specialization"].GetString();
        }
        for (auto resource = player["resources"].MemberBegin();
             resource != player["resources"].MemberEnd(); ++resource) {
            if (!resource->value.IsNumber() || resource->value.GetFloat() < 0.0F)
                throw std::runtime_error("Invalid player resource amount");
            result.resources[index][resource->name.GetString()] = resource->value.GetFloat();
        }
        for (auto upgrade = player["researchedUpgrades"].MemberBegin();
             upgrade != player["researchedUpgrades"].MemberEnd(); ++upgrade) {
            if (!upgrade->value.IsUint() || upgrade->value.GetUint() == 0 ||
                !result.researchedUpgrades[index].emplace(upgrade->name.GetString(),
                                                         upgrade->value.GetUint()).second)
                throw std::runtime_error("Invalid player research level");
        }
        const auto& fog = player["visibility"];
        const float expectedCellSize = result.mapChunksPerSide * Terrain::chunkCellCount *
                                       Terrain::spacing / VisibilityGrid::referenceCells;
        if (!fog.HasMember("cellSize") || !fog["cellSize"].IsNumber() ||
            fog["cellSize"].GetFloat() != expectedCellSize ||
            !fog.HasMember("chunks") || !fog["chunks"].IsArray() || fog["chunks"].Size() > 4096)
            throw std::runtime_error("Invalid world visibility grid");
        result.visibility[index] = VisibilityGrid{expectedCellSize};
        for (const auto& chunk : fog["chunks"].GetArray()) {
            if (!chunk.IsObject() || !chunk.HasMember("x") || !chunk["x"].IsInt() ||
                !chunk.HasMember("z") || !chunk["z"].IsInt() ||
                !chunk.HasMember("explored") || !chunk["explored"].IsString() ||
                chunk["explored"].GetStringLength() != VisibilityGrid::chunkCells)
                throw std::runtime_error("Invalid saved visibility chunk");
            VisibilityGrid::Chunk cells{};
            for (int i = 0; i < VisibilityGrid::chunkCells; ++i) {
                const char cell = chunk["explored"].GetString()[i];
                if (cell != '0' && cell != '1') throw std::runtime_error("Invalid visibility encoding");
                cells[i] = cell == '1' ? VisibilityGrid::explored : 0;
            }
            result.visibility[index].restoreChunk({chunk["x"].GetInt(), chunk["z"].GetInt()}, cells);
        }
        auto& records = result.intelligence[index];
        for (const auto& item : player["intelligence"].GetArray()) {
            if (!item.IsObject() || !item.HasMember("id") || !item["id"].IsUint64() ||
                !item.HasMember("model") || !item["model"].IsString() ||
                !item.HasMember("building") || !item["building"].IsBool())
                throw std::runtime_error("Invalid intelligence record");
            records.push_back({item["id"].GetUint64(), item["model"].GetString(),
                               readVector(item, "position"), readVector(item, "rotation"),
                               readVector(item, "scale"), item["building"].GetBool()});
        }
    }
    const GameplayCatalogue gameplayCatalogue;
    for (const auto& value : document["entities"].GetArray()) {
        if (!value.IsObject() || !value.HasMember("id") || !value["id"].IsUint64() ||
            !value.HasMember("name") || !value["name"].IsString() ||
            !value.HasMember("archetype") || !value["archetype"].IsString() ||
            !value.HasMember("presentation") || !value["presentation"].IsString()) {
            throw std::runtime_error("Invalid entity in save file");
        }
        Entity entity;
        entity.id = value["id"].GetUint64();
        entity.name = value["name"].GetString();
        entity.archetype = EntityArchetypeId{value["archetype"].GetString()};
        entity.presentation = PresentationId{value["presentation"].GetString()};
        entity.transform.position = readVector(value, "position");
        entity.transform.rotationDegrees = readVector(value, "rotation");
        entity.transform.scale = readVector(value, "scale");
        {
            if (!value.HasMember("owner") || !value["owner"].IsUint64() ||
                !value.HasMember("directController") ||
                !value["directController"].IsUint64() ||
                !value.HasMember("components") || !value["components"].IsObject())
                throw std::runtime_error("Invalid component entity");
            entity.authority.owner = value["owner"].GetUint64();
            entity.authority.directController = value["directController"].GetUint64();
            gameplayCatalogue.initializeEntity(entity);
            const auto& components = value["components"];
            if (components.HasMember("health")) {
                const auto& item = components["health"];
                if (!item.IsObject() || !item.HasMember("current") || !item["current"].IsNumber() ||
                    !item.HasMember("maximum") || !item["maximum"].IsNumber())
                    throw std::runtime_error("Invalid health component");
                entity.health.emplace();
                entity.health.current = item["current"].GetFloat();
                entity.health.maximum = item["maximum"].GetFloat();
            }
            if (components.HasMember("vision")) {
                if (!components["vision"].IsObject())
                    throw std::runtime_error("Invalid vision component");
                entity.vision.emplace();
            }
            if (components.HasMember("unit")) {
                const auto& item = components["unit"];
                entity.unitControl.emplace();
                if (!item.IsObject() || !item.HasMember("directInput") ||
                    !item["directInput"].IsArray() || item["directInput"].Size() != 2 ||
                    !item.HasMember("running") || !item["running"].IsBool() ||
                    !item.HasMember("vehicleBrake") || !item["vehicleBrake"].IsBool() ||
                    !item.HasMember("driveSpeed") || !item["driveSpeed"].IsNumber() ||
                    !std::isfinite(item["driveSpeed"].GetFloat()) ||
                    !item.HasMember("destination") || !item["destination"].IsArray() ||
                    !item.HasMember("hasDestination") || !item["hasDestination"].IsBool() ||
                    !item.HasMember("order") || !item["order"].IsUint() ||
                    !item.HasMember("orderTarget") || !item["orderTarget"].IsUint64() ||
                    !item.HasMember("constructionQueue") || !item["constructionQueue"].IsArray() ||
                    item["constructionQueue"].Size() > 1024 ||
                    !item.HasMember("tacticalOrder") ||
                    !item.HasMember("orderQueue") || !item["orderQueue"].IsArray() || item["orderQueue"].Size() > 128 ||
                    !item.HasMember("tacticalEngaged") || !item["tacticalEngaged"].IsBool() ||
                    !item.HasMember("combatStance") || !item["combatStance"].IsUint() ||
                    item["combatStance"].GetUint() > static_cast<unsigned>(CombatStance::holdFire) ||
                    !item.HasMember("returningToAnchor") || !item["returningToAnchor"].IsBool())
                    throw std::runtime_error("Invalid unit component");
                entity.unitControl.directInput = {item["directInput"][0].GetFloat(),
                                                  item["directInput"][1].GetFloat()};
                entity.unitControl.running = item["running"].GetBool();
                entity.unitControl.vehicleBrake = item["vehicleBrake"].GetBool();
                entity.unitControl.driveSpeed = item["driveSpeed"].GetFloat();
                entity.unitControl.strategicDestination = readVector(item, "destination");
                entity.unitControl.hasStrategicDestination = item["hasDestination"].GetBool();
                entity.unitControl.order = static_cast<UnitOrderKind>(item["order"].GetUint());
                entity.unitControl.orderTarget = item["orderTarget"].GetUint64();
                if (!item["tacticalOrder"].IsNull()) entity.unitControl.tacticalOrder = readTacticalOrder(item["tacticalOrder"]);
                for (const auto& order : item["orderQueue"].GetArray()) entity.unitControl.orderQueue.push_back(readTacticalOrder(order));
                entity.unitControl.engagementAnchor = readVector(item, "engagementAnchor");
                if (!std::isfinite(entity.unitControl.engagementAnchor.x) ||
                    !std::isfinite(entity.unitControl.engagementAnchor.y) ||
                    !std::isfinite(entity.unitControl.engagementAnchor.z)) throw std::runtime_error("Invalid engagement anchor");
                entity.unitControl.tacticalEngaged = item["tacticalEngaged"].GetBool();
                entity.unitControl.combatStance = static_cast<CombatStance>(item["combatStance"].GetUint());
                entity.unitControl.returningToAnchor = item["returningToAnchor"].GetBool();
                if (entity.unitControl.tacticalEngaged && entity.unitControl.tacticalOrder &&
                    entity.unitControl.tacticalOrder->kind != TacticalOrderKind::attackMove)
                    throw std::runtime_error("Invalid tactical engagement");
                if (entity.unitControl.returningToAnchor &&
                    (entity.unitControl.tacticalEngaged || entity.unitControl.tacticalOrder))
                    throw std::runtime_error("Invalid combat return");
                for (const auto& target : item["constructionQueue"].GetArray()) {
                    if (!target.IsUint64() || target.GetUint64() == 0)
                        throw std::runtime_error("Invalid construction queue target");
                    entity.unitControl.constructionQueue.push_back(target.GetUint64());
                }
                if (item["order"].GetUint() > static_cast<unsigned>(UnitOrderKind::holdPosition))
                    throw std::runtime_error("Invalid unit order");
            }
            if (components.HasMember("gatherer")) {
                const auto& item = components["gatherer"];
                entity.gatherer.emplace();
                if (!item.IsObject() || !item.HasMember("carriedResource") ||
                    !item["carriedResource"].IsString() || !item.HasMember("carriedAmount") ||
                    !item["carriedAmount"].IsNumber() || !item.HasMember("sourceTarget") ||
                    !item["sourceTarget"].IsUint64() || !item.HasMember("deliveryTarget") ||
                    !item["deliveryTarget"].IsUint64() ||
                    !item.HasMember("preferredProcessor") ||
                    !item["preferredProcessor"].IsUint64() ||
                    !item.HasMember("preferredOutput") || !item["preferredOutput"].IsString() ||
                    !item.HasMember("repeatGathering") || !item["repeatGathering"].IsBool() ||
                    !item.HasMember("waitingForProcessor") ||
                    !item["waitingForProcessor"].IsBool())
                    throw std::runtime_error("Invalid gatherer component");
                entity.gatherer.carriedResource = item["carriedResource"].GetString();
                entity.gatherer.carriedAmount = item["carriedAmount"].GetFloat();
                entity.gatherer.sourceTarget = item["sourceTarget"].GetUint64();
                entity.gatherer.deliveryTarget = item["deliveryTarget"].GetUint64();
                entity.gatherer.preferredProcessor = item["preferredProcessor"].GetUint64();
                entity.gatherer.preferredOutput = item["preferredOutput"].GetString();
                entity.gatherer.repeatGathering = item["repeatGathering"].GetBool();
                entity.gatherer.waitingForProcessor = item["waitingForProcessor"].GetBool();
            }
            if (components.HasMember("flight")) {
                const auto& item = components["flight"];
                if (!item.IsObject() || !item.HasMember("altitude") ||
                    !item["altitude"].IsNumber())
                    throw std::runtime_error("Invalid flight component");
                entity.flight.emplace();
                entity.flight.altitude = item["altitude"].GetFloat();
                if (entity.flight.altitude < entity.flight.minimumAltitude ||
                    entity.flight.altitude > entity.flight.maximumAltitude)
                    throw std::runtime_error("Invalid flight altitude");
                entity.transform.position.y = entity.flight.altitude;
            }
            if (components.HasMember("battery")) {
                const auto& item = components["battery"];
                if (!item.IsObject() || !item.HasMember("charge") || !item["charge"].IsNumber() ||
                    !item.HasMember("returningToCharge") || !item["returningToCharge"].IsBool() ||
                    !item.HasMember("hasSuspendedOrder") || !item["hasSuspendedOrder"].IsBool() ||
                    !item.HasMember("suspendedOrder") || !item["suspendedOrder"].IsUint() ||
                    !item.HasMember("suspendedTarget") || !item["suspendedTarget"].IsUint64() ||
                    !item.HasMember("suspendedHasDestination") ||
                    !item["suspendedHasDestination"].IsBool() ||
                    !item.HasMember("chargerTarget") || !item["chargerTarget"].IsUint64() ||
                    !item.HasMember("recoveryReason") || !item["recoveryReason"].IsUint())
                    throw std::runtime_error("Invalid battery component");
                entity.battery.emplace();
                entity.battery.charge = item["charge"].GetFloat();
                entity.battery.returningToCharge = item["returningToCharge"].GetBool();
                entity.battery.hasSuspendedOrder = item["hasSuspendedOrder"].GetBool();
                entity.battery.suspendedOrder =
                    static_cast<UnitOrderKind>(item["suspendedOrder"].GetUint());
                entity.battery.suspendedTarget = item["suspendedTarget"].GetUint64();
                entity.battery.suspendedDestination = readVector(item, "suspendedDestination");
                entity.battery.suspendedHasDestination =
                    item["suspendedHasDestination"].GetBool();
                entity.battery.chargerTarget = item["chargerTarget"].GetUint64();
                entity.battery.recoveryReason = static_cast<BatteryRecoveryReason>(
                    item["recoveryReason"].GetUint());
                if (entity.battery.charge < 0.0F ||
                    entity.battery.charge > entity.battery.capacity ||
                    item["suspendedOrder"].GetUint() >
                        static_cast<unsigned>(UnitOrderKind::holdPosition) ||
                    item["recoveryReason"].GetUint() >
                        static_cast<unsigned>(BatteryRecoveryReason::chargersOccupied))
                    throw std::runtime_error("Invalid battery state");
            }
            if (components.HasMember("combat")) {
                const auto& item = components["combat"];
                if (!item.IsObject() || !item.HasMember("cooldownRemaining") ||
                    !item["cooldownRemaining"].IsNumber())
                    throw std::runtime_error("Invalid combat component");
                entity.combat.emplace();
                entity.combat.cooldownRemaining = item["cooldownRemaining"].GetFloat();
                if (!std::isfinite(entity.combat.cooldownRemaining) ||
                    entity.combat.cooldownRemaining < 0 || !item.HasMember("shotsFired") ||
                    !item["shotsFired"].IsUint64() || !item.HasMember("lastSeenTarget"))
                    throw std::runtime_error("Invalid combat shot state");
                entity.combat.shotsFired = item["shotsFired"].GetUint64();
                for (const char* field : {"turretYawDegrees", "turretPitchDegrees"})
                    if (!item.HasMember(field) || !item[field].IsNumber() ||
                        !std::isfinite(item[field].GetFloat()))
                        throw std::runtime_error("Invalid turret orientation");
                entity.combat.turretYawDegrees = item["turretYawDegrees"].GetFloat();
                entity.combat.turretPitchDegrees = item["turretPitchDegrees"].GetFloat();
                if (std::abs(entity.combat.turretYawDegrees) > 360 ||
                    std::abs(entity.combat.turretPitchDegrees) > 89 ||
                    !item.HasMember("triggerHeld") || !item["triggerHeld"].IsBool() ||
                    !item.HasMember("directAim"))
                    throw std::runtime_error("Invalid direct weapon state");
                entity.combat.triggerHeld = item["triggerHeld"].GetBool();
                if (!item["directAim"].IsNull()) {
                    const auto aim = readVector(item, "directAim");
                    if (!std::isfinite(aim.x) || !std::isfinite(aim.y) || !std::isfinite(aim.z))
                        throw std::runtime_error("Invalid manual aim point");
                    entity.combat.directAim = aim;
                }
                const auto& last = item["lastSeenTarget"];
                if (!last.IsNull()) {
                    if (!last.IsArray() || last.Size() != 2 || !last[0].IsNumber() ||
                        !last[1].IsNumber() || !std::isfinite(last[0].GetFloat()) ||
                        !std::isfinite(last[1].GetFloat()))
                        throw std::runtime_error("Invalid combat target memory");
                    entity.combat.lastSeenTarget =
                        glm::vec2{last[0].GetFloat(), last[1].GetFloat()};
                }
            }
            if (components.HasMember("resource")) {
                const auto& item = components["resource"];
                entity.resource.emplace();
                if (!item.IsObject() || !item.HasMember("type") || !item["type"].IsString() ||
                    !item.HasMember("remaining") || !item["remaining"].IsNumber())
                    throw std::runtime_error("Invalid resource component");
                entity.resource.type = item["type"].GetString();
                entity.resource.remaining = item["remaining"].GetFloat();
                if (item.HasMember("fieldId")) {
                    if (!item["fieldId"].IsUint64())
                        throw std::runtime_error("Invalid resource field membership");
                    entity.resource.fieldId = item["fieldId"].GetUint64();
                }
            }
            if (components.HasMember("processor")) {
                const auto& item = components["processor"];
                if (!item.IsObject() || !item.HasMember("bufferedInputs") ||
                    !item["bufferedInputs"].IsObject() ||
                    !item.HasMember("waitingForPower") || !item["waitingForPower"].IsBool() ||
                    !item.HasMember("lastConversionTick") || !item["lastConversionTick"].IsUint64() ||
                    !item.HasMember("activityTicksRemaining") || !item["activityTicksRemaining"].IsUint() ||
                    !item.HasMember("state") || !item["state"].IsUint() ||
                    item["state"].GetUint() > static_cast<unsigned>(ProcessorOperationalState::offline))
                    throw std::runtime_error("Invalid processor component");
                entity.processor.emplace();
                entity.processor.waitingForPower = item["waitingForPower"].GetBool();
                entity.processor.lastConversionTick = item["lastConversionTick"].GetUint64();
                entity.processor.activityTicksRemaining = item["activityTicksRemaining"].GetUint();
                entity.processor.state = static_cast<ProcessorOperationalState>(item["state"].GetUint());
                for (auto buffered = item["bufferedInputs"].MemberBegin();
                     buffered != item["bufferedInputs"].MemberEnd(); ++buffered) {
                    if (!buffered->value.IsNumber() || buffered->value.GetFloat() < 0.0F)
                        throw std::runtime_error("Invalid processor buffered input");
                    entity.processor.bufferedInputs[buffered->name.GetString()] =
                        buffered->value.GetFloat();
                }
            }
            if (components.HasMember("power")) {
                const auto& item = components["power"];
                if (!item.IsObject() || !item.HasMember("generation") ||
                    !item["generation"].IsNumber() || !item.HasMember("demand") ||
                    !item["demand"].IsNumber() || !item.HasMember("supplied") ||
                    !item["supplied"].IsNumber() || !item.HasMember("stored") ||
                    !item["stored"].IsNumber() || !item.HasMember("storageCapacity") ||
                    !item["storageCapacity"].IsNumber() || !item.HasMember("connectionRange") ||
                    !item["connectionRange"].IsNumber() || !item.HasMember("transferLimit") ||
                    !item["transferLimit"].IsNumber() || !item.HasMember("maximumConnections") ||
                    !item["maximumConnections"].IsUint() || !item.HasMember("gridId") ||
                    !item["gridId"].IsUint64() || !item.HasMember("connections") ||
                    !item["connections"].IsArray() || !item.HasMember("priority") ||
                    !item["priority"].IsString() || !item.HasMember("enabled") ||
                    !item["enabled"].IsBool() ||
                    !item.HasMember("consumptionEnabled") || !item["consumptionEnabled"].IsBool() ||
                    !item.HasMember("outputEnabled") || !item["outputEnabled"].IsBool() ||
                    !item.HasMember("dischargeEnabled") ||
                    !item["dischargeEnabled"].IsBool() || !item.HasMember("state") ||
                    !item["state"].IsUint() ||
                    item["state"].GetUint() > static_cast<unsigned>(PowerOperationalState::offline))
                    throw std::runtime_error("Invalid power component");
                entity.power.emplace();
                entity.power.generation = item["generation"].GetFloat();
                entity.power.demand = item["demand"].GetFloat();
                entity.power.supplied = item["supplied"].GetFloat();
                entity.power.stored = item["stored"].GetFloat();
                entity.power.storageCapacity = item["storageCapacity"].GetFloat();
                entity.power.connectionRange = item["connectionRange"].GetFloat();
                entity.power.transferLimit = item["transferLimit"].GetFloat();
                entity.power.maximumConnections = item["maximumConnections"].GetUint();
                entity.power.gridId = item["gridId"].GetUint64();
                for (const auto& connection : item["connections"].GetArray()) {
                    if (!connection.IsUint64()) throw std::runtime_error("Invalid power connection");
                    entity.power.connections.push_back(connection.GetUint64());
                }
                std::sort(entity.power.connections.begin(), entity.power.connections.end());
                if (std::adjacent_find(entity.power.connections.begin(), entity.power.connections.end()) !=
                    entity.power.connections.end())
                    throw std::runtime_error("Duplicate power connection");
                entity.power.priority = readPowerPriority(item["priority"]);
                entity.power.enabled = item["enabled"].GetBool();
                entity.power.consumptionEnabled = item["consumptionEnabled"].GetBool();
                entity.power.outputEnabled = item["outputEnabled"].GetBool();
                entity.power.dischargeEnabled = item["dischargeEnabled"].GetBool();
                entity.power.state = static_cast<PowerOperationalState>(item["state"].GetUint());
                for (const float powerValue : {entity.power.generation, entity.power.demand, entity.power.supplied,
                                         entity.power.stored, entity.power.storageCapacity,
                                         entity.power.connectionRange, entity.power.transferLimit})
                    if (!std::isfinite(powerValue))
                        throw std::runtime_error("Saved power values must be finite");
                if (entity.power.generation < 0.0F || entity.power.demand < 0.0F ||
                    entity.power.supplied < 0.0F || entity.power.supplied > entity.power.demand ||
                    entity.power.stored < 0.0F ||
                    entity.power.stored > entity.power.storageCapacity ||
                    entity.power.storageCapacity < 0.0F || entity.power.connectionRange < 0.0F ||
                    entity.power.transferLimit < 0.0F ||
                    entity.power.connections.size() > entity.power.maximumConnections)
                    throw std::runtime_error("Invalid saved power allocation");
            }
            if (components.HasMember("construction")) {
                const auto& item = components["construction"];
                if (!item.IsObject() || !item.HasMember("recipe") || !item["recipe"].IsString() ||
                    !item.HasMember("powerRequired") || !item["powerRequired"].IsNumber() ||
                    !item.HasMember("powerProgress") || !item["powerProgress"].IsNumber() ||
                    !item.HasMember("state") || !item["state"].IsUint() ||
                    !item.HasMember("placementValid") || !item["placementValid"].IsBool() ||
                    item["state"].GetUint() > static_cast<unsigned>(BuildingLifecycleState::destroyed))
                    throw std::runtime_error("Invalid construction component");
                entity.construction.emplace();
                entity.construction.recipeId = item["recipe"].GetString();
                entity.construction.powerRequired = item["powerRequired"].GetFloat();
                entity.construction.powerProgress = item["powerProgress"].GetFloat();
                entity.construction.state = static_cast<BuildingLifecycleState>(item["state"].GetUint());
                entity.construction.placementValid = item["placementValid"].GetBool();
                if (entity.construction.powerRequired < 0.0F || entity.construction.powerProgress < 0.0F ||
                    entity.construction.powerProgress > entity.construction.powerRequired)
                    throw std::runtime_error("Invalid construction progress");
            }
            if (components.HasMember("production")) {
                const auto& item = components["production"];
                entity.production.emplace();
                if (!item.IsObject() || !item.HasMember("speedMultiplier") ||
                    !item["speedMultiplier"].IsNumber() || !item.HasMember("speedUpgrades") ||
                    !item["speedUpgrades"].IsUint() || !item.HasMember("powerProgressPermille") ||
                    !item["powerProgressPermille"].IsUint() || !item.HasMember("queue") ||
                    !item["queue"].IsArray())
                    throw std::runtime_error("Invalid production component");
                if (!item.HasMember("rallyPoint"))
                    throw std::runtime_error("Missing production rally point");
                const auto& rally = item["rallyPoint"];
                if (!rally.IsNull()) {
                    if (!rally.IsArray() || rally.Size() != 2 || !rally[0].IsNumber() ||
                        !rally[1].IsNumber() || !std::isfinite(rally[0].GetFloat()) ||
                        !std::isfinite(rally[1].GetFloat()))
                        throw std::runtime_error("Invalid production rally point");
                    entity.production.rallyPoint =
                        glm::vec2{rally[0].GetFloat(), rally[1].GetFloat()};
                }
                entity.production.productionSpeedMultiplier = item["speedMultiplier"].GetFloat();
                entity.production.productionSpeedUpgrades = item["speedUpgrades"].GetUint();
                entity.production.powerProgressPermille = item["powerProgressPermille"].GetUint();
                if (entity.production.powerProgressPermille >= 1000)
                    throw std::runtime_error("Invalid production power progress");
                for (const auto& order : item["queue"].GetArray()) {
                    if (!order.IsObject() || !order.HasMember("kind") || !order["kind"].IsUint())
                        throw std::runtime_error("Invalid production order");
                    ProductionOrder parsed;
                    parsed.kind = static_cast<ProductionKind>(order["kind"].GetUint());
                    {
                        if (!order.HasMember("recipe") || !order["recipe"].IsString() ||
                            !order.HasMember("product") || !order["product"].IsString() ||
                            !order.HasMember("upgrade") || !order["upgrade"].IsString() ||
                            !order.HasMember("icon") || !order["icon"].IsString() ||
                            !order.HasMember("amount") || !order["amount"].IsUint() ||
                            !order.HasMember("durationTicks") || !order["durationTicks"].IsUint() ||
                            !order.HasMember("remainingTicks") ||
                            !order["remainingTicks"].IsUint() ||
                            !order.HasMember("reservedCosts") ||
                            !order["reservedCosts"].IsObject())
                            throw std::runtime_error("Invalid recipe production order");
                        parsed.recipeId = order["recipe"].GetString();
                        parsed.productId = order["product"].GetString();
                        parsed.upgradeId = order["upgrade"].GetString();
                        parsed.iconId = order["icon"].GetString();
                        parsed.amount = order["amount"].GetUint();
                        parsed.durationTicks = order["durationTicks"].GetUint();
                        parsed.remainingTicks = order["remainingTicks"].GetUint();
                        if (parsed.amount == 0 || parsed.durationTicks == 0 ||
                            parsed.remainingTicks > parsed.durationTicks)
                            throw std::runtime_error("Invalid recipe production tick state");
                        for (auto cost = order["reservedCosts"].MemberBegin();
                             cost != order["reservedCosts"].MemberEnd();
                             ++cost) {
                            if (!cost->value.IsNumber() || cost->value.GetFloat() < 0.0F)
                                throw std::runtime_error("Invalid reserved recipe cost");
                            parsed.reservedCosts[cost->name.GetString()] = cost->value.GetFloat();
                        }
                        if (parsed.kind == ProductionKind::trainCharacter) {
                            const RecipeDefinition* recipe =
                                gameplayCatalogue.recipe(RecipeId{parsed.recipeId});
                            if (!recipe || recipe->product.id != parsed.productId ||
                                recipe->product.amount != parsed.amount)
                                throw std::runtime_error(
                                    "Saved production order does not match its recipe");
                        }
                    }
                    entity.production.queue.push_back(std::move(parsed));
                }
            }
            if (components.HasMember("buildingUpgrades")) {
                const auto& item = components["buildingUpgrades"];
                entity.buildingUpgrades.emplace();
                if (!item.IsObject() || !item.HasMember("level") || !item["level"].IsUint())
                    throw std::runtime_error("Invalid building upgrade component");
                entity.buildingUpgrades.level = item["level"].GetUint();
            }
            if (components.HasMember("upgrades")) {
                entity.upgrades.emplace();
                const auto& item = components["upgrades"];
                if (!item.IsObject() || !item.HasMember("levels") ||
                    !item["levels"].IsObject())
                    throw std::runtime_error("Invalid upgrades component");
                for (auto upgrade = item["levels"].MemberBegin();
                     upgrade != item["levels"].MemberEnd(); ++upgrade) {
                    if (!upgrade->value.IsUint())
                        throw std::runtime_error("Invalid saved upgrade level");
                    entity.upgrades.levels[upgrade->name.GetString()] =
                        upgrade->value.GetUint();
                }
            }
            // Format 1 stores the exact authoritative component set. Definition-backed defaults
            // initialize component values, but an absent component is absent after loading.
            if (!components.HasMember("health")) entity.health.reset();
            if (!components.HasMember("vision")) entity.vision.reset();
            if (!components.HasMember("unit")) entity.unitControl.reset();
            if (!components.HasMember("gatherer")) entity.gatherer.reset();
            if (!components.HasMember("flight")) entity.flight.reset();
            if (!components.HasMember("battery")) entity.battery.reset();
            if (!components.HasMember("construction")) entity.construction.reset();
            if (!components.HasMember("combat")) entity.combat.reset();
            if (!components.HasMember("resource")) entity.resource.reset();
            if (!components.HasMember("processor")) entity.processor.reset();
            if (!components.HasMember("power")) entity.power.reset();
            if (!components.HasMember("production")) entity.production.reset();
            if (!components.HasMember("buildingUpgrades")) entity.buildingUpgrades.reset();
            if (!components.HasMember("upgrades")) entity.upgrades.reset();
            result.entities.push_back(std::move(entity));
        }
    }
    for (const Entity& entity : result.entities) {
        if (!entity.power) continue;
        for (EntityId connection : entity.power.connections) {
            const auto target = std::find_if(result.entities.begin(), result.entities.end(),
                [connection](const Entity& candidate) { return candidate.id == connection; });
            if (connection == entity.id || target == result.entities.end() || !target->power ||
                target->authority.owner != entity.authority.owner ||
                !std::binary_search(target->power.connections.begin(),
                                    target->power.connections.end(), entity.id))
                throw std::runtime_error("Invalid saved power-grid connection");
        }
    }
    return result;
}

} // namespace strategy
