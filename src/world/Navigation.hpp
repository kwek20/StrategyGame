#pragma once

#include "world/Entity.hpp"
#include "world/MapArea.hpp"
#include "world/MovementDomain.hpp"
#include "world/SpatialShape.hpp"

#include <cstdint>
#include <array>
#include <compare>
#include <map>
#include <unordered_map>
#include <vector>

namespace strategy {
class DefinitionRegistry;
class Terrain;
class World;
class WorldGenerationProgress;

struct NavigationGoalRegion {
    SpatialShape target;
    float interactionRange{0.0F};
    glm::vec2 approachOrigin{0.0F};
    EntityId targetEntity{0};
    EntityId requesterEntity{0};
};

class Navigation final {
  public:
    static constexpr float cellSize = 2.0F;
    Navigation(const Terrain& terrain, const DefinitionRegistry& definitions,
               std::uint32_t mapChunksPerSide, WorldGenerationProgress* progress = nullptr);
    void refreshTerrainHeights(const Terrain& terrain, const TerrainFoundation* cut = nullptr);
    void rebuildTerrain(const Terrain& terrain, std::uint32_t mapChunksPerSide,
                        WorldGenerationProgress* progress = nullptr);
    [[nodiscard]] std::vector<glm::vec3> findPath(
        const Terrain& terrain, const World& world, glm::vec3 start, glm::vec3 destination, float radius, EntityId ignored,
        NavigationProfile profile = {});
    [[nodiscard]] std::vector<glm::vec3> findPath(
        const Terrain& terrain, const World& world, glm::vec3 start, const NavigationGoalRegion& goal,
        float radius, EntityId ignored, NavigationProfile profile = {});
    [[nodiscard]] int cellsPerSide() const { return side_; }
    [[nodiscard]] float worldExtent() const { return map_.extent(); }
    struct PathDiagnostics {
        std::uint64_t directSearches{0};
        std::uint64_t directExpandedNodes{0};
        std::uint64_t fallbackFieldBuilds{0};
        std::uint64_t fallbackExpandedNodes{0};
        std::uint64_t fallbackCacheHits{0};
        std::uint64_t nearestFallbackSearches{0};
        std::uint64_t nearestFallbackExpandedNodes{0};
        float lastDirectMilliseconds{0.0F};
        float lastFallbackMilliseconds{0.0F};
        float lastNearestFallbackMilliseconds{0.0F};
    };
    [[nodiscard]] const PathDiagnostics& diagnostics() const { return diagnostics_; }

  private:
    MapArea map_;
    int side_{1};
    bool terrainPassable(const Terrain& terrain, std::size_t index, float radius, NavigationProfile profile) const;
    bool canStep(const Terrain& terrain, int x, int z, int nx, int nz, float radius, NavigationProfile profile) const;
    std::vector<float> heights_;
    std::vector<std::array<float, 3>> terrainMovementCosts_;
    struct OccupancyKey {
        int radiusClass{0};
        MovementDomainMask domains{0};
        bool ignoresEntityObstacles{false};
        auto operator<=>(const OccupancyKey&) const = default;
    };
    std::map<OccupancyKey, std::vector<std::uint8_t>> occupancyByProfile_;
    mutable std::map<OccupancyKey, std::vector<std::uint16_t>> terrainEdgesByProfile_;
    std::unordered_map<std::uint64_t, std::vector<float>> flowFields_;
    PathDiagnostics diagnostics_{};
    std::array<float, 3> minimumMovementCosts_{};
    std::map<EntityId, SpatialShape> obstacleShapes_;
    const DefinitionRegistry& definitions_;
    [[nodiscard]] int indexOf(int x, int z) const;
    [[nodiscard]] int gridCoordinate(float value) const;
    [[nodiscard]] glm::vec3 positionOf(int x, int z) const;
    void synchronizeObstacles(const Terrain& terrain, const World& world);
    const std::vector<std::uint8_t>& occupancy(const Terrain& terrain, const World& world, float radius,
                                               NavigationProfile profile);
    [[nodiscard]] float movementCost(std::size_t index, MovementDomainMask domains) const;
    [[nodiscard]] std::vector<glm::vec3> findDirectPath(
        const Terrain& terrain, float radius, NavigationProfile profile,
        int source, int target,
        const std::vector<std::uint8_t>& passable, std::uint64_t expansionLimit);
    [[nodiscard]] std::vector<glm::vec3> findNearestReachablePath(
        const Terrain& terrain, glm::vec3 start, glm::vec3 destination,
        float radius, NavigationProfile profile, int source,
        const std::vector<std::uint8_t>& passable);
    [[nodiscard]] std::vector<glm::vec3> pathFromGoals(
        const Terrain& terrain, const World& world, glm::vec3 start, const std::vector<int>& goals,
        glm::vec2 preferredGoal, float radius, EntityId ignored, std::uint64_t goalKey,
        NavigationProfile profile);
};
} // namespace strategy
