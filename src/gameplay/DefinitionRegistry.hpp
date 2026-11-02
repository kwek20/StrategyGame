#pragma once

#include "world/Entity.hpp"
#include "terrain/Terrain.hpp"

#include <filesystem>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace strategy {

struct EntityArchetypeTag;
struct BuildingArchetypeTag;
struct ResourceArchetypeTag;
struct ResourceFieldTag;
struct ResourceTag;
struct WeaponTag;
struct PowerDeviceTag;
struct RecipeTag;
struct ConversionTag;
using UnitArchetypeId = DefinitionId<EntityArchetypeTag>;
using BuildingArchetypeId = DefinitionId<EntityArchetypeTag>;
using ResourceArchetypeId = DefinitionId<EntityArchetypeTag>;
using ResourceFieldId = DefinitionId<ResourceFieldTag>;
using ResourceId = DefinitionId<ResourceTag>;
using WeaponId = DefinitionId<WeaponTag>;
using PowerDeviceId = DefinitionId<PowerDeviceTag>;
using RecipeId = DefinitionId<RecipeTag>;
using ConversionId = DefinitionId<ConversionTag>;
struct PresentationTag;
using PresentationId = DefinitionId<PresentationTag>;

enum class GameplayStat {
    health,
    movementSpeed,
    sightRange,
    attackDamage,
    attackRange,
    attackCooldown,
    gatherRate,
    carryCapacity,
    trainingTime,
    productionSpeed,
    upgradeTime,
    researchTime,
    productionUpgradeAmount,
    maximumProductionUpgrades
};

enum class ModifierOperation { add, multiply, overrideValue, minimum, maximum };

struct ModifierTarget {
    std::string entity, producer;
    std::vector<std::string> tags, producerTags, productTags;
    std::vector<std::string> weaponTags, recipeTags, resourceTypes, powerDeviceTags;
};

struct GameplayModifier {
    std::string id;
    GameplayStat stat;
    ModifierTarget target;
    ModifierOperation operation;
    float value;
    std::int32_t priority{100};
};

struct RuntimeModifierLayers {
    std::vector<GameplayModifier> permanentUpgrades;
    std::vector<GameplayModifier> producingBuildingUpgrades;
    std::vector<GameplayModifier> temporaryEffects;
    std::vector<GameplayModifier> powerState;
};

enum class SatelliteCoverage { none, lowResolution, highResolution };

struct UpgradeDefinition {
    std::string id, researchRecipe, nameKey, icon, exclusiveGroup, descriptionKey;
    std::uint32_t maximumLevel{1};
    bool affectsProducer{false};
    SatelliteCoverage satelliteCoverage{SatelliteCoverage::none};
    std::vector<std::string> prerequisites, allowedResearchers;
    std::vector<GameplayModifier> modifiers;
};

enum class ResourceStorageKind { cargo, stockpile, network };

enum class ResourceCategory { raw, processed, strategic, infrastructure };

struct ResourceDefinition {
    std::string id, nameKey, icon;
    std::unordered_set<std::string> tags;
    ResourceStorageKind storage{ResourceStorageKind::stockpile};
    ResourceCategory category{ResourceCategory::processed};
    bool enabled{true};
};

struct ResourceConversionDefinition {
    std::string id;
    BuildingArchetypeId processor;
    ResourceId input;
    ResourceId output;
    float outputPerInput{1.0F};
    float requiredPower{0.0F};
    std::int32_t priority{100};
};

struct WeaponDefinition {
    std::string id, damageType;
    std::unordered_set<std::string> tags;
    float damage{0.0F};
    float range{0.0F};
    std::uint32_t cooldownTicks{1};
    float accuracy{1.0F};
    float muzzleHeight{0.9F}, muzzleForward{0.0F};
    float turretTurnRateDegrees{0.F}, turretPitchRateDegrees{60.F};
    float minimumPitchDegrees{-10.F}, maximumPitchDegrees{30.F};
    float pitchPivotForward{0.F}, muzzleSide{0.F};
    std::unordered_set<std::string> validTargets;
};

struct PowerDeviceDefinition {
    std::string id;
    std::unordered_set<std::string> tags;
    float production{0.0F}, consumption{0.0F}, storage{0.0F};
    float connectionRange{0.0F}, transferLimit{0.0F}, chargePerTick{0.0F};
    float storageChargePerTick{0.0F}, storageDischargePerTick{0.0F};
    std::uint32_t maximumConnections{0};
    std::uint32_t chargingSlots{0};
    PowerPriority priority{PowerPriority::medium};
};

enum class RecipeProductKind { unit, building, resource };

struct RecipeProduct {
    RecipeProductKind kind{RecipeProductKind::unit};
    std::string id;
    std::uint32_t amount{1};
};

struct RecipeDefinition {
    std::string id, producer;
    RecipeProduct product;
    std::unordered_map<std::string, float> cost;
    std::unordered_set<std::string> tags;
    std::uint32_t durationTicks{1};
    float constructionPower{0.0F};
    float workStep{1.0F};
    float dronePowerPerStep{1.0F};
};

struct CountryDefinition {
    std::string id, nameKey, specializationId{"unassigned"};
};

struct MovementDefinition {
    std::string type{"ground"};
    float speed{0.0F};
    float turnRateDegrees{0.0F};
    float reverseSpeedScale{0.6F};
    float acceleration{8.0F};
    float braking{16.0F};
    float coastingDeceleration{10.0F};
    MovementDomainMask domains{movementDomainBit(MovementDomain::land)};
    bool ignoresEntityObstacles{false};
};

struct BatteryDefinition {
    float capacity{0.0F}, movementDrainPerSecond{0.0F}, reserveThreshold{0.0F};
};

struct RepairDefinition {
    float healthPerTick{0.0F};
    float batteryPerTick{0.0F};
};

struct ResourceFieldGenerationDefinition {
    std::string stream;
    std::vector<TerrainBiomeId> preferredBiomes;
    float minimumMoisture{0.0F}, maximumMoisture{1.0F};
    float regionScale{90.0F};
    float fieldsPerSquareChunk{0.05F};
    float minimumFieldRadius{3.0F}, maximumFieldRadius{9.0F};
    std::vector<ResourceArchetypeId> startingNodes, expansionNodes;
    std::uint32_t placementAttemptsPerField{80};
    float minimumNodeSpacing{2.5F};
    float minimumFieldSeparation{10.0F};
    float localCapacityRadius{18.0F}, maximumLocalCapacity{2000.0F};
    float minimumExpansionTravelCost{65.0F};
    float minimumAccessRatio{0.75F}, accessCostTolerance{12.0F};
    std::uint32_t maximumLayoutAttempts{8};
    bool contested{false};
    TerrainTagMask requiredTerrainTags{terrainTagBit(TerrainTag::land)};
    TerrainTagMask forbiddenTerrainTags{0};
    float minimumHeight{-1.0F}, maximumHeight{-1.0F}, maximumSlope{-1.0F};
};

struct EntityArchetype {
    std::string id;
    std::string nameKey, presentation;
    std::string descriptionKey;
    std::vector<std::string> requiredUpgrades;
    EntityKind kind{EntityKind::decoration};
    float collisionRadius{1.0F};
    float bodyHeight{2.0F};
    float interactionMargin{0.0F}, spawnClearance{0.0F};
    std::unordered_map<std::string, float> interactionRanges;
    std::uint32_t spawnCandidateCount{0};
    std::string resourceType, upgradeTo;
    float resourceCapacity{0.0F};
    float rawProductionPerTick{0.0F};
    bool visionHeightBonus{true};
    float processorCapacity{0.0F}; // zero means unlimited
    MovementDefinition movement;
    std::optional<BatteryDefinition> battery;
    std::optional<RepairDefinition> repair;
    std::optional<TerrainFootprint> footprint;
    TerrainPlacementProfile placement;
    std::optional<PowerDeviceId> powerDevice;
    std::vector<WeaponId> weapons;
    std::unordered_set<std::string> tags, components;
    std::unordered_map<GameplayStat, float> stats;
    std::vector<std::string> availableUpgrades;
};

struct StartingEntityDefinition {
    std::string archetype, nameKey;
    glm::vec3 position{0.0F};
    bool gatheringEnabled{true};
};

struct VegetationGenerationDefinition {
    std::string archetype;
    std::string stream;
    std::string spacingGroup;
    float coverage{0.0F};
    float densityScale{1.0F};
    float clustersPerChunk{0.0F};
    std::uint32_t minimumInstancesPerCluster{1};
    std::uint32_t maximumInstancesPerCluster{1};
    float minimumClusterRadius{0.0F};
    float maximumClusterRadius{0.0F};
    float minimumMoisture{0.0F};
    float maximumMoisture{1.0F};
    float minimumHeight{0.0F};
    float maximumHeight{1.0F};
    std::vector<TerrainBiomeId> allowedBiomes;
    std::vector<TerrainSurfaceId> allowedSurfaces;
    TerrainTagMask requiredTerrainTags{0};
    TerrainTagMask forbiddenTerrainTags{0};
    float maximumSlopeDegrees{90.0F};
    float minimumSpacing{0.0F};
    float minimumScale{1.0F};
    float maximumScale{1.0F};
};

struct MatchRulesDefinition {
    std::vector<StartingEntityDefinition> playerOne, playerTwo;
    std::vector<std::string> buildPalette, generatedResourceFields;
    std::string trainingUpgradeProduct;
    std::uint32_t unitLimit{100};
    std::map<std::string, float> startingResources;
    float minimumOpponentSeparationNormalized{0.5F};
    float terrainEdgeMargin{0.0F}, minimumResourceHeight{0.0F}, maximumResourceHeight{1.0F};
    float maximumResourceSlope{0.0F}, baseExclusionRadius{0.0F};
    float foliageDensityMultiplier{1.0F};
    float aggressivePursuitRangeMultiplier{2.0F};
    std::uint32_t combatAcquisitionIntervalTicks{6};
    std::vector<VegetationGenerationDefinition> vegetation;
};

using UnitDefinition = EntityArchetype;
using BuildingDefinition = EntityArchetype;
using ResourceNodeDefinition = EntityArchetype;

struct ResourceNodeVariant {
    ResourceArchetypeId node;
    ResourceArchetypeId terrainV2Node;
};

struct ResourceFringeDefinition {
    std::vector<EntityArchetypeId> variants;
    float chance{}, minimumDistance{}, maximumDistance{}, minimumScale{}, maximumScale{};
    std::uint32_t maximumPieces{};
    float connectionSpacing{}, connectionWidth{}, maximumConnectionLength{};
};

struct ResourceFieldDefinition {
    std::string id;
    ResourceId resourceType;
    std::vector<ResourceNodeVariant> variants;
    ResourceFieldGenerationDefinition generation;
    // Optional spatial composition; the field inventory fixes supply, not harvest-target count.
    std::vector<ResourceArchetypeId> terrainV2HarvestNodes;
    ResourceFringeDefinition decorativeFringe;
    float terrainV2MinimumRadius{0}, terrainV2MaximumRadius{0};
    float terrainV2NodeSpacing{0};
    float terrainV2DirectionalBias{0};
    [[nodiscard]] float maximumRadiusForNode(ResourceArchetypeId id) const;
};

class DefinitionRegistry final {
  public:
    DefinitionRegistry(
        const std::filesystem::path& units = "assets/gameplay/units.json",
        const std::filesystem::path& buildings = "assets/gameplay/buildings.json",
        const std::filesystem::path& resourceNodes = "assets/gameplay/resource_nodes.json",
        const std::filesystem::path& resources = "assets/gameplay/resources.json",
        const std::filesystem::path& weapons = "assets/gameplay/weapons.json",
        const std::filesystem::path& powerDevices = "assets/gameplay/power.json",
        const std::filesystem::path& recipes = "assets/gameplay/recipes.json",
        const std::filesystem::path& countries = "assets/gameplay/countries.json",
        const std::filesystem::path& specializations = "assets/gameplay/specializations.json",
        const std::filesystem::path& presentations = "assets/entities.json",
        const std::filesystem::path& localization = "assets/text/en_us.json",
        const std::filesystem::path& textures = "assets/textures",
        const std::filesystem::path& rules = "assets/gameplay/rules.json",
        const std::filesystem::path& upgrades = "assets/gameplay/upgrades.json",
        const std::filesystem::path& conversions = "assets/gameplay/conversions.json",
        const std::filesystem::path& decorations = "assets/gameplay/decorations.json",
        const std::filesystem::path& resourceFields = "assets/gameplay/resource_fields.json");

    [[nodiscard]] float resolve(GameplayStat stat,
                                const std::string& country,
                                const std::string& specialization,
                                const std::string& entity,
                                const std::string& producer = {},
                                const RuntimeModifierLayers& layers = {},
                                ResourceId resource = {}) const;
    [[nodiscard]] float productionDuration(const std::string& country,
                                           const std::string& specialization,
                                           const std::string& producer,
                                           const std::string& product,
                                           float producerMultiplier = 1.0F,
                                           const RuntimeModifierLayers& layers = {}) const;
    [[nodiscard]] bool canTrain(const std::string& producer, const std::string& product) const;
    [[nodiscard]] const EntityArchetype* archetype(const std::string& entity) const;
    [[nodiscard]] const EntityArchetype* archetype(EntityArchetypeId entity) const { return archetype(entity.value); }
    [[nodiscard]] const UnitDefinition* unit(UnitArchetypeId id) const;
    [[nodiscard]] const BuildingDefinition* building(BuildingArchetypeId id) const;
    [[nodiscard]] const ResourceNodeDefinition* resource(ResourceArchetypeId id) const;
    [[nodiscard]] const ResourceFieldDefinition* resourceField(ResourceFieldId id) const;
    [[nodiscard]] const ResourceFieldDefinition*
    resourceFieldForNode(ResourceArchetypeId id) const;
    [[nodiscard]] const ResourceDefinition* resourceType(ResourceId id) const;
    [[nodiscard]] std::vector<const ResourceDefinition*> enabledResources() const;
    [[nodiscard]] const WeaponDefinition* weapon(WeaponId id) const;
    [[nodiscard]] const PowerDeviceDefinition* powerDevice(PowerDeviceId id) const;
    [[nodiscard]] const RecipeDefinition* recipe(RecipeId id) const;
    [[nodiscard]] const ResourceConversionDefinition* conversion(ConversionId id) const;
    [[nodiscard]] const ResourceConversionDefinition*
    conversionFor(BuildingArchetypeId processor, ResourceId input) const;
    [[nodiscard]] bool acceptsResource(BuildingArchetypeId processor, ResourceId input) const;
    [[nodiscard]] std::vector<const ResourceConversionDefinition*>
    conversionsForProcessor(BuildingArchetypeId processor) const;
    [[nodiscard]] const RecipeDefinition*
    productionRecipe(const std::string& producer, const std::string& product) const;
    [[nodiscard]] std::vector<const RecipeDefinition*> recipesForProducer(const std::string& producer) const;
    [[nodiscard]] std::vector<const UpgradeDefinition*> upgradesForResearcher(const std::string& researcher) const;
    [[nodiscard]] const std::vector<CountryDefinition>& countries() const {
        return countryList_;
    }
    [[nodiscard]] const MatchRulesDefinition& matchRules() const {
        return matchRules_;
    }
    [[nodiscard]] const UpgradeDefinition* upgrade(const std::string& id) const;
    [[nodiscard]] const std::string& presentationIcon(PresentationId id) const;
    [[nodiscard]] const std::unordered_map<std::string, UpgradeDefinition>& upgrades() const {
        return upgrades_;
    }
    [[nodiscard]] float collisionRadius(const std::string& entity) const;
    void initializeEntity(Entity& entity) const;
    [[nodiscard]] bool permitsDirectControl(const Entity& entity) const;
    [[nodiscard]] bool producesUnits(const Entity& entity) const;

  private:
    std::unordered_map<std::string, EntityArchetype> entities_;
    std::unordered_set<std::string> unitIds_, buildingIds_, resourceIds_;
    std::unordered_map<std::string, ResourceFieldDefinition> resourceFields_;
    std::unordered_map<std::string, ResourceDefinition> resourceTypes_;
    std::vector<std::string> resourceOrder_;
    std::unordered_map<std::string, WeaponDefinition> weapons_;
    std::unordered_map<std::string, PowerDeviceDefinition> powerDevices_;
    std::unordered_map<std::string, std::string> presentationIcons_;
    std::unordered_map<std::string, RecipeDefinition> recipes_;
    std::unordered_map<std::string, ResourceConversionDefinition> conversions_;
    std::vector<CountryDefinition> countryList_;
    std::unordered_map<std::string, std::vector<GameplayModifier>> countries_, specializations_;
    std::unordered_set<std::string> modifierIds_;
    std::unordered_set<std::string> presentationIds_, localizationKeys_;
    std::filesystem::path textureRoot_;
    MatchRulesDefinition matchRules_;
    std::unordered_map<std::string, UpgradeDefinition> upgrades_;

    void loadArchetypes(const std::filesystem::path&, const char* collection, EntityKind);
    void loadResources(const std::filesystem::path&);
    void loadResourceFields(const std::filesystem::path&);
    void loadWeapons(const std::filesystem::path&);
    void loadPowerDevices(const std::filesystem::path&);
    void loadRecipes(const std::filesystem::path&);
    void loadConversions(const std::filesystem::path&);
    void loadReferenceKeys(const std::filesystem::path&, const std::filesystem::path&);
    void loadRules(const std::filesystem::path&);
    void loadUpgrades(const std::filesystem::path&);
    void validateReferences() const;
    static GameplayStat parseStat(const std::string&);
    static ModifierOperation parseOperation(const std::string&);
    [[nodiscard]] bool matches(const GameplayModifier&,
                               const EntityArchetype&,
                               const EntityArchetype*,
                               const WeaponDefinition* = nullptr,
                               const RecipeDefinition* = nullptr,
                               const ResourceDefinition* = nullptr,
                               const PowerDeviceDefinition* = nullptr) const;
};

} // namespace strategy
