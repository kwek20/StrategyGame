#pragma once

#include "assets/IconAtlas.hpp"
#include "assets/ParticleEffectDefinitions.hpp"
#include "assets/ResourceManager.hpp"
#include "diagnostics/FrameProfiler.hpp"
#include "persistence/GameConfig.hpp"
#include "players/Player.hpp"
#include "render/CameraView.hpp"
#include "render/FontRenderer.hpp"
#include "render/MaterialManager.hpp"
#include "render/ParticleRenderer.hpp"
#include "render/RenderCommandQueue.hpp"
#include "render/RenderGraph.hpp"
#include "render/ResourceNodePresentation.hpp"
#include "render/ResourceSiteTexture.hpp"
#include "render/RmlUiManager.hpp"
#include "render/ShaderManager.hpp"
#include "render/TerrainBackdrop.hpp"
#include "render/VegetationRenderCache.hpp"
#include "terrain/Terrain.hpp"
#include "world/Entity.hpp"
#include "world/MapArea.hpp"

#include <SDL3/SDL_events.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <glm/vec3.hpp>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace strategy {
struct FormationSlot;

class RtsCamera;
class UiRenderer;
class Logger;
class World;
class VegetationField;
class DefinitionRegistry;
class ParticleSystem;
struct ParticleEmitterDesc;
struct EntityHudModel;
struct OrderMarker;
struct ResourceLayout;

class Renderer final {
  public:
    explicit Renderer(Logger* logger = nullptr, std::function<void()> keepResponsive = {});
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void beginFrame(int width, int height);
    void beginProfileFrame();
    void recordProfile(const std::string& name, double milliseconds);
    std::vector<ProfileMetric> profileMetrics() const {
        return profiler_.snapshot();
    }
    void endFrame();
    [[nodiscard]] RmlUiScreenHandle pushUiScreen(RmlUiScreenDefinition definition);
    void setUiScale(float scale);
    void removeUiScreen(RmlUiScreenHandle handle);
    void activateUiScreen(RmlUiScreenHandle handle);
    void handleUiEvent(const SDL_Event& event);
    void focusUi(int direction);
    void activateFocusedUiItem();
    [[nodiscard]] std::string focusedUiId() const;
    [[nodiscard]] std::optional<std::string> takeUiAction();
    [[nodiscard]] bool pointerOverUi() const;
    void setUiControls(std::vector<std::string> focusOrder,
                       std::vector<std::string> actionIds);
    [[nodiscard]] std::optional<RmlUiRect> uiBounds(const std::string& id) const;
    void setUiText(const std::string& id, const std::string& text);
    void resetUiScroll(const std::string& id);
    void setUiValue(const std::string& id, const std::string& value);
    [[nodiscard]] std::string uiValue(const std::string& id) const;
    void setUiAttribute(const std::string& id, const std::string& name, const std::string& value);
    void setUiProperty(const std::string& id, const std::string& name, const std::string& value);
    void drawRmlUi();
    void drawMenuBackground(float pan) const;
    void drawScreenFade(float opacity) const;
    void drawLoadingScreen(float progress, const std::string& status) const;
    void finishLoadingScreen();
    void drawTerrain(const CameraView& camera,
                     const Player* player = nullptr,
                     bool terrainDebug = false,
                     int waterDebugMode = 0) const;
    void prepareResourceSites(const World& world) const;
    void beginResourceSitePreparation(const World& world);
    bool advanceResourceSitePreparation();
    float resourceSitePreparationProgress() const {
        return resourceSites_.preparationProgress();
    }
    void beginPresentationFence();
    bool presentationFenceReady();
    void cancelPresentationPreparation();
    std::size_t resourceSiteUploadedTiles() const {
        return resourceSites_.uploadedTiles();
    }
    const VegetationCacheStats& resourceNodeCacheStats() const {
        return resourceNodeCache_.stats();
    }
    void drawWorld(const World& world,
                   const CameraView& camera,
                   const Player* player = nullptr,
                   bool powerOverlayVisible = false,
                   const TerrainFoundation* placementPlane = nullptr) const;
    // Entity-only preview: never updates world resource presentation or persistent caches.
    void drawPlacementGhost(const Entity& ghost,
                            const CameraView& camera,
                            const TerrainFoundation* plane = nullptr) const;
    void drawBuildingPlacementPreview(glm::vec2 center,
                                      const TerrainFootprint& footprint,
                                      const TerrainPlacementProfile& profile,
                                      const TerrainPlacementResult& result,
                                      bool valid,
                                      const CameraView& camera) const;
    void drawVegetation(const VegetationField& vegetation,
                        const CameraView& camera,
                        const Player* player = nullptr) const;
    [[nodiscard]] const VegetationCacheStats& vegetationCacheStats() const {
        return vegetationCache_.stats();
    }
    [[nodiscard]] ParticleEmitterHandle emitParticle(const ParticleEmitterDesc& description);
    [[nodiscard]] ParticleEffectHandle particleEffect(ParticleEffectId id) const {
        return particleEffects_.handle(std::move(id));
    }
    void stopParticle(ParticleEmitterHandle emitter, bool removeParticles = false);
    void setParticleEmitterTransform(ParticleEmitterHandle emitter,
                                     glm::vec3 position,
                                     glm::vec3 direction);
    void updateParticles(float deltaSeconds);
    void drawParticles(const CameraView& camera) const;
    void showShotTrace(glm::vec3 origin, glm::vec3 destination);
    void showWeaponFire(EntityId actor,glm::vec3 origin,glm::vec3 destination);
    void drawWeaponReticle(bool ready,float reload) const;
    void clearParticles();
    void drawPowerPriorityMarkers(const World& world, const CameraView& camera, PlayerId owner) const;
    void drawUnitFormationPreview(const std::vector<FormationSlot>& slots, const CameraView& camera) const;
    void drawPowerRanges(const World& world, const CameraView& camera, PlayerId owner) const;
    void drawPowerPlacementConnection(const CameraView& camera,
                                      const Entity& placementPreview,
                                      const Entity& endpoint,
                                      const Entity& rangeAnchor) const;
    void drawPowerDebugHud(const World& world, PlayerId owner, glm::vec3 worldPosition) const;
    void drawDebugHud(const RtsCamera& camera, std::size_t entityCount) const;
    void drawDetailedDebugHud(const CameraView& camera,
                              const Entity* entity,
                              const Player* player,
                              std::uint32_t seed,
                              std::uint64_t tick,
                              std::size_t entityCount,
                              const std::string& navigationDiagnostics) const;
    void drawVisionRanges(const CameraView& camera, const Entity* entity) const;
    void drawResourceFieldDebug(const ResourceLayout& layout, const CameraView& camera) const;
    void drawTerrainDebugHud(glm::vec3 worldPosition, const ResourceLayout& resources) const;
    void drawWaterDebugHud(glm::vec3 worldPosition, int mode) const;
    void drawStrategyHud(const World& world,
                         EntityId selected,
                         const Player* player,
                         const RmlUiRect& minimap) const;
    void drawCrosshair() const;
    void drawSelectionBox(const glm::vec2& start, const glm::vec2& end) const;
    [[nodiscard]] std::vector<EntityId> unitsInScreenRectangle(const glm::vec2& start,
                                                               const glm::vec2& end,
                                                               const World& world,
                                                               const CameraView& camera,
                                                               PlayerId owner) const;
    void drawOrderMarkers(const std::vector<OrderMarker>& markers, const CameraView& camera) const;
    [[nodiscard]] glm::vec3 screenToTerrain(float pixelX,
                                            float pixelY,
                                            const CameraView& camera,
                                            const Terrain* authoritativeTerrain = nullptr) const;
    [[nodiscard]] EntityId pickEntity(float pixelX,
                                      float pixelY,
                                      const World& world,
                                      const CameraView& camera,
                                      const Player* player = nullptr,
                                      bool currentlyVisibleOnly = false) const;
    void drawEntityOutline(const World& world,
                           EntityId entity,
                           const CameraView& camera,
                           const Player* player = nullptr) const;
    [[nodiscard]] CameraView constrainThirdPersonCamera(const CameraView& desired,
                                                        const World& world,
                                                        EntityId followed,
                                                        std::optional<glm::vec3> anchor=std::nullopt) const;
    [[nodiscard]] float aspectRatio() const {
        return static_cast<float>(viewportWidth_) / static_cast<float>(viewportHeight_);
    }
    [[nodiscard]] int viewportWidth() const {
        return viewportWidth_;
    }
    [[nodiscard]] int viewportHeight() const {
        return viewportHeight_;
    }
    void regenerateTerrain(std::uint32_t seed,
                           std::uint32_t chunksPerSide = Terrain::chunksPerSide,
                           TerrainLayoutId layout = TerrainLayoutId{"continental"},
                           TerrainMode mode = TerrainMode::v1,
                           std::uint32_t repairLevel = 0);
    // Copies CPU-generated terrain and schedules bounded render-thread uploads.
    void stageGeneratedTerrain(const Terrain& terrain,
                               std::uint32_t seed,
                               std::uint32_t chunksPerSide,
                               const std::vector<TerrainFoundation>& foundations = {});
    [[nodiscard]] float terrainUploadProgress() const;
    [[nodiscard]] bool terrainUploadFinished() const {
        return pendingInitialTerrainUploads_.empty();
    }
    void cancelTerrainUpload() {
        pendingInitialTerrainUploads_.clear();
        initialTerrainUploadCount_ = 0;
    }
    void setTerrainFoundations(const std::vector<TerrainFoundation>& foundations);
    // A bounded texture overrides only terrain vertex presentation; authoritative terrain/caches
    // stay intact.
    void setPlacementTerrainPreview(const TerrainFoundation* cut);
    std::size_t placementSurfaceUploads() const {
        return placementSurfaceUploads_;
    }
    void flushTerrainUpdates();
    [[nodiscard]] std::size_t foundationMeshUploadCount() const {
        return foundationMeshUploads_;
    }
    [[nodiscard]] std::size_t foundationMeshCount() const {
        return foundationMeshes_.size();
    }
    void preloadAssetGroup(const std::string& group);
    [[nodiscard]] AssetLoadProgress assetProgress(const std::string& group);
    [[nodiscard]] TextureHandle requestTexture(const std::string& key) const;
    void bindTexture(TextureHandle handle, std::uint32_t unit = 0) const;
    [[nodiscard]] ResourceState textureState(TextureHandle handle) const;
    void setFramesPerSecond(float fps) {
        framesPerSecond_ = fps;
    }
    [[nodiscard]] float terrainHeightAt(float worldX, float worldZ) const;
    [[nodiscard]] FootprintFit
    fitTerrainFootprint(float worldX, float worldZ, float radius, float maximumSlopeDegrees) const {
        return terrain_.fitFootprint(worldX, worldZ, radius, maximumSlopeDegrees);
    }
    [[nodiscard]] FootprintFit
    fitTerrainFootprint(float worldX, float worldZ, const TerrainFootprint& footprint) const {
        return terrain_.fitFootprint(worldX, worldZ, footprint);
    }
    [[nodiscard]] TerrainPlacementResult
    evaluateTerrainPlacement(float worldX,
                             float worldZ,
                             const TerrainFootprint& footprint,
                             TerrainPlacementProfile profile) const {
        return terrain_.evaluatePlacement(worldX, worldZ, footprint, profile);
    }
    [[nodiscard]] std::size_t loadedModelCount() const {
        return resources_.modelCount();
    }

  private:
    struct FoundationMesh {
        std::uint32_t vao{0};
        std::uint32_t vbo{0};
        std::uint32_t ebo{0};
        std::uint32_t indexCount{0};
        EntityId sourceEntity{0};
        glm::vec3 center{0.0F};
        glm::vec2 halfExtents{0.0F};
        float rotationDegrees{0.0F};
        bool visible{true};
        bool scaffold{false};
        float progress{1};
        TerrainFoundation geometry;
    };

    struct TerrainChunk {
        std::uint32_t vao{0};
        std::uint32_t vbo{0};
        std::array<std::uint32_t, 3> ebos{0, 0, 0};
        std::array<std::uint32_t, 3> indexCounts{0, 0, 0};
        glm::vec3 center{0.0F};
        float radius{0.0F};
    };

    ShaderManager shaders_;
    ParticleEffectCatalogue particleEffects_;
    std::unique_ptr<ParticleSystem> particleSystem_;
    std::unique_ptr<ParticleRenderer> particleRenderer_;
    struct ShotTrace {
        glm::vec3 origin{}, destination{};
        float remaining{.12F};
    };
    std::vector<ShotTrace> shotTraces_;
    std::map<EntityId,float> weaponRecoils_;
    [[nodiscard]] std::vector<ModelPartPose> weaponPose(const Entity&,const EntityDefinition*,const glm::mat4& hull) const;
    void drawShotTraces(const CameraView& camera) const;
    MaterialManager materials_;
    ShaderHandle program_;
    ShaderHandle waterProgram_;
    ShaderHandle modelProgram_;
    ShaderHandle outlineProgram_;
    ShaderHandle hudProgram_;
    ShaderHandle powerOverlayProgram_;
    ModelShaderBindings modelBindings_;
    ModelShaderBindings outlineBindings_;
    MaterialHandle worldMaterial_;
    MaterialHandle rememberedMaterial_;
    MaterialHandle outlineMaterial_;
    std::uint32_t hudVao_{0};
    std::uint32_t hudVbo_{0};
    std::uint32_t explorationTexture_{0};
    mutable int explorationTextureSide_{};
    mutable float visibilityTextureExtent_{672.0F};
    void updateExplorationTexture(const Player& player) const;
    Terrain terrain_{Terrain::DeferredInitialization{}};
    std::uint32_t terrainSeed_{0x5EED1234U};
    std::uint32_t activeTerrainChunksPerSide_{Terrain::chunksPerSide};
    std::vector<TerrainFoundation> terrainFoundations_;
    ResourceManager resources_;
    IconAtlas iconAtlas_;
    FontRenderer font_;
    std::vector<TerrainChunk> terrainChunks_;
    TerrainBackdrop terrainBackdrop_;
    std::vector<FoundationMesh> foundationMeshes_;
    std::size_t foundationMeshUploads_{};
    std::optional<TerrainFoundation> placementSurfaceCut_;
    std::uint64_t placementSurfaceRevision_{};
    std::uint32_t placementSurfaceTexture_{};
    glm::ivec2 placementSurfaceOrigin_{};
    glm::ivec2 placementSurfaceSize_{};
    glm::ivec2 placementSurfaceCapacity_{};
    std::vector<float> placementScratchHeights_;
    std::vector<glm::vec4> placementScratchPixels_;
    std::size_t placementSurfaceUploads_{};
    std::vector<std::pair<int, int>> pendingTerrainChunkUploads_;
    std::vector<std::pair<int, int>> pendingInitialTerrainUploads_;
    std::size_t initialTerrainUploadCount_{0};
    int viewportWidth_{1};
    int viewportHeight_{1};
    float framesPerSecond_{0.0F};
    std::unique_ptr<RmlUiManager> rmlUi_;
    std::unique_ptr<UiRenderer> uiRenderer_;
    Logger* logger_{nullptr};
    mutable std::vector<TextDraw> pendingText_;
    mutable FrameProfiler profiler_;
    mutable RenderCommandQueue commandQueue_;
    mutable RenderGraph renderGraph_;
    mutable VegetationRenderCache vegetationCache_;
    mutable VegetationRenderCache resourceNodeCache_;
    mutable ResourceNodePresentation resourceNodePresentation_;
    struct PlacementPreviewMesh {
        bool initialized{}, valid{};
        std::uint64_t terrainRevision{};
        glm::vec2 center{};
        TerrainFootprint footprint;
        TerrainPlacementProfile profile;
        FootprintFit fit;
        std::shared_ptr<const surface_geometry::PlacementGeometry> geometry;
        std::array<std::uint32_t, 3> buffers{};
        std::array<std::size_t, 3> counts{};
    };
    mutable PlacementPreviewMesh placementPreview_;

    std::vector<ResourceSiteSource> resourceSiteSources(const World& world) const;
    void* presentationFence_{};
    mutable ResourceSiteTexture resourceSites_;
    std::chrono::steady_clock::time_point lastSlowFrameLog_{};
    mutable std::unordered_map<std::string, ModelHandle> modelHandles_;
    mutable std::array<TextureHandle, 5> terrainTextures_{};
    mutable TextureHandle foundationTexture_{};
    mutable TextureHandle iconAtlasTexture_{};
    mutable float displayedLoadingProgress_{0.0F};
    mutable bool loadingProgressInitialized_{false};
    mutable RmlUiScreenHandle loadingScreen_{};
    mutable std::chrono::steady_clock::time_point lastLoadingProgressUpdate_{};
    std::unordered_map<std::string, AssetPreloadSet> preloadGroups_;
    [[nodiscard]] ModelHandle modelHandle(const std::string& archetype) const;
    [[nodiscard]] float activeWorldExtent() const {
        return activeMapArea().extent();
    }
    [[nodiscard]] MapArea activeMapArea() const {
        return MapArea{activeTerrainChunksPerSide_};
    }
    [[nodiscard]] glm::vec2 worldFogRange() const {
        const float near = terrain_.mode() == TerrainMode::v2
                               ? std::max(220.0F, activeWorldExtent() * 0.6F)
                               : 140.0F;
        return {near, near * 2.0F};
    }
    void drawEntityModels(std::span<const Entity> entities,
                          const CameraView& camera,
                          const Player* player,
                          bool powerOverlayVisible,
                          const TerrainFoundation* plane) const;
    void flushModelCommands(const CameraView& camera) const;
    void drawPowerCables(const World& world, const CameraView& camera, const Player* player,
                         bool powerOverlayVisible) const;
    void bindTerrainTextures() const;
    void ensureTerrainChunks();
    void drawIcon(const std::string& id,
                  float left,
                  float top,
                  float right,
                  float bottom,
                  const glm::vec3& tint = {1.0F, 1.0F, 1.0F}) const;
    void refreshModelShaderBindings();
    void uploadTerrainChunk(int chunkX, int chunkZ);
    void drawWater(const CameraView& camera, const Player* player, int debugMode) const;
    void syncFoundationMeshes();
    void syncScaffoldMeshes();
    void drawText(const std::string& text,
                  float x,
                  float y,
                  float scale,
                  const glm::vec3& color = {0.95F, 0.98F, 0.82F}) const;
    void drawDiagnosticPanel(const std::vector<std::string>& lines,
                             glm::vec3 accent, float preferredWidth) const;
};

} // namespace strategy
