#pragma once

#include "gameplay/GameplayCatalogue.hpp"
#include "players/PlayerRegistry.hpp"
#include "simulation/BuildingPlacementPlan.hpp"
#include "simulation/Command.hpp"
#include "simulation/CombatShotEvent.hpp"
#include "simulation/PlacementEvent.hpp"
#include "simulation/OrderFeedback.hpp"
#include "simulation/PowerEvent.hpp"
#include "simulation/PowerGridSystem.hpp"
#include "simulation/ResourceEvent.hpp"
#include "terrain/Terrain.hpp"
#include "terrain/TerrainPlacementCache.hpp"
#include "world/Navigation.hpp"
#include "world/Vegetation.hpp"
#include "world/World.hpp"
#include "world/WorldGeneration.hpp"

#include <cstdint>
#include <deque>
#include <glm/vec2.hpp>
#include <map>
#include <vector>

namespace strategy {

class WorldGenerationProgress;

class GameSession final {
  public:
    static constexpr double fixedTickSeconds = 1.0 / 30.0;

    explicit GameSession(const DefinitionRegistry& definitions,
                         std::uint32_t terrainSeed,
                         std::string playerOneCountry = "spain",
                         std::string playerTwoCountry = "japan",
                         std::string playerOneSpecialization = "unassigned",
                         std::string playerTwoSpecialization = "unassigned",
                         std::uint32_t mapChunksPerSide = Terrain::chunksPerSide,
                         float startingResourcesScale = 1.0F,
                         float resourceAbundanceScale = 1.0F,
                         TerrainLayoutId terrainLayout = TerrainLayoutId{"continental"},
                         WorldGenerationProgress* generationProgress = nullptr,
                         TerrainMode terrainMode = TerrainMode::v1);

    GameSession(const GameSession&) = delete;
    GameSession& operator=(const GameSession&) = delete;
    GameSession(GameSession&&) = default;

    void update(double elapsedSeconds);
    void advanceTicks(std::uint32_t count = 1);
    bool submit(PlayerCommand command);
    [[nodiscard]] BuildingPlacementPlan
    planBuildingPlacement(PlayerId player,
                          const PlaceBuildingCommand& intent,
                          TerrainPlacementCache* previewCache = nullptr,
                          bool checkOccupancy = true) const;
    [[nodiscard]] std::uint32_t upgradeLevel(PlayerId player, EntityId researcher,
                                             const std::string& upgradeId) const;
    [[nodiscard]] SatelliteCoverage satelliteCoverage(PlayerId player) const;
    void replaceWorld(std::vector<Entity> entities,
                      std::uint32_t terrainSeed,
                      std::vector<TerrainFoundation> foundations = {},
                      std::uint32_t mapChunksPerSide = Terrain::chunksPerSide,
                      TerrainLayoutId terrainLayout = TerrainLayoutId{"continental"},
                      TerrainMode terrainMode = TerrainMode::v1,
                      std::uint32_t repairLevel = 0,
                      WorldGenerationProgress* generationProgress = nullptr);
    void restorePlayerProgress(PlayerId player,
                               std::map<std::string, float> resources,
                               VisibilityGrid visibility,
                               std::vector<LastKnownEntity> intelligence = {},
                               std::map<std::string, std::uint32_t> researchedUpgrades = {});

    [[nodiscard]] World& world() {
        return world_;
    }
    [[nodiscard]] const World& world() const {
        return world_;
    }
    [[nodiscard]] const VegetationField& vegetation() const { return vegetation_; }
    [[nodiscard]] const ResourceLayout& resourceLayout() const { return resourceLayout_; }
    [[nodiscard]] const Terrain& terrain() const { return terrain_; }
    [[nodiscard]] const Navigation::PathDiagnostics& navigationDiagnostics() const {
        return navigation_.diagnostics();
    }
    [[nodiscard]] const PlayerRegistry& players() const {
        return players_;
    }
    [[nodiscard]] PlayerRegistry& players() { return players_; }
    [[nodiscard]] std::uint64_t tick() const {
        return tick_;
    }
    [[nodiscard]] std::uint32_t terrainSeed() const {
        return terrainSeed_;
    }
    [[nodiscard]] std::uint32_t mapChunksPerSide() const { return mapChunksPerSide_; }
    [[nodiscard]] TerrainLayoutId terrainLayout() const { return terrainLayout_; }
    [[nodiscard]] const std::vector<glm::vec2>& startingAnchors() const {
        return startingAnchors_;
    }
    [[nodiscard]] std::uint64_t stateChecksum() const;
    [[nodiscard]] bool canStartRecipe(PlayerId player, EntityId producer, RecipeId recipe) const;
    [[nodiscard]] std::vector<std::string> missingBuildingUpgrades(PlayerId player, const std::string& building) const;
    [[nodiscard]] bool canStartUpgrade(PlayerId player, EntityId researcher,
                                       const std::string& upgrade) const;
    [[nodiscard]] std::vector<ResourceEvent> consumeResourceEvents() {
        auto result = std::move(resourceEvents_);
        resourceEvents_.clear();
        return result;
    }
    [[nodiscard]] std::vector<PowerEvent> consumePowerEvents() {
        auto result = std::move(powerEvents_);
        powerEvents_.clear();
        return result;
    }
    [[nodiscard]] std::vector<CombatShotEvent> consumeCombatShots() {
        auto result=std::move(combatShots_); combatShots_.clear(); return result;
    }
    [[nodiscard]] std::vector<PlacementEvent> consumePlacementEvents() {
        auto result = std::move(placementEvents_);
        placementEvents_.clear();
        return result;
    }
    [[nodiscard]] std::vector<OrderFeedback> consumeOrderFeedback() {
        auto result = std::move(orderFeedback_);
        orderFeedback_.clear();
        return result;
    }

  private:
    PlayerRegistry players_;
    const DefinitionRegistry& gameplay_;
    World world_;
    VegetationField vegetation_;
    // Transient generation diagnostics. This is derived data and is not saved or checksummed.
    ResourceLayout resourceLayout_;
    std::deque<PlayerCommand> commands_;
    std::map<PlayerId, std::uint64_t> lastSequence_;
    std::uint64_t tick_{0};
    std::uint32_t terrainSeed_{0};
    TerrainLayoutId terrainLayout_{"continental"};
    double accumulator_{0.0};
    Terrain terrain_;
    std::uint32_t mapChunksPerSide_{15};
    Navigation navigation_;
    float resourceAbundanceScale_{1.0F};
    std::vector<glm::vec2> startingAnchors_;
    std::vector<ResourceEvent> resourceEvents_;
    std::vector<PowerEvent> powerEvents_;
    std::vector<PlacementEvent> placementEvents_;
    std::vector<CombatShotEvent> combatShots_;
    std::vector<OrderFeedback> orderFeedback_;
    PowerGridSystem powerGridSystem_;

    void simulateTick();
    bool orderMove(Entity& entity, glm::vec3 destination, bool exactArrival = false,
                   std::optional<std::vector<glm::vec3>> preparedPath = std::nullopt);
    void updateAttack(Entity& entity, std::vector<EntityId>& destroyed);
    void fireWeapon(Entity& entity, Entity* target, std::vector<EntityId>& destroyed);
    bool seekFiringPosition(Entity& entity, const Entity& target, float range);
    void apply(const PlayerCommand& command);
    void orderConstruction(Entity& builder, Entity& building, bool queued);
    void beginRecharge(Entity& entity);
    void finishRecharge(Entity& entity);
    void stopUnit(Entity& entity, bool clearOrders = true);
    OrderOutcome issueTacticalOrder(Entity& entity, TacticalOrder order, bool queued);
    bool beginTacticalOrder(Entity& entity, const TacticalOrder& order,
                           std::optional<std::vector<glm::vec3>> preparedPath = std::nullopt);
    std::vector<glm::vec3> planMovePath(const Entity&, glm::vec3 destination, bool exactArrival);
    void updateTacticalOrder(Entity& entity, std::vector<EntityId>& destroyed);
    [[nodiscard]] Entity* nextResourceNode(const Entity& depletedNode);
    void updateExploration();
    [[nodiscard]] float stat(const Entity& entity, GameplayStat stat) const;
    void initializeEntity(Entity& entity);
};

} // namespace strategy
