#include "world/Navigation.hpp"

#include "terrain/Terrain.hpp"
#include "gameplay/DefinitionRegistry.hpp"
#include "world/Collision.hpp"
#include "world/World.hpp"
#include "world/GenerationProgress.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <deque>
#include <glm/common.hpp>
#include <limits>
#include <queue>

namespace strategy {
namespace {
void mix(std::uint64_t& hash, std::uint64_t value) {
    hash ^= value + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
}
bool sameShape(const SpatialShape& left, const SpatialShape& right) {
    return left.kind == right.kind && glm::all(glm::equal(left.center, right.center)) &&
           left.radius == right.radius &&
           glm::all(glm::equal(left.halfExtents, right.halfExtents)) &&
           left.rotationDegrees == right.rotationDegrees;
}
constexpr std::array<std::array<int, 2>, 8> directions{
    {{{1, 0}}, {{-1, 0}}, {{0, 1}}, {{0, -1}}, {{1, 1}}, {{1, -1}}, {{-1, 1}}, {{-1, -1}}}};

float terrainTravelCost(const Terrain& terrain, glm::vec3 position, MovementDomain domain) {
    if (!terrain.v2Landscape())
        return terrain.movementCostAt(position.x, position.z, movementDomainBit(domain));
    const float speed = terrain.movementSpeedScaleAt(position.x, position.z, movementDomainBit(domain));
    return speed > 0 ? 1.F / speed : 0.F;
}
} // namespace

Navigation::Navigation(const Terrain& terrain, const DefinitionRegistry& definitions,
                       std::uint32_t mapChunksPerSide, WorldGenerationProgress* progress)
    : map_(mapChunksPerSide), definitions_(definitions) {
    rebuildTerrain(terrain, mapChunksPerSide, progress);
}

int Navigation::indexOf(int x, int z) const { return z * side_ + x; }
int Navigation::gridCoordinate(float value) const {
    return std::clamp(static_cast<int>((value + map_.halfExtent()) / cellSize), 0, side_ - 1);
}
glm::vec3 Navigation::positionOf(int x, int z) const {
    return {-map_.halfExtent() + (static_cast<float>(x) + 0.5F) * cellSize, 0.0F,
            -map_.halfExtent() + (static_cast<float>(z) + 0.5F) * cellSize};
}

void Navigation::refreshTerrainHeights(const Terrain& terrain, const TerrainFoundation* cut) {
    // Grading changes both physical clearance and the travel-time cost of slopes.
    occupancyByProfile_.clear();
    terrainEdgesByProfile_.clear();
    flowFields_.clear();
    const float reach = cut ? cut->outerRadius + cut->levelingBlendWidth + Terrain::spacing * 3 : 0;
    const int x0 = cut ? gridCoordinate(cut->center.x - reach) : 0;
    const int x1 = cut ? gridCoordinate(cut->center.x + reach) : side_ - 1;
    const int z0 = cut ? gridCoordinate(cut->center.z - reach) : 0;
    const int z1 = cut ? gridCoordinate(cut->center.z + reach) : side_ - 1;
    for (int z = z0; z <= z1; ++z)
        for (int x = x0; x <= x1; ++x) {
            const auto p = positionOf(x, z);
            heights_[indexOf(x, z)] = terrain.heightAt(p.x, p.z);
            if (map_.contains({p.x, p.z}, definitions_.matchRules().terrainEdgeMargin))
                for (const auto domain : movementDomains)
                    terrainMovementCosts_[indexOf(x, z)][static_cast<std::size_t>(domain)] =
                        terrainTravelCost(terrain, p, domain);
        }
    minimumMovementCosts_.fill(std::numeric_limits<float>::max());
    for (const auto& costs : terrainMovementCosts_)
        for (std::size_t domain = 0; domain < costs.size(); ++domain)
            if (costs[domain] > 0.0F)
                minimumMovementCosts_[domain] = std::min(minimumMovementCosts_[domain], costs[domain]);
    for (float& cost : minimumMovementCosts_)
        if (!std::isfinite(cost)) cost = 0.0F;
}

void Navigation::rebuildTerrain(const Terrain& terrain, std::uint32_t mapChunksPerSide,
                                WorldGenerationProgress* progress) {
    if (progress) progress->report(WorldGenerationPhase::navigation, 0.0F);
    map_ = MapArea{mapChunksPerSide};
    side_ = std::max(1, static_cast<int>(std::ceil(map_.extent() / cellSize)));
    heights_.resize(static_cast<std::size_t>(side_ * side_));
    terrainMovementCosts_.resize(static_cast<std::size_t>(side_ * side_));
    for (int z = 0; z < side_; ++z) {
        if (progress && z % 8 == 0)
            progress->report(WorldGenerationPhase::navigation,
                             static_cast<float>(z) / side_);
        for (int x = 0; x < side_; ++x) {
            const glm::vec3 position = positionOf(x, z);
            const float height = terrain.heightAt(position.x, position.z);
            heights_[indexOf(x, z)] = height;
            if (!map_.contains({position.x, position.z},
                               definitions_.matchRules().terrainEdgeMargin)) {
                // The active-map boundary is a universal barrier. Derive it from MapArea rather
                // than the maximum terrain edge so centered 10x10 and 15x15 maps behave exactly
                // like the physical edge of a 20x20 map.
                terrainMovementCosts_[indexOf(x, z)].fill(0.0F);
            } else {
                for (const auto domain : movementDomains)
                    terrainMovementCosts_[indexOf(x, z)][static_cast<std::size_t>(domain)] =
                        terrainTravelCost(terrain, position, domain);
            }
        }
    }
    minimumMovementCosts_.fill(std::numeric_limits<float>::max());
    for (const auto& costs : terrainMovementCosts_)
        for (std::size_t domain = 0; domain < costs.size(); ++domain)
            if (costs[domain] > 0.0F)
                minimumMovementCosts_[domain] = std::min(minimumMovementCosts_[domain], costs[domain]);
    for (float& cost : minimumMovementCosts_)
        if (!std::isfinite(cost)) cost = 0.0F;
    obstacleShapes_.clear();
    occupancyByProfile_.clear();
    terrainEdgesByProfile_.clear();
    flowFields_.clear();
    if (progress) progress->report(WorldGenerationPhase::navigation, 1.0F);
}

void Navigation::synchronizeObstacles(const Terrain& terrain, const World& world) {
    std::map<EntityId, SpatialShape> current;
    for (const Entity& entity : world.entities())
        if (!entity.unitControl && !entity.flight &&
            (entity.kind != EntityKind::resource || !entity.resource ||
             entity.resource.remaining > 0.0F))
            current.emplace(entity.id, spatialShape(definitions_, entity));

    std::vector<SpatialShape> dirtyShapes;
    for (const auto& [id, oldShape] : obstacleShapes_) {
        const auto found = current.find(id);
        if (found == current.end() || !sameShape(oldShape, found->second))
            dirtyShapes.push_back(oldShape);
    }
    for (const auto& [id, newShape] : current) {
        const auto found = obstacleShapes_.find(id);
        if (found == obstacleShapes_.end() || !sameShape(found->second, newShape))
            dirtyShapes.push_back(newShape);
    }
    if (dirtyShapes.empty()) return;

    for (auto& [key, occupancyGrid] : occupancyByProfile_) {
        if (key.ignoresEntityObstacles) continue;
        const float radius = static_cast<float>(key.radiusClass) / 10.0F;
        std::vector<std::uint8_t> dirty(static_cast<std::size_t>(side_ * side_), 0);
        for (const SpatialShape& changed : dirtyShapes) {
            const SpatialShape area = expanded(changed, radius + cellSize);
            const glm::vec2 bounds = axisAlignedHalfExtents(area);
            const int minX = gridCoordinate(area.center.x - bounds.x),
                      maxX = gridCoordinate(area.center.x + bounds.x),
                      minZ = gridCoordinate(area.center.y - bounds.y),
                      maxZ = gridCoordinate(area.center.y + bounds.y);
            for (int z = minZ; z <= maxZ; ++z)
                for (int x = minX; x <= maxX; ++x)
                    dirty[indexOf(x, z)] = 1;
        }
        for (std::size_t index = 0; index < dirty.size(); ++index)
            if (dirty[index])
                occupancyGrid[index] =
                    terrainPassable(terrain, index, radius, {key.domains, key.ignoresEntityObstacles}) ? 1
                                                                                              : 0;
        for (const auto& [id, obstacle] : current) {
            (void)id;
            const SpatialShape blocked = expanded(obstacle, radius);
            const glm::vec2 bounds = axisAlignedHalfExtents(blocked);
            const int minX = gridCoordinate(blocked.center.x - bounds.x - cellSize),
                      maxX = gridCoordinate(blocked.center.x + bounds.x + cellSize),
                      minZ = gridCoordinate(blocked.center.y - bounds.y - cellSize),
                      maxZ = gridCoordinate(blocked.center.y + bounds.y + cellSize);
            for (int z = minZ; z <= maxZ; ++z)
                for (int x = minX; x <= maxX; ++x) {
                    const int index = indexOf(x, z);
                    if (!dirty[index]) continue;
                    const glm::vec3 position = positionOf(x, z);
                    if (signedDistance(blocked, {position.x, position.z}) < 0.0F)
                        occupancyGrid[index] = 0;
                }
        }
    }
    obstacleShapes_ = std::move(current);
    flowFields_.clear();
}

const std::vector<std::uint8_t>& Navigation::occupancy(const Terrain& terrain, const World& world, float radius,
                                                       NavigationProfile profile) {
    synchronizeObstacles(terrain, world);
    const OccupancyKey key{static_cast<int>(std::round(radius * 10.0F)), profile.domains,
                           profile.ignoresEntityObstacles};
    if (const auto found = occupancyByProfile_.find(key); found != occupancyByProfile_.end())
        return found->second;
    std::vector<std::uint8_t> result(terrainMovementCosts_.size(), 0);
    for (std::size_t index = 0; index < result.size(); ++index)
        result[index] = terrainPassable(terrain, index, radius, profile) ? 1 : 0;
    if (profile.ignoresEntityObstacles)
        return occupancyByProfile_.emplace(key, std::move(result)).first->second;
    for (const Entity& entity : world.entities()) {
        if (entity.flight || entity.unitControl ||
            (entity.kind == EntityKind::resource && entity.resource &&
             entity.resource.remaining <= 0.0F))
            continue;
        const SpatialShape blocked = expanded(spatialShape(definitions_, entity), radius);
        const glm::vec2 bounds = axisAlignedHalfExtents(blocked);
        const int minimumX = gridCoordinate(blocked.center.x - bounds.x - cellSize),
                  maximumX = gridCoordinate(blocked.center.x + bounds.x + cellSize),
                  minimumZ = gridCoordinate(blocked.center.y - bounds.y - cellSize),
                  maximumZ = gridCoordinate(blocked.center.y + bounds.y + cellSize);
        for (int z = minimumZ; z <= maximumZ; ++z)
            for (int x = minimumX; x <= maximumX; ++x) {
                const glm::vec3 position = positionOf(x, z);
                if (signedDistance(blocked, {position.x, position.z}) < 0.0F)
                    result[indexOf(x, z)] = 0;
            }
    }
    return occupancyByProfile_.emplace(key, std::move(result)).first->second;
}

bool Navigation::terrainPassable(const Terrain& terrain, std::size_t index, float radius, NavigationProfile profile) const {
    if (movementCost(index, profile.domains) <= 0)
        return false;
    if (!terrain.v2Landscape() || hasMovementDomain(profile.domains, MovementDomain::air) ||
        !hasMovementDomain(profile.domains, MovementDomain::land))
        return true;
    const auto p = positionOf(static_cast<int>(index) % side_, static_cast<int>(index) / side_);
    return terrain.permitsMovementSegment({p.x, p.z}, {p.x, p.z}, radius, profile.domains);
}

bool Navigation::canStep(
    const Terrain& terrain, int x, int z, int nx, int nz, float radius, NavigationProfile profile) const {
    if (!terrain.v2Landscape() || hasMovementDomain(profile.domains, MovementDomain::air) ||
        !hasMovementDomain(profile.domains, MovementDomain::land))
        return true;
    const auto a = positionOf(x, z), b = positionOf(nx, nz);
    const OccupancyKey key{static_cast<int>(std::round(radius * 10.0F)), profile.domains,
                           profile.ignoresEntityObstacles};
    auto& edges = terrainEdgesByProfile_[key];
    if (edges.empty()) edges.resize(static_cast<std::size_t>(side_ * side_));
    const auto direction = std::find(directions.begin(), directions.end(),
                                     std::array<int, 2>{nx - x, nz - z});
    const auto bit = static_cast<unsigned>(direction - directions.begin());
    auto& flags = edges[indexOf(x, z)];
    if (!(flags & (1U << (bit + 8)))) {
        const bool allowed = terrain.permitsMovementSegment(
            {a.x, a.z}, {b.x, b.z}, radius, profile.domains);
        flags |= static_cast<std::uint16_t>((1U << (bit + 8)) | (allowed ? 1U << bit : 0));
        const auto reverse = std::find(directions.begin(), directions.end(),
                                      std::array<int, 2>{x - nx, z - nz});
        const auto reverseBit = static_cast<unsigned>(reverse - directions.begin());
        edges[indexOf(nx, nz)] |= static_cast<std::uint16_t>(
            (1U << (reverseBit + 8)) | (allowed ? 1U << reverseBit : 0));
    }
    return (flags & (1U << bit)) != 0;
}

float Navigation::movementCost(std::size_t index, MovementDomainMask domains) const {
    float result = std::numeric_limits<float>::max();
    for (const MovementDomain domain : movementDomains) {
        if (!hasMovementDomain(domains, domain)) continue;
        const float cost = terrainMovementCosts_[index][static_cast<std::size_t>(domain)];
        if (cost > 0.0F) result = std::min(result, cost);
    }
    return result == std::numeric_limits<float>::max() ? 0.0F : result;
}

std::vector<glm::vec3> Navigation::findDirectPath(
    const Terrain& terrain, float radius, NavigationProfile profile,
    int source, int target, const std::vector<std::uint8_t>& passable,
    std::uint64_t expansionLimit) {
    const auto started = std::chrono::steady_clock::now();
    ++diagnostics_.directSearches;
    const auto lowerBound = [&] {
        float result = std::numeric_limits<float>::max();
        for (const MovementDomain domain : movementDomains)
            if (hasMovementDomain(profile.domains, domain))
                result = std::min(result, minimumMovementCosts_[static_cast<std::size_t>(domain)]);
        return std::isfinite(result) ? result : 0.0F;
    }();
    const auto heuristic = [&](int node) {
        const int dx = std::abs(node % side_ - target % side_);
        const int dz = std::abs(node / side_ - target / side_);
        const int diagonal = std::min(dx, dz);
        return lowerBound * (static_cast<float>(diagonal) * 1.4142F +
                             static_cast<float>(std::max(dx, dz) - diagonal));
    };
    const auto edgeCost = [&](int from, int to, bool diagonal) {
        const float rise = terrain.v2Landscape()
            ? 0.0F
            : std::abs(heights_[from] - heights_[to]) * Terrain::gameplaySlopeFactor;
        const float traversal = (movementCost(from, profile.domains) +
                                 movementCost(to, profile.domains)) * 0.5F;
        return (diagonal ? 1.4142F : 1.0F) * traversal + rise * 0.15F;
    };
    struct Open { float estimate; float cost; int node; bool operator<(const Open& other) const {
        if (estimate != other.estimate) return estimate > other.estimate;
        if (cost != other.cost) return cost > other.cost;
        return node > other.node;
    }};
    const auto size = static_cast<std::size_t>(side_ * side_);
    std::priority_queue<Open> open;
    std::vector<float> costs(size, std::numeric_limits<float>::max());
    std::vector<int> previous(size, -1);
    costs[source] = 0.0F;
    open.push({heuristic(source), 0.0F, source});
    std::uint64_t expandedNodes = 0;
    while (!open.empty() && expandedNodes < expansionLimit) {
        const Open item = open.top(); open.pop();
        if (item.cost != costs[item.node]) continue;
        ++expandedNodes;
        ++diagnostics_.directExpandedNodes;
        if (item.node == target) break;
        const int x = item.node % side_, z = item.node / side_;
        for (const auto& direction : directions) {
            const int nx = x + direction[0], nz = z + direction[1];
            if (nx < 0 || nz < 0 || nx >= side_ || nz >= side_) continue;
            const int next = indexOf(nx, nz);
            if (!passable[next] || !canStep(terrain, x, z, nx, nz, radius, profile)) continue;
            if (direction[0] && direction[1] &&
                (!passable[indexOf(x + direction[0], z)] ||
                 !passable[indexOf(x, z + direction[1])])) continue;
            const float candidate = item.cost + edgeCost(item.node, next, direction[0] && direction[1]);
            if (candidate < costs[next]) {
                costs[next] = candidate;
                previous[next] = item.node;
                open.push({candidate + heuristic(next), candidate, next});
            }
        }
    }
    if (!std::isfinite(costs[target])) {
        diagnostics_.lastDirectMilliseconds = std::chrono::duration<float, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return {};
    }
    std::vector<int> reversed;
    for (int node = target; node != source; node = previous[node]) {
        if (node < 0) return {};
        reversed.push_back(node);
    }
    std::vector<glm::vec3> path;
    path.reserve(reversed.size() + 1);
    for (auto it = reversed.rbegin(); it != reversed.rend(); ++it)
        path.push_back(positionOf(*it % side_, *it / side_));
    if (path.empty()) {
        diagnostics_.lastDirectMilliseconds = std::chrono::duration<float, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        return {positionOf(source % side_, source / side_)};
    }
    diagnostics_.lastDirectMilliseconds = std::chrono::duration<float, std::milli>(
        std::chrono::steady_clock::now() - started).count();
    return path;
}

std::vector<glm::vec3> Navigation::findNearestReachablePath(
    const Terrain& terrain, glm::vec3 start, glm::vec3 destination,
    float radius, NavigationProfile profile, int source,
    const std::vector<std::uint8_t>& passable) {
    const auto started = std::chrono::steady_clock::now();
    ++diagnostics_.nearestFallbackSearches;
    struct Candidate { int node; float distanceSquared; float towardStart; };
    std::vector<Candidate> candidates;
    const int targetX = gridCoordinate(destination.x), targetZ = gridCoordinate(destination.z);
    constexpr int candidateRadius = 16;
    for (int dz = -candidateRadius; dz <= candidateRadius; ++dz)
        for (int dx = -candidateRadius; dx <= candidateRadius; ++dx) {
            const int x = targetX + dx, z = targetZ + dz;
            if (x < 0 || z < 0 || x >= side_ || z >= side_) continue;
            const int node = indexOf(x, z);
            if (!passable[node]) continue;
            const auto position = positionOf(x, z);
            const glm::vec2 offset{position.x - destination.x, position.z - destination.z};
            const glm::vec2 towardStart{start.x - destination.x, start.z - destination.z};
            candidates.push_back({node, glm::dot(offset, offset), -glm::dot(offset, towardStart)});
        }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.distanceSquared != b.distanceSquared) return a.distanceSquared < b.distanceSquared;
        if (a.towardStart != b.towardStart) return a.towardStart < b.towardStart;
        return a.node < b.node;
    });
    const auto expandedBefore = diagnostics_.directExpandedNodes;
    std::vector<glm::vec3> path;
    constexpr std::uint64_t totalExpansionLimit = 2048;
    constexpr std::uint64_t perCandidateLimit = 256;
    for (const auto& candidate : candidates) {
        if (diagnostics_.directExpandedNodes - expandedBefore >= totalExpansionLimit) break;
        path = findDirectPath(terrain, radius, profile, source, candidate.node, passable,
            std::min(perCandidateLimit, totalExpansionLimit - (diagnostics_.directExpandedNodes - expandedBefore)));
        if (!path.empty()) break;
    }
    diagnostics_.nearestFallbackExpandedNodes += diagnostics_.directExpandedNodes - expandedBefore;
    if (path.empty()) path = {start};
    if (!path.empty() && !terrain.permitsMovementSegment(
            {start.x, start.z}, {path.front().x, path.front().z}, radius, profile.domains)) {
        const auto centre = positionOf(gridCoordinate(start.x), gridCoordinate(start.z));
        if (!terrain.permitsMovementSegment({start.x, start.z}, {centre.x, centre.z}, radius, profile.domains))
            path.clear();
        else path.insert(path.begin(), centre);
    }
    diagnostics_.lastNearestFallbackMilliseconds = std::chrono::duration<float, std::milli>(
        std::chrono::steady_clock::now() - started).count();
    return path;
}

std::vector<glm::vec3> Navigation::findPath(
    const Terrain& terrain, const World& world, glm::vec3 start, glm::vec3 destination, float radius, EntityId ignored,
    NavigationProfile profile) {
    const int target = indexOf(gridCoordinate(destination.x), gridCoordinate(destination.z));
    const auto& cached = occupancy(terrain, world, radius, profile);
    const int source = indexOf(gridCoordinate(start.x), gridCoordinate(start.z));
    std::vector<std::uint8_t> passable = cached;
    if (profile.avoidMobileUnits && !profile.ignoresEntityObstacles)
        for (const auto& other : world.entities()) {
            if (other.id == ignored || other.flight || !other.unitControl) continue;
            const auto shape = spatialShape(definitions_, other);
            const auto bounds = axisAlignedHalfExtents(expanded(shape, radius + .2F));
            const int minX = gridCoordinate(shape.center.x - bounds.x), maxX = gridCoordinate(shape.center.x + bounds.x);
            const int minZ = gridCoordinate(shape.center.y - bounds.y), maxZ = gridCoordinate(shape.center.y + bounds.y);
            for (int z = minZ; z <= maxZ; ++z)
                for (int x = minX; x <= maxX; ++x) {
                    const auto p = positionOf(x, z);
                    if (overlaps(SpatialShape{FootprintShape::circle, {p.x, p.z}, radius + .2F}, shape))
                        passable[indexOf(x, z)] = 0;
                }
        }
    passable[source] = 1;
    const SpatialShape actorAtDestination{FootprintShape::circle,
                                          {destination.x, destination.z}, radius,
                                          glm::vec2{radius}, 0.0F};
    const bool preciseDestinationValid =
        cached[target] != 0 && map_.contains({destination.x, destination.z}, radius) &&
        terrain.permitsMovementSegment({destination.x, destination.z},
                                         {destination.x, destination.z}, radius, profile.domains) &&
        (profile.ignoresEntityObstacles ||
         !overlapsObject(world, definitions_, actorAtDestination, ignored));
    std::vector<glm::vec3> direct;
    if (passable[target])
        direct = findDirectPath(terrain, radius, profile, source, target, passable, 4096);
    if (!direct.empty()) {
        const auto last = direct.back();
        if (preciseDestinationValid && terrain.permitsMovementSegment(
                {last.x, last.z}, {destination.x, destination.z}, radius, profile.domains))
            direct.push_back(destination);
        return direct;
    }

    auto result = findNearestReachablePath(terrain, start, destination, radius, profile, source, passable);
    return result;
}

std::vector<glm::vec3> Navigation::findPath(
    const Terrain& terrain, const World& world, glm::vec3 start, const NavigationGoalRegion& goal,
    float radius, EntityId ignored, NavigationProfile profile) {
    const auto& passable = occupancy(terrain, world, radius, profile);
    const SpatialShape actorBoundary = expanded(
        goal.target, radius + std::max(0.0F, goal.interactionRange * 0.5F));
    const float outerDistance = radius + std::max(0.0F, goal.interactionRange) + cellSize * 0.75F;
    std::vector<int> goals;
    for (int z = 0; z < side_; ++z)
        for (int x = 0; x < side_; ++x) {
            const int index = indexOf(x, z);
            if (!passable[index]) continue;
            const glm::vec3 position = positionOf(x, z);
            const float distance = signedDistance(goal.target, {position.x, position.z});
            if (distance >= radius && distance <= outerDistance) goals.push_back(index);
        }
    if (goals.empty()) return {};
    const glm::vec2 nearestBoundary = closestBoundaryPoint(actorBoundary, goal.approachOrigin);
    std::stable_sort(goals.begin(), goals.end(), [&](int left, int right) {
        const glm::vec3 leftPosition = positionOf(left % side_, left / side_);
        const glm::vec3 rightPosition = positionOf(right % side_, right / side_);
        const glm::vec2 leftOffset = glm::vec2{leftPosition.x, leftPosition.z} - nearestBoundary;
        const glm::vec2 rightOffset = glm::vec2{rightPosition.x, rightPosition.z} - nearestBoundary;
        const float leftDistance = glm::dot(leftOffset, leftOffset);
        const float rightDistance = glm::dot(rightOffset, rightOffset);
        return leftDistance == rightDistance ? left < right : leftDistance < rightDistance;
    });
    // Stable nearby slots keep groups from selecting one identical access point without
    // introducing authoritative reservation state.
    const std::size_t nearbySlots = std::min<std::size_t>(goals.size(), 8);
    const std::size_t slot = goal.requesterEntity == 0
                                 ? 0
                                 : static_cast<std::size_t>(goal.requesterEntity % nearbySlots);
    const glm::vec3 slotPosition = positionOf(goals[slot] % side_, goals[slot] / side_);
    const glm::vec2 preferred = closestBoundaryPoint(
        actorBoundary, {slotPosition.x, slotPosition.z});
    std::uint64_t goalKey = goal.targetEntity;
    mix(goalKey, std::bit_cast<std::uint32_t>(goal.target.center.x));
    mix(goalKey, std::bit_cast<std::uint32_t>(goal.target.center.y));
    mix(goalKey, std::bit_cast<std::uint32_t>(goal.target.rotationDegrees));
    mix(goalKey, std::bit_cast<std::uint32_t>(goal.interactionRange));
    mix(goalKey, static_cast<std::uint64_t>(gridCoordinate(preferred.x)));
    mix(goalKey, static_cast<std::uint64_t>(gridCoordinate(preferred.y)));
    auto result = pathFromGoals(terrain, world, start, goals, preferred, radius, ignored, goalKey,
                                profile);
    const SpatialShape actorAtPreferred{
        FootprintShape::circle, preferred, radius, glm::vec2{radius}, 0.0F};
    if (!result.empty() && map_.contains(preferred, radius) &&
        terrain.permitsMovementSegment({result.back().x, result.back().z}, preferred,
                                         radius, profile.domains) &&
        (profile.ignoresEntityObstacles ||
         !overlapsObject(world, definitions_, actorAtPreferred, ignored))) {
        result.push_back({preferred.x, 0.0F, preferred.y});
    }
    return result;
}

std::vector<glm::vec3> Navigation::pathFromGoals(
    const Terrain& terrain, const World& world, glm::vec3 start, const std::vector<int>& goals,
    glm::vec2 preferredGoal, float radius, EntityId ignored, std::uint64_t goalKey,
    NavigationProfile profile) {
    const auto started = std::chrono::steady_clock::now();
    const auto recordTime = [&] {
        diagnostics_.lastFallbackMilliseconds = std::chrono::duration<float, std::milli>(
            std::chrono::steady_clock::now() - started).count();
    };
    (void)ignored;
    const auto& cached = occupancy(terrain, world, radius, profile);
    std::vector<std::uint8_t> passable = cached;
    const int sx = gridCoordinate(start.x), sz = gridCoordinate(start.z), source = indexOf(sx, sz);
    if (profile.avoidMobileUnits && !profile.ignoresEntityObstacles)
        for (const auto& other : world.entities()) {
            if (other.id == ignored || other.flight || !other.unitControl) continue;
            const auto shape = spatialShape(definitions_, other);
            const auto bounds = axisAlignedHalfExtents(expanded(shape, radius + .2F));
            const int minX = gridCoordinate(shape.center.x - bounds.x), maxX = gridCoordinate(shape.center.x + bounds.x);
            const int minZ = gridCoordinate(shape.center.y - bounds.y), maxZ = gridCoordinate(shape.center.y + bounds.y);
            for (int z = minZ; z <= maxZ; ++z)
                for (int x = minX; x <= maxX; ++x) {
                    const auto p = positionOf(x, z);
                    if (overlaps(SpatialShape{FootprintShape::circle, {p.x, p.z}, radius + .2F}, shape))
                        passable[indexOf(x, z)] = 0;
                }
        }
    passable[source] = 1;
    mix(goalKey, static_cast<std::uint64_t>(static_cast<int>(std::round(radius * 10.0F))));
    mix(goalKey, profile.ignoresEntityObstacles ? 1U : 0U);
    mix(goalKey, profile.domains);
    const bool v2 = terrain.v2Landscape().has_value();
    const auto edgeCost = [&](int from, int to, bool diagonal) {
        const float rise = v2 ? 0.F : std::abs(heights_[from] - heights_[to]) * Terrain::gameplaySlopeFactor;
        const float traversal = (movementCost(from, profile.domains) + movementCost(to, profile.domains)) * .5F;
        return (diagonal ? 1.4142F : 1.F) * traversal + rise * .15F;
    };
    std::unordered_map<std::uint64_t, std::vector<float>> trafficFlow;
    auto& fields = profile.avoidMobileUnits ? trafficFlow : flowFields_;
    auto flow = fields.find(goalKey);
    if (flow == fields.end()) {
        ++diagnostics_.fallbackFieldBuilds;
        if (fields.size() >= 64) fields.clear();
        struct Open { float cost; int node; bool operator<(const Open& other) const {
            return cost == other.cost ? node > other.node : cost > other.cost; } };
        std::priority_queue<Open> open;
        std::vector<float> costs(static_cast<std::size_t>(side_ * side_),
                                 std::numeric_limits<float>::max());
        for (const int goal : goals) {
            if (!passable[goal]) continue;
            const glm::vec3 position = positionOf(goal % side_, goal / side_);
            const float preference = glm::length(glm::vec2{position.x, position.z} - preferredGoal) /
                                     (map_.extent() + 1.0F);
            costs[goal] = preference;
            open.push({preference, goal});
        }
        while (!open.empty()) {
            const Open item = open.top(); open.pop();
            if (item.cost != costs[item.node]) continue;
            ++diagnostics_.fallbackExpandedNodes;
            const int x = item.node % side_, z = item.node / side_;
            for (const auto& direction : directions) {
                const int nx = x + direction[0], nz = z + direction[1];
                if (nx < 0 || nz < 0 || nx >= side_ || nz >= side_ || !passable[indexOf(nx, nz)] ||
                    !canStep(terrain, x, z, nx, nz, radius, profile))
                    continue;
                if (direction[0] && direction[1] &&
                    (!passable[indexOf(x + direction[0], z)] || !passable[indexOf(x, z + direction[1])])) continue;
                const int next = indexOf(nx, nz);
                const float nextCost = item.cost + edgeCost(item.node, next, direction[0] && direction[1]);
                if (nextCost < costs[next]) { costs[next] = nextCost; open.push({nextCost, next}); }
            }
        }
        flow = fields.emplace(goalKey, std::move(costs)).first;
    } else ++diagnostics_.fallbackCacheHits;
    if (!std::isfinite(flow->second[source])) {
        recordTime();
        return {};
    }
    if (std::find(goals.begin(), goals.end(), source) != goals.end()) {
        recordTime();
        return {positionOf(sx, sz)};
    }
    std::vector<glm::vec3> path;
    int current = source;
    for (int step = 0; step < side_ * side_; ++step) {
        if (std::find(goals.begin(), goals.end(), current) != goals.end()) break;
        const int x = current % side_, z = current / side_;
        int best = current; float bestCost = flow->second[current];
        float bestTravelCost = std::numeric_limits<float>::max();
        for (const auto& direction : directions) {
            const int nx = x + direction[0], nz = z + direction[1];
            if (nx < 0 || nz < 0 || nx >= side_ || nz >= side_ || !passable[indexOf(nx, nz)] ||
                !canStep(terrain, x, z, nx, nz, radius, profile))
                continue;
            if (direction[0] && direction[1] &&
                (!passable[indexOf(x + direction[0], z)] || !passable[indexOf(x, z + direction[1])])) continue;
            const int candidate = indexOf(nx, nz);
            if (v2) {
                const float travel = flow->second[candidate] + edgeCost(current, candidate, direction[0] && direction[1]);
                if (flow->second[candidate] < flow->second[current] && travel < bestTravelCost) {
                    bestTravelCost = travel;
                    best = candidate;
                }
            } else if (flow->second[candidate] < bestCost) {
                bestCost = flow->second[candidate]; best = candidate;
            }
        }
        if (best == current) {
            recordTime();
            return {};
        }
        current = best;
        path.push_back(positionOf(current % side_, current / side_));
    }
    if (!path.empty() && !terrain.permitsMovementSegment(
            {start.x, start.z}, {path.front().x, path.front().z}, radius, profile.domains)) {
        const auto centre = positionOf(sx, sz);
        if (!terrain.permitsMovementSegment(
                {start.x, start.z}, {centre.x, centre.z}, radius, profile.domains))
            { recordTime(); return {}; }
        path.insert(path.begin(), centre);
    }
    recordTime();
    return path;
}
} // namespace strategy
