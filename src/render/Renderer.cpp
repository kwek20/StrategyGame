#include "simulation/UnitFormation.hpp"
#include "render/Renderer.hpp"

#include "diagnostics/Logger.hpp"
#include "game/RtsCamera.hpp"
#include "gameplay/DefinitionRegistry.hpp"
#include "localization/Text.hpp"
#include "particles/ParticleSystem.hpp"
#include "render/RenderPass.hpp"
#include "render/RmlUiManager.hpp"
#include "render/ScaffoldGeometry.hpp"
#include "render/UiRenderer.hpp"
#include "terrain/FoundationOrientation.hpp"
#include "terrain/SurfaceGeometry.hpp"
#include "ui/EntityHudModel.hpp"
#include "ui/OrderOverlay.hpp"
#include "world/PowerPlacement.hpp"
#include "world/Vegetation.hpp"
#include "world/World.hpp"
#include "world/WorldGeneration.hpp"

#include <SDL3/SDL.h>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <set>
#include <tuple>
#include <glad/glad.h>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace strategy {
namespace {

struct TerrainVertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec3 color;
    glm::vec4 materialWeights{0.0F};
    float traversalClass{0.0F};
    float waterSurfaceHeight{0.0F};
    float waterCoverage{0.0F};
    glm::vec2 waterFlow{0.0F};
    float generatedWaterSurfaceHeight{0.0F};
    float generatedWaterCoverage{0.0F};
};

bool visibleSphere(const glm::mat4& viewProjection, glm::vec3 center, float radius) {
    const auto rows = glm::transpose(viewProjection);
    for (int axis = 0; axis < 3; ++axis)
        for (float sign : {-1.0F, 1.0F}) {
            const glm::vec4 plane = rows[3] + sign * rows[axis];
            if (glm::dot(plane, glm::vec4(center, 1)) < -radius * glm::length(glm::vec3(plane)))
                return false;
        }
    return true;
}

void GLAPIENTRY openGlDebugMessage(GLenum,
                                   GLenum type,
                                   GLuint id,
                                   GLenum severity,
                                   GLsizei,
                                   const GLchar* message,
                                   const void* userData) {
    if (id == 131185) // Common informational NVIDIA buffer message.
        return;
    auto* logger = static_cast<Logger*>(const_cast<void*>(userData));
    if (!logger)
        return;
    static std::unordered_map<std::string, std::uint64_t> occurrences;
    const std::string key = std::to_string(id) + ":" + message;
    const std::uint64_t count = ++occurrences[key];
    if (count > 3 && count != 10 && count != 100 && count % 1000 != 0)
        return;
    const LogLevel level = severity == GL_DEBUG_SEVERITY_HIGH     ? LogLevel::error
                           : severity == GL_DEBUG_SEVERITY_MEDIUM ? LogLevel::warning
                                                                  : LogLevel::debug;
    std::string state;
    if (level == LogLevel::error) {
        GLint program = 0;
        GLint vertexArray = 0;
        GLint arrayBuffer = 0;
        GLint elementBuffer = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vertexArray);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &arrayBuffer);
        // In a core profile the element-buffer binding belongs to a VAO. Querying it
        // while VAO 0 is active can itself generate GL_INVALID_OPERATION on NVIDIA.
        if (vertexArray != 0)
            glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &elementBuffer);
        state = " state(program=" + std::to_string(program) +
                " vao=" + std::to_string(vertexArray) +
                " arrayBuffer=" + std::to_string(arrayBuffer) +
                " elementBuffer=" + std::to_string(elementBuffer) + ")";
    }
    logger->log(level,
                "opengl",
                std::string("id=") + std::to_string(id) + " type=" + std::to_string(type) +
                    " occurrences=" + std::to_string(count) + " " + message + state);
}

ShaderHandle createTerrainProgram(ShaderManager& shaders) {
    return shaders.loadFiles(
        "terrain", "assets/shaders/terrain.vert", "assets/shaders/terrain.frag");
}

ShaderHandle createWaterProgram(ShaderManager& shaders) {
    return shaders.loadFiles("water", "assets/shaders/water.vert", "assets/shaders/water.frag");
}

ShaderHandle createModelProgram(ShaderManager& shaders) {
    return shaders.loadFiles("model", "assets/shaders/model.vert", "assets/shaders/model.frag");
}

ShaderHandle createOutlineProgram(ShaderManager& shaders) {
    return shaders.loadFiles(
        "outline", "assets/shaders/outline.vert", "assets/shaders/outline.frag");
}

ShaderHandle createHudProgram(ShaderManager& shaders) {
    return shaders.loadFiles("hud", "assets/shaders/hud.vert", "assets/shaders/hud.frag");
}

ShaderHandle createPowerOverlayProgram(ShaderManager& shaders) {
    return shaders.loadFiles(
        "power_overlay", "assets/shaders/power_overlay.vert", "assets/shaders/power_overlay.frag");
}

void appendHudRectangle(std::vector<glm::vec2>& vertices,
                        float left,
                        float top,
                        float right,
                        float bottom,
                        int width,
                        int height) {
    const auto ndc = [width, height](float x, float y) {
        return glm::vec2{x / static_cast<float>(width) * 2.0F - 1.0F,
                         1.0F - y / static_cast<float>(height) * 2.0F};
    };
    const glm::vec2 topLeft = ndc(left, top);
    const glm::vec2 topRight = ndc(right, top);
    const glm::vec2 bottomLeft = ndc(left, bottom);
    const glm::vec2 bottomRight = ndc(right, bottom);
    vertices.insert(vertices.end(),
                    {topLeft, bottomLeft, topRight, topRight, bottomLeft, bottomRight});
}

void appendHudLine(std::vector<glm::vec2>& vertices,
                   glm::vec2 start,
                   glm::vec2 end,
                   float thickness,
                   int width,
                   int height) {
    const glm::vec2 direction = end - start;
    const float length = glm::length(direction);
    if (length <= 0.001F)
        return;
    const glm::vec2 normal{-direction.y / length * thickness * 0.5F,
                           direction.x / length * thickness * 0.5F};
    const auto ndc = [width, height](glm::vec2 point) {
        return glm::vec2{point.x / static_cast<float>(width) * 2.0F - 1.0F,
                         1.0F - point.y / static_cast<float>(height) * 2.0F};
    };
    const glm::vec2 a = ndc(start + normal), b = ndc(start - normal);
    const glm::vec2 c = ndc(end + normal), d = ndc(end - normal);
    vertices.insert(vertices.end(), {a, b, c, c, b, d});
}

bool clipScreenLine(glm::vec2& start, glm::vec2& end, float width, float height) {
    const glm::vec2 delta = end - start;
    float first = 0.0F, last = 1.0F;
    const auto clip = [&](float p, float q) {
        if (std::abs(p) <= 0.0001F)
            return q >= 0.0F;
        const float ratio = q / p;
        if (p < 0.0F) {
            if (ratio > last)
                return false;
            first = std::max(first, ratio);
        } else {
            if (ratio < first)
                return false;
            last = std::min(last, ratio);
        }
        return true;
    };
    if (!clip(-delta.x, start.x) || !clip(delta.x, width - start.x) || !clip(-delta.y, start.y) ||
        !clip(delta.y, height - start.y))
        return false;
    const glm::vec2 original = start;
    start = original + delta * first;
    end = original + delta * last;
    return true;
}

void appendHudText(std::vector<glm::vec2>& vertices,
                   const std::string& text,
                   float pixelX,
                   float pixelY,
                   float scale,
                   int width,
                   int height) {
    (void)vertices;
    (void)text;
    (void)pixelX;
    (void)pixelY;
    (void)scale;
    (void)width;
    (void)height;
}

float presentationGroundOffset(const EntityDefinition* definition, EntityId entityId) {
    (void)entityId;
    if (!definition)
        return 0.0F;
    return definition->groundOffset;
}

glm::mat4 groundedEntityTransform(const Terrain& terrain,
                                  const Transform& shown,
                                  const EntityDefinition* definition,
                                  EntityId entityId,
                                  float modelBaseY,
                                  float scaleMultiplier = 1.0F,
                                  const TerrainFoundation* placementPlane = nullptr) {
    glm::mat4 transform{1.0F};
    const auto* foundation =
        placementPlane ? placementPlane
                       : terrain.entityFoundation(entityId, shown.position.x, shown.position.z);
    const float ground =
        foundation ? foundation->center.y
                   : terrain.entityBaseHeight(entityId, shown.position.x, shown.position.z);
    transform =
        glm::translate(transform,
                       {shown.position.x,
                        ground + shown.position.y + presentationGroundOffset(definition, entityId),
                        shown.position.z});
    if (foundation && terrain.mode() == TerrainMode::v2) {
        transform *= foundationOrientation(foundation->gradient, foundation->rotationDegrees);
    } else {
        if (definition && definition->alignToTerrain && definition->maximumTilt > 0.0F) {
            const float sample = Terrain::spacing * 2.0F;
            const float pitch =
                glm::clamp(glm::degrees(std::atan2(
                               terrain.heightAt(shown.position.x, shown.position.z - sample) -
                                   terrain.heightAt(shown.position.x, shown.position.z + sample),
                               sample * 2.0F)),
                           -definition->maximumTilt,
                           definition->maximumTilt);
            const float roll =
                glm::clamp(glm::degrees(std::atan2(
                               terrain.heightAt(shown.position.x + sample, shown.position.z) -
                                   terrain.heightAt(shown.position.x - sample, shown.position.z),
                               sample * 2.0F)),
                           -definition->maximumTilt,
                           definition->maximumTilt);
            transform = glm::rotate(transform, glm::radians(pitch), {1.0F, 0.0F, 0.0F});
            transform = glm::rotate(transform, glm::radians(roll), {0.0F, 0.0F, 1.0F});
        }
        transform = glm::rotate(transform, glm::radians(shown.rotationDegrees.x), {1, 0, 0});
        transform = glm::rotate(transform, glm::radians(shown.rotationDegrees.y), {0, 1, 0});
        transform = glm::rotate(transform, glm::radians(shown.rotationDegrees.z), {0, 0, 1});
    }
    const float catalogueScale = definition ? definition->scale : 1.0F;
    transform = glm::scale(transform, shown.scale * catalogueScale * scaleMultiplier);
    return glm::translate(transform, {0.0F, -modelBaseY, 0.0F});
}

} // namespace

Renderer::Renderer(Logger* logger, std::function<void()> keepResponsive)
    : resources_("assets", keepResponsive)
    , font_(shaders_, keepResponsive)
    , logger_(logger) {
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glEnable(GL_MULTISAMPLE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glCullFace(GL_BACK);
    if (logger_ && GLAD_GL_VERSION_4_3) {
        glEnable(GL_DEBUG_OUTPUT);
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        glDebugMessageCallback(openGlDebugMessage, logger_);
        logger_->info("renderer", "OpenGL debug output enabled");
    }
    if (logger_) {
        const auto* deviceLabel = glGetString(GL_RENDERER);
        logger_->info(
            "renderer",
            std::string{"Graphics device: "} +
                (deviceLabel ? reinterpret_cast<const char*>(deviceLabel) : "unavailable"));
    }
    uiRenderer_ = std::make_unique<UiRenderer>(shaders_, resources_);
    rmlUi_ = std::make_unique<RmlUiManager>();
    iconAtlas_ = IconAtlas::load("assets/icons_atlas.json");
    particleEffects_ = ParticleEffectCatalogue::load();
    particleSystem_ = std::make_unique<ParticleSystem>(particleEffects_);
    if (keepResponsive)
        keepResponsive();

    program_ = createTerrainProgram(shaders_);
    waterProgram_ = createWaterProgram(shaders_);
    modelProgram_ = createModelProgram(shaders_);
    outlineProgram_ = createOutlineProgram(shaders_);
    hudProgram_ = createHudProgram(shaders_);
    powerOverlayProgram_ = createPowerOverlayProgram(shaders_);
    particleRenderer_ = std::make_unique<ParticleRenderer>(shaders_, resources_);
    worldMaterial_ = materials_.create({"world", modelProgram_});
    RenderMaterial remembered{"remembered", modelProgram_};
    remembered.blending = true;
    remembered.rememberedEntity = true;
    rememberedMaterial_ = materials_.create(std::move(remembered));
    RenderMaterial outline{"selection-outline", outlineProgram_};
    outline.pass = MaterialPass::overlay;
    outline.depthWrite = false;
    outlineMaterial_ = materials_.create(std::move(outline));
    refreshModelShaderBindings();
    if (keepResponsive)
        keepResponsive();
    glGenVertexArrays(1, &hudVao_);
    glGenBuffers(1, &hudVbo_);
    glGenTextures(1, &explorationTexture_);
    glBindTexture(GL_TEXTURE_2D, explorationTexture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);

}

void Renderer::ensureTerrainChunks() {
    if (!terrainChunks_.empty())
        return;
    constexpr int chunkSide = Terrain::chunkCellCount + 1;
    constexpr float halfExtent = static_cast<float>(Terrain::cellCount) * Terrain::spacing * 0.5F;
    terrainChunks_.reserve(Terrain::chunksPerSide * Terrain::chunksPerSide);

    for (int chunkZ = 0; chunkZ < Terrain::chunksPerSide; ++chunkZ) {
        for (int chunkX = 0; chunkX < Terrain::chunksPerSide; ++chunkX) {
            std::array<std::vector<std::uint32_t>, 3> lodIndices;
            lodIndices[0].reserve(Terrain::chunkCellCount * Terrain::chunkCellCount * 6);
            const int startX = chunkX * Terrain::chunkCellCount;
            const int startZ = chunkZ * Terrain::chunkCellCount;

            constexpr std::array<int, 3> lodSteps{1, 2, 4};
            for (std::size_t level = 0; level < lodSteps.size(); ++level) {
                const int step = lodSteps[level];
                for (int z = 0; z < Terrain::chunkCellCount; z += step) {
                    for (int x = 0; x < Terrain::chunkCellCount; x += step) {
                        const auto topLeft = static_cast<std::uint32_t>(z * chunkSide + x);
                        const auto bottomLeft =
                            topLeft + static_cast<std::uint32_t>(step * chunkSide);
                        lodIndices[level].insert(lodIndices[level].end(),
                                                 {topLeft,
                                                  bottomLeft,
                                                  topLeft + static_cast<std::uint32_t>(step),
                                                  topLeft + static_cast<std::uint32_t>(step),
                                                  bottomLeft,
                                                  bottomLeft + static_cast<std::uint32_t>(step)});
                    }
                }
            }

            TerrainChunk chunk;
            for (std::size_t level = 0; level < lodIndices.size(); ++level) {
                chunk.indexCounts[level] = static_cast<std::uint32_t>(lodIndices[level].size());
            }
            const float chunkWorldSize =
                static_cast<float>(Terrain::chunkCellCount) * Terrain::spacing;
            chunk.center = {
                static_cast<float>(startX) * Terrain::spacing - halfExtent + chunkWorldSize * 0.5F,
                Terrain::heightScale * 0.5F,
                static_cast<float>(startZ) * Terrain::spacing - halfExtent + chunkWorldSize * 0.5F};
            chunk.radius = std::sqrt(2.0F * std::pow(chunkWorldSize * 0.5F, 2.0F) +
                                     std::pow(Terrain::heightScale * 0.5F, 2.0F));

            glGenVertexArrays(1, &chunk.vao);
            glGenBuffers(1, &chunk.vbo);
            glGenBuffers(static_cast<GLsizei>(chunk.ebos.size()), chunk.ebos.data());
            glBindVertexArray(chunk.vao);
            glBindBuffer(GL_ARRAY_BUFFER, chunk.vbo);
            glBufferData(GL_ARRAY_BUFFER,
                         static_cast<GLsizeiptr>(chunkSide * chunkSide * sizeof(TerrainVertex)),
                         nullptr,
                         GL_DYNAMIC_DRAW);
            for (std::size_t level = 0; level < lodIndices.size(); ++level) {
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, chunk.ebos[level]);
                glBufferData(
                    GL_ELEMENT_ARRAY_BUFFER,
                    static_cast<GLsizeiptr>(lodIndices[level].size() * sizeof(std::uint32_t)),
                    lodIndices[level].data(),
                    GL_STATIC_DRAW);
            }
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0,
                                  3,
                                  GL_FLOAT,
                                  GL_FALSE,
                                  sizeof(TerrainVertex),
                                  reinterpret_cast<void*>(offsetof(TerrainVertex, position)));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1,
                                  3,
                                  GL_FLOAT,
                                  GL_FALSE,
                                  sizeof(TerrainVertex),
                                  reinterpret_cast<void*>(offsetof(TerrainVertex, normal)));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2,
                                  3,
                                  GL_FLOAT,
                                  GL_FALSE,
                                  sizeof(TerrainVertex),
                                  reinterpret_cast<void*>(offsetof(TerrainVertex, color)));
            glEnableVertexAttribArray(3);
            glVertexAttribPointer(
                3,
                4,
                GL_FLOAT,
                GL_FALSE,
                sizeof(TerrainVertex),
                reinterpret_cast<void*>(offsetof(TerrainVertex, materialWeights)));
            glEnableVertexAttribArray(4);
            glVertexAttribPointer(4,
                                  1,
                                  GL_FLOAT,
                                  GL_FALSE,
                                  sizeof(TerrainVertex),
                                  reinterpret_cast<void*>(offsetof(TerrainVertex, traversalClass)));
            glEnableVertexAttribArray(5);
            glVertexAttribPointer(
                5,
                1,
                GL_FLOAT,
                GL_FALSE,
                sizeof(TerrainVertex),
                reinterpret_cast<void*>(offsetof(TerrainVertex, waterSurfaceHeight)));
            glEnableVertexAttribArray(6);
            glVertexAttribPointer(6,
                                  1,
                                  GL_FLOAT,
                                  GL_FALSE,
                                  sizeof(TerrainVertex),
                                  reinterpret_cast<void*>(offsetof(TerrainVertex, waterCoverage)));
            glEnableVertexAttribArray(7);
            glVertexAttribPointer(7,
                                  2,
                                  GL_FLOAT,
                                  GL_FALSE,
                                  sizeof(TerrainVertex),
                                  reinterpret_cast<void*>(offsetof(TerrainVertex, waterFlow)));
            glEnableVertexAttribArray(8);
            glVertexAttribPointer(
                8,
                1,
                GL_FLOAT,
                GL_FALSE,
                sizeof(TerrainVertex),
                reinterpret_cast<void*>(offsetof(TerrainVertex, generatedWaterSurfaceHeight)));
            glEnableVertexAttribArray(9);
            glVertexAttribPointer(
                9,
                1,
                GL_FLOAT,
                GL_FALSE,
                sizeof(TerrainVertex),
                reinterpret_cast<void*>(offsetof(TerrainVertex, generatedWaterCoverage)));
            glBindVertexArray(0);
            terrainChunks_.push_back(chunk);
        }
    }
}

ParticleEmitterHandle Renderer::emitParticle(const ParticleEmitterDesc& description) {
    return particleSystem_->emit(description);
}

void Renderer::stopParticle(ParticleEmitterHandle emitter, bool removeParticles) {
    particleSystem_->stop(emitter, removeParticles);
}

void Renderer::setParticleEmitterTransform(ParticleEmitterHandle emitter,
                                           glm::vec3 position,
                                           glm::vec3 direction) {
    particleSystem_->setTransform(emitter, position, direction);
}

void Renderer::updateParticles(float deltaSeconds) {
    for (auto& [id,remaining]:weaponRecoils_) remaining-=deltaSeconds;
    std::erase_if(weaponRecoils_,[](const auto& pair){return pair.second<=0;});
    particleSystem_->update(deltaSeconds);
    for (auto& trace : shotTraces_)
        trace.remaining -= deltaSeconds;
    std::erase_if(shotTraces_, [](const auto& trace) { return trace.remaining <= 0; });
}

void Renderer::drawParticles(const CameraView& camera) const {
    particleRenderer_->draw(*particleSystem_, particleEffects_, camera);
    drawShotTraces(camera);
}

void Renderer::showShotTrace(glm::vec3 origin, glm::vec3 destination) {
    if (shotTraces_.size() >= 512)
        shotTraces_.erase(shotTraces_.begin());
    shotTraces_.push_back({origin, destination, .12F});
}
void Renderer::showWeaponFire(EntityId actor, glm::vec3 origin, glm::vec3 destination) {
    weaponRecoils_[actor] = .25F;
    showShotTrace(origin, destination);
}
std::vector<ModelPartPose> Renderer::weaponPose(const Entity& entity,
                                                const EntityDefinition* definition,
                                                const glm::mat4& hull) const {
    if (!definition || definition->turretNode.empty() || !entity.combat)
        return {};
    const float worldYaw = glm::radians(entity.combat.turretYawDegrees),
                worldPitch = glm::radians(entity.combat.turretPitchDegrees);
    const glm::vec3 direction{std::sin(worldYaw) * std::cos(worldPitch),
                              std::sin(worldPitch),
                              std::cos(worldYaw) * std::cos(worldPitch)};
    const auto local = glm::normalize(glm::vec3{glm::inverse(hull) * glm::vec4{direction, 0}});
    const auto yaw = glm::rotate(glm::mat4{1.F}, std::atan2(local.x, local.z), glm::vec3{0, 1, 0});
    const auto found = weaponRecoils_.find(entity.id);
    const float recoil = found == weaponRecoils_.end()
                             ? 0.F
                             : definition->recoilDistance * std::pow(found->second / .25F, 2.F);
    const auto barrel = yaw * glm::translate(glm::mat4{1.F}, definition->barrelPivot) *
                        glm::rotate(glm::mat4{1.F},
                                    -std::asin(std::clamp(local.y, -1.F, 1.F)),
                                    glm::vec3{1, 0, 0}) *
                        glm::translate(glm::mat4{1.F}, -definition->barrelPivot) *
                        glm::translate(glm::mat4{1.F}, glm::vec3{0, 0, -recoil});
    return {{definition->turretNode, yaw}, {definition->barrelNode, barrel}};
}
void Renderer::drawWeaponReticle(bool ready, float reload) const {
    const float x = viewportWidth_ * .5F, y = viewportHeight_ * .5F;
    const glm::vec3 color = ready ? glm::vec3{.4F, 1.F, .8F} : glm::vec3{1.F, .7F, .25F};
    RenderPass pass(RenderPassKind::userInterface);
    for (float sign : {-1.F, 1.F}) {
        uiRenderer_->rectangle(x + sign * 11 - 4,
                               y - 1,
                               x + sign * 11 + 4,
                               y + 1,
                               color,
                               viewportWidth_,
                               viewportHeight_);
        uiRenderer_->rectangle(x - 1,
                               y + sign * 11 - 4,
                               x + 1,
                               y + sign * 11 + 4,
                               color,
                               viewportWidth_,
                               viewportHeight_);
    }
    uiRenderer_->rectangle(
        x - 20, y + 22, x + 20, y + 25, {.08F, .12F, .14F}, viewportWidth_, viewportHeight_);
    uiRenderer_->rectangle(x - 20,
                           y + 22,
                           x - 20 + 40 * std::clamp(reload, 0.F, 1.F),
                           y + 25,
                           color,
                           viewportWidth_,
                           viewportHeight_);
}
void Renderer::drawShotTraces(const CameraView& camera) const {
    if (shotTraces_.empty())
        return;
    RenderPass pass(RenderPassKind::overlay);
    renderGraph_.enter(RenderPassKind::overlay);
    std::vector<TerrainVertex> vertices;
    for (const auto& trace : shotTraces_) {
        vertices.push_back({trace.origin, {0, 1, 0}, {1, .72F, .25F}});
        vertices.push_back({trace.destination, {0, 1, 0}, {1, .85F, .45F}});
    }
    shaders_.use(powerOverlayProgram_);
    const auto vp = camera.viewProjection();
    glUniformMatrix4fv(
        shaders_.uniform(powerOverlayProgram_, "viewProjection"), 1, GL_FALSE, glm::value_ptr(vp));
    glUniform1i(shaders_.uniform(powerOverlayProgram_, "clipPlacementDisk"), 0);
    glUniform1f(shaders_.uniform(powerOverlayProgram_, "overlayAlpha"), 1.F);
    glBindVertexArray(hudVao_);
    glBindBuffer(GL_ARRAY_BUFFER, hudVbo_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(vertices.size() * sizeof(TerrainVertex)),
                 vertices.data(),
                 GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(0,
                          3,
                          GL_FLOAT,
                          GL_FALSE,
                          sizeof(TerrainVertex),
                          reinterpret_cast<void*>(offsetof(TerrainVertex, position)));
    glVertexAttribPointer(2,
                          3,
                          GL_FLOAT,
                          GL_FALSE,
                          sizeof(TerrainVertex),
                          reinterpret_cast<void*>(offsetof(TerrainVertex, color)));
    glDepthMask(GL_FALSE);
    glLineWidth(2.F);
    glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(vertices.size()));
    glLineWidth(1.F);
    glDepthMask(GL_TRUE);
    glDisableVertexAttribArray(2);
}

void Renderer::clearParticles() {
    particleSystem_->clear();
    shotTraces_.clear();
    weaponRecoils_.clear();
}

void Renderer::drawScreenFade(float opacity) const {
    if (opacity <= 0.001F)
        return;
    renderGraph_.enter(RenderPassKind::userInterface);
    uiRenderer_->rectangle(0.0F,
                           0.0F,
                           static_cast<float>(viewportWidth_),
                           static_cast<float>(viewportHeight_),
                           {0.0F, 0.0F, 0.0F},
                           viewportWidth_,
                           viewportHeight_,
                           std::clamp(opacity, 0.0F, 1.0F));
}

void Renderer::drawMenuBackground(float pan) const {
    renderGraph_.enter(RenderPassKind::userInterface);
    const TextureHandle handle = resources_.requestTexture("ui/terrain_generation_concept");
    if (resources_.state(handle) != ResourceState::ready) {
        uiRenderer_->rectangle(0.0F, 0.0F, static_cast<float>(viewportWidth_),
                               static_cast<float>(viewportHeight_), {0.018F, 0.028F, 0.040F},
                               viewportWidth_, viewportHeight_);
        return;
    }
    const Texture* texture = resources_.texture(handle);
    constexpr float imageAspect = 1672.0F / 941.0F;
    constexpr float zoom = 1.06F;
    const float viewportAspect = aspectRatio();
    float uSpan = 1.0F;
    float vSpan = 1.0F;
    if (viewportAspect < imageAspect)
        uSpan = viewportAspect / imageAspect;
    else
        vSpan = imageAspect / viewportAspect;
    uSpan /= zoom;
    vSpan /= zoom;
    const float travel = std::max(0.0F, (1.0F - uSpan) * 0.5F);
    const float centerU = 0.5F + std::clamp(pan, -1.0F, 1.0F) * travel * 0.9F;
    uiRenderer_->image(texture->id(), 0.0F, 0.0F,
                       static_cast<float>(viewportWidth_), static_cast<float>(viewportHeight_),
                       centerU - uSpan * 0.5F, 0.5F - vSpan * 0.5F,
                       centerU + uSpan * 0.5F, 0.5F + vSpan * 0.5F,
                       {1.0F, 1.0F, 1.0F}, viewportWidth_, viewportHeight_);
}

void Renderer::drawIcon(const std::string& id, float left, float top, float right, float bottom,
                        const glm::vec3& tint) const {
    const IconRegion* region = iconAtlas_.region(id);
    if (!region)
        return;
    if (!iconAtlasTexture_)
        iconAtlasTexture_ = resources_.requestTexture(iconAtlas_.texture());
    const bool atlasReady = resources_.state(iconAtlasTexture_) == ResourceState::ready;
    if (!atlasReady) return;
    const Texture* texture = resources_.texture(iconAtlasTexture_);
    glBindTexture(GL_TEXTURE_2D, texture->id());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    constexpr float texelInset = 0.5F;
    const float u0 = (static_cast<float>(region->x) + texelInset) / iconAtlas_.width();
    const float u1 = (static_cast<float>(region->x + region->width) - texelInset) /
                     iconAtlas_.width();
    // stb_image uploads the source's first (top) scanline as texture row zero. Mapping
    // screen-top to the lower V value both selects top-origin atlas regions and displays
    // their source pixels upright.
    const float v0 = (static_cast<float>(region->y) + texelInset) / iconAtlas_.height();
    const float v1 = (static_cast<float>(region->y + region->height) - texelInset) /
                     iconAtlas_.height();
    uiRenderer_->image(texture->id(), left, top, right, bottom, u0, v0, u1, v1, tint,
                       viewportWidth_, viewportHeight_);
}

Renderer::~Renderer() {
    glDeleteBuffers(3, placementPreview_.buffers.data());
    if (placementSurfaceTexture_)
        glDeleteTextures(1, &placementSurfaceTexture_);
    cancelPresentationPreparation();
    for (const FoundationMesh& mesh : foundationMeshes_) {
        if (mesh.ebo) glDeleteBuffers(1, &mesh.ebo);
        if (mesh.vbo) glDeleteBuffers(1, &mesh.vbo);
        if (mesh.vao) glDeleteVertexArrays(1, &mesh.vao);
    }
    for (const TerrainChunk& chunk : terrainChunks_) {
        glDeleteBuffers(static_cast<GLsizei>(chunk.ebos.size()), chunk.ebos.data());
        glDeleteBuffers(1, &chunk.vbo);
        glDeleteVertexArrays(1, &chunk.vao);
    }
    glDeleteBuffers(1, &hudVbo_);
    glDeleteVertexArrays(1, &hudVao_);
    glDeleteTextures(1, &explorationTexture_);
}

RmlUiScreenHandle Renderer::pushUiScreen(RmlUiScreenDefinition definition) {
    return rmlUi_->pushScreen(std::move(definition));
}
void Renderer::setUiScale(float scale) {
    rmlUi_->setScale(scale);
}
void Renderer::activateUiScreen(RmlUiScreenHandle handle) {
    rmlUi_->activateScreen(handle);
}

void Renderer::removeUiScreen(RmlUiScreenHandle handle) {
    rmlUi_->removeScreen(handle);
}
void Renderer::handleUiEvent(const SDL_Event& event) {
    rmlUi_->handleEvent(event);
}
void Renderer::focusUi(int direction) {
    rmlUi_->focus(direction);
}
void Renderer::activateFocusedUiItem() {
    rmlUi_->activateFocused();
}
std::string Renderer::focusedUiId() const {
    return rmlUi_->focusedId();
}
std::optional<std::string> Renderer::takeUiAction() {
    return rmlUi_->takeAction();
}
bool Renderer::pointerOverUi() const {
    return rmlUi_->pointerOverUi();
}
void Renderer::setUiControls(std::vector<std::string> focusOrder,
                             std::vector<std::string> actionIds) {
    rmlUi_->setControls(std::move(focusOrder), std::move(actionIds));
}
std::optional<RmlUiRect> Renderer::uiBounds(const std::string& id) const {
    return rmlUi_->bounds(id);
}
void Renderer::setUiText(const std::string& id, const std::string& text) {
    rmlUi_->setText(id, text);
}

void Renderer::resetUiScroll(const std::string& id) {
    rmlUi_->resetScroll(id);
}
void Renderer::setUiValue(const std::string& id, const std::string& value) {
    rmlUi_->setValue(id, value);
}
std::string Renderer::uiValue(const std::string& id) const {
    return rmlUi_->value(id);
}
void Renderer::setUiAttribute(const std::string& id,
                              const std::string& name,
                              const std::string& value) {
    rmlUi_->setAttribute(id, name, value);
}
void Renderer::setUiProperty(const std::string& id,
                             const std::string& name,
                             const std::string& value) {
    rmlUi_->setProperty(id, name, value);
}

void Renderer::drawRmlUi() {
    renderGraph_.enter(RenderPassKind::userInterface);
    ProfileScope profile(profiler_, "render.rml_ui");
    rmlUi_->render(viewportWidth_, viewportHeight_);
}

void Renderer::refreshModelShaderBindings() {
    const auto bindings = [this](ShaderHandle handle) {
        return ModelShaderBindings{shaders_.program(handle),
                                   shaders_.uniform(handle, "viewProjection"),
                                   shaders_.uniform(handle, "model"),
                                   shaders_.uniform(handle, "useSkinning"),
                                   shaders_.uniform(handle, "useInstancing"),
                                   shaders_.uniform(handle, "bones[0]"),
                                   shaders_.uniform(handle, "baseColorTexture"),
                                   shaders_.uniform(handle, "materialDiffuse"),
                                   shaders_.uniform(handle, "materialOpacity"),
                                   shaders_.uniform(handle, "hasBaseColorTexture")};
    };
    modelBindings_ = bindings(modelProgram_);
    outlineBindings_ = bindings(outlineProgram_);
}

void Renderer::beginFrame(int width, int height) {
    ProfileScope profile(profiler_, "render.begin");
    renderGraph_.beginFrame();
    vegetationCache_.resetFrameStats();
    resourceNodeCache_.resetFrameStats();
    commandQueue_.clear();
    const std::vector<ShaderReloadResult> reloads = shaders_.reloadChanged();
    if (!reloads.empty()) {
        refreshModelShaderBindings();
        if (logger_)
            for (const ShaderReloadResult& reload : reloads)
                logger_->log(reload.succeeded ? LogLevel::info : LogLevel::error,
                             "shader",
                             reload.name + ": " + reload.message);
    }
    {
        ProfileScope uploads(profiler_, "assets.upload");
        resources_.update();
    }
    viewportWidth_ = width;
    viewportHeight_ = height;
    pendingText_.clear();
    // Initial terrain is intentionally uploaded in small batches so the loading screen and OS
    // event queue remain responsive. OpenGL ownership never leaves this thread.
    constexpr std::size_t initialChunksPerFrame = 4;
    for (std::size_t uploaded = 0;
         uploaded < initialChunksPerFrame && !pendingInitialTerrainUploads_.empty();
         ++uploaded) {
        const auto [chunkX, chunkZ] = pendingInitialTerrainUploads_.back();
        pendingInitialTerrainUploads_.pop_back();
        uploadTerrainChunk(chunkX, chunkZ);
    }
    // Upload a complete connected deformation region in one frame. Splitting adjacent
    // chunks across frames exposes stale shared-edge vertices and produces a visible seam.
    if (!pendingTerrainChunkUploads_.empty()) {
        std::vector<std::pair<int, int>> connected{pendingTerrainChunkUploads_.front()};
        pendingTerrainChunkUploads_.erase(pendingTerrainChunkUploads_.begin());
        bool expanded = true;
        while (expanded) {
            expanded = false;
            for (auto pending = pendingTerrainChunkUploads_.begin();
                 pending != pendingTerrainChunkUploads_.end();) {
                const bool adjacent =
                    std::any_of(connected.begin(), connected.end(), [&](const auto& included) {
                        return std::abs(included.first - pending->first) <= 1 &&
                               std::abs(included.second - pending->second) <= 1;
                    });
                if (adjacent) {
                    connected.push_back(*pending);
                    pending = pendingTerrainChunkUploads_.erase(pending);
                    expanded = true;
                } else {
                    ++pending;
                }
            }
        }
        for (const auto [chunkX, chunkZ] : connected)
            uploadTerrainChunk(chunkX, chunkZ);
    }
    glViewport(0, 0, width, height);
    const bool naturalTerrain = terrain_.mode() == TerrainMode::v2;
    glClearColor(naturalTerrain ? 0.32F : 0.42F,
                 naturalTerrain ? 0.36F : 0.66F,
                 naturalTerrain ? 0.38F : 0.88F,
                 1.0F);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void Renderer::beginProfileFrame() {
    profiler_.beginFrame();
}

void Renderer::recordProfile(const std::string& name, double milliseconds) {
    profiler_.record(name, milliseconds);
}

ModelHandle Renderer::modelHandle(const std::string& archetype) const {
    if (const auto found = modelHandles_.find(archetype); found != modelHandles_.end())
        return found->second;
    const ModelHandle handle = resources_.requestModel(archetype);
    modelHandles_.emplace(archetype, handle);
    return handle;
}

void Renderer::preloadAssetGroup(const std::string& group) {
    preloadGroups_.insert_or_assign(group, resources_.preloadGroup(group));
}

AssetLoadProgress Renderer::assetProgress(const std::string& group) {
    resources_.update();
    const auto found = preloadGroups_.find(group);
    return found == preloadGroups_.end() ? AssetLoadProgress{} : resources_.progress(found->second);
}

TextureHandle Renderer::requestTexture(const std::string& key) const {
    return resources_.requestTexture(key);
}

void Renderer::bindTexture(TextureHandle handle, std::uint32_t unit) const {
    resources_.textureOrMarker(handle)->bind(unit);
}

ResourceState Renderer::textureState(TextureHandle handle) const {
    return resources_.state(handle);
}

void Renderer::bindTerrainTextures() const {
    static constexpr std::array<const char*, 5> keys{"terrain/grass",
                                                     "terrain/dirt",
                                                     "terrain/rock",
                                                     "terrain/dry_ground",
                                                     "terrain/cracked_ground"};
    for (std::size_t index = 0; index < terrainTextures_.size(); ++index) {
        if (!terrainTextures_[index])
            terrainTextures_[index] = resources_.requestTexture(keys[index]);
        // Unit 4 belongs to foundations; 7 and 8 hold exploration and resource-site masks.
        resources_.textureOrMarker(terrainTextures_[index])
            ->bind(static_cast<std::uint32_t>(index == 4 ? 5 : index), true);
    }
    glActiveTexture(GL_TEXTURE0);
}

void Renderer::endFrame() {
    {
        ProfileScope profile(profiler_, "render.text");
        font_.drawBatch(pendingText_, viewportWidth_, viewportHeight_);
    }
    pendingText_.clear();
    profiler_.endFrame();
    const double frameMilliseconds = profiler_.last("frame.total");
    const auto now = std::chrono::steady_clock::now();
    if (logger_ && frameMilliseconds > 50.0 && now - lastSlowFrameLog_ > std::chrono::seconds(2)) {
        logger_->warning("performance", "Slow frame: " + std::to_string(frameMilliseconds) + " ms");
        lastSlowFrameLog_ = now;
    }
}

void Renderer::drawLoadingScreen(float progress, const std::string& status) const {
    renderGraph_.enter(RenderPassKind::userInterface);
    glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    const float seconds = static_cast<float>(SDL_GetTicks()) / 1000.0F;
    drawMenuBackground(std::sin(seconds * 0.10F));
    const float target = std::clamp(progress, 0.0F, 1.0F);
    const auto now = std::chrono::steady_clock::now();
    if (target >= 1.0F) {
        displayedLoadingProgress_ = 1.0F;
        loadingProgressInitialized_ = true;
    } else if (!loadingProgressInitialized_ || target + 0.02F < displayedLoadingProgress_) {
        displayedLoadingProgress_ = target;
        loadingProgressInitialized_ = true;
    } else {
        const float elapsed = std::clamp(
            std::chrono::duration<float>(now - lastLoadingProgressUpdate_).count(), 0.0F, 0.1F);
        const float blend = 1.0F - std::exp(-elapsed * 7.0F);
        displayedLoadingProgress_ += (target - displayedLoadingProgress_) * blend;
    }
    lastLoadingProgressUpdate_ = now;
    const float visibleProgress = displayedLoadingProgress_;
    if (!loadingScreen_) {
        loadingScreen_ = rmlUi_->pushScreen({"assets/ui/loading.rml",
                                             {{"loading-title", Text::get("loading.title")}},
                                             {},
                                             {},
                                             1.0F});
    }
    rmlUi_->activateScreen(loadingScreen_);
    const int percentage = static_cast<int>(std::round(visibleProgress * 100.0F));
    const bool awaitingStart = visibleProgress >= 1.0F;
    rmlUi_->setText("loading-title",
                    awaitingStart ? Text::get("loading.click_to_start")
                                  : Text::get("loading.title"));
    rmlUi_->setAttribute("loading-header", "class", awaitingStart ? "ready" : "");
    rmlUi_->setText("loading-status", awaitingStart ? std::string{} : status);
    rmlUi_->setText("loading-percentage", std::to_string(percentage) + "%");
    rmlUi_->setProperty("loading-percentage", "display", awaitingStart ? "none" : "block");
    rmlUi_->setProperty("loading-status-row", "display", "flex");
    rmlUi_->setProperty("loading-status-row", "visibility",
                        awaitingStart ? "hidden" : "visible");
    rmlUi_->setAttribute("loading-fill", "value", std::to_string(visibleProgress));
    rmlUi_->setProperty("loading-dots", "display",
                        visibleProgress < 1.0F ? "block" : "none");
    rmlUi_->render(viewportWidth_, viewportHeight_);
}

void Renderer::finishLoadingScreen() {
    if (!loadingScreen_)
        return;
    rmlUi_->removeScreen(loadingScreen_);
    loadingScreen_ = {};
    loadingProgressInitialized_ = false;
}

void Renderer::drawText(
    const std::string& text, float x, float y, float scale, const glm::vec3& color) const {
    pendingText_.push_back({text, x, y, std::max(scale * 8.0F, 13.0F), color});
}

void Renderer::drawDiagnosticPanel(const std::vector<std::string>& lines,
                                   glm::vec3 accent, float preferredWidth) const {
    const auto toolbar = uiBounds("top-shell");
    const float top = toolbar ? toolbar->bottom + 8.0F : 12.0F;
    const float width = std::min(preferredWidth, static_cast<float>(viewportWidth_) - 24.0F);
    const float left = (static_cast<float>(viewportWidth_) - width) * 0.5F;
    constexpr float lineHeight = 18.0F;
    const int rows = std::max(1, static_cast<int>((viewportHeight_ - top - 36.0F) / lineHeight));
    int columns = 1;
    std::vector<std::string> wrapped;
    for (; columns <= 3; ++columns) {
        wrapped.clear();
        const float textWidth = width / columns - 28.0F;
        for (const std::string& line : lines) {
            std::string remaining = line;
            while (font_.measureWidth(remaining, 13.0F) > textWidth) {
                std::size_t count = remaining.size();
                while (count > 1 && font_.measureWidth(remaining.substr(0, count), 13.0F) > textWidth)
                    --count;
                if (const auto space = remaining.rfind(' ', count); space != std::string::npos && space > 0)
                    count = space;
                wrapped.push_back(remaining.substr(0, count));
                remaining.erase(0, count);
                while (!remaining.empty() && remaining.front() == ' ')
                    remaining.erase(0, 1);
            }
            wrapped.push_back(std::move(remaining));
        }
        if (wrapped.size() <= static_cast<std::size_t>(rows * columns))
            break;
    }
    columns = std::min(columns, 3);
    const float height = 24.0F + std::min(rows, static_cast<int>(wrapped.size())) * lineHeight;
    uiRenderer_->rectangle(left, top, left + width, top + height,
                           {0.018F, 0.030F, 0.040F}, viewportWidth_, viewportHeight_, 0.98F);
    for (std::size_t i = 0; i < wrapped.size() && i < static_cast<std::size_t>(rows * columns); ++i)
        drawText(wrapped[i], left + 14.0F + (i / rows) * (width / columns),
                 top + 12.0F + (i % rows) * lineHeight, 1.0F,
                 i == 0 ? accent : glm::vec3{0.90F, 0.95F, 0.98F});
}

void Renderer::prepareResourceSites(const World& world) const {
    if (terrain_.mode() != TerrainMode::v2) {
        if (resourceSites_.ready())
            resourceSites_.clear();
        return;
    }
    resourceSites_.update(resourceSiteSources(world), activeWorldExtent());
}
void Renderer::beginResourceSitePreparation(const World& world) {
    if (terrain_.mode() == TerrainMode::v2)
        resourceSites_.beginPreparation(resourceSiteSources(world), activeWorldExtent());
}
bool Renderer::advanceResourceSitePreparation() {
    return terrain_.mode() != TerrainMode::v2 || resourceSites_.advancePreparation();
}
void Renderer::beginPresentationFence() {
    if (presentationFence_)
        glDeleteSync(static_cast<GLsync>(presentationFence_));
    presentationFence_ = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (!presentationFence_)
        throw std::runtime_error("Could not fence match presentation");
    glFlush();
}
bool Renderer::presentationFenceReady() {
    if (!presentationFence_)
        return false;
    const auto status = glClientWaitSync(static_cast<GLsync>(presentationFence_), 0, 0);
    if (status == GL_WAIT_FAILED)
        throw std::runtime_error("Match presentation fence failed");
    if (status != GL_ALREADY_SIGNALED && status != GL_CONDITION_SATISFIED)
        return false;
    glDeleteSync(static_cast<GLsync>(presentationFence_));
    presentationFence_ = nullptr;
    return true;
}
void Renderer::cancelPresentationPreparation() {
    if (presentationFence_)
        glDeleteSync(static_cast<GLsync>(presentationFence_));
    presentationFence_ = nullptr;
    resourceSites_.clear();
    cancelTerrainUpload();
}
std::vector<ResourceSiteSource> Renderer::resourceSiteSources(const World& world) const {
    std::vector<ResourceSiteSource> sources;
    for (const auto& entity : world.entities()) {
        if (!entity.resource)
            continue;
        const auto& type = entity.resource.type;
        if (type != "scrap" && type != "oil" && type != "uranium")
            continue;
        const auto* definition = resources_.entityDefinition(entity.renderId());
        if (!definition || definition->selectionRadius <= 0)
            continue;
        // Exhausted deposits leave a ground scar; no gameplay state or cache identity is saved.
        sources.push_back({entity.id,
                           {entity.transform.position.x, entity.transform.position.z},
                           definition->selectionRadius,
                           static_cast<std::uint8_t>(type == "scrap" ? 0
                                                     : type == "oil" ? 1
                                                                     : 2),
                           entity.resource.fieldId});
    }
    return sources;
}

void Renderer::updateExplorationTexture(const Player& player) const {
    const float cellSize = player.visibility.cellSize();
    const int padding = static_cast<int>(std::ceil(MapArea::sceneryMargin / cellSize));
    const int side = VisibilityGrid::referenceCells + padding * 2;
    visibilityTextureExtent_ = side * cellSize;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(side * side));
    for (const auto& [key, cells] : player.visibility.chunks())
        for (int z = 0; z < VisibilityGrid::chunkSide; ++z)
            for (int x = 0; x < VisibilityGrid::chunkSide; ++x) {
                const int tx = key.first * VisibilityGrid::chunkSide + x + side / 2;
                const int tz = key.second * VisibilityGrid::chunkSide + z + side / 2;
                if (tx < 0 || tz < 0 || tx >= side || tz >= side) continue;
                const auto cell = cells[z * VisibilityGrid::chunkSide + x];
                pixels[static_cast<std::size_t>(tz * side + tx)] =
                    cell & VisibilityGrid::visible ? 255 : (cell & VisibilityGrid::explored ? 90 : 0);
            }
    glActiveTexture(GL_TEXTURE7);
    glBindTexture(GL_TEXTURE_2D, explorationTexture_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (explorationTextureSide_ != side) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, side, side, 0, GL_RED, GL_UNSIGNED_BYTE, pixels.data());
        explorationTextureSide_ = side;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, side, side, GL_RED, GL_UNSIGNED_BYTE, pixels.data());
    }
}

void Renderer::drawTerrain(const CameraView& camera,
                           const Player* player,
                           bool terrainDebug,
                           int waterDebugMode) const {
    renderGraph_.enter(RenderPassKind::terrain);
    ProfileScope profile(profiler_, "render.terrain");
    RenderPass pass(RenderPassKind::terrain);
    const glm::mat4 viewProjection = camera.viewProjection();

    shaders_.use(program_);
    glUniform1i(shaders_.uniform(program_, "usePlacementSurface"),
                placementSurfaceCut_.has_value());
    glUniform1i(shaders_.uniform(program_, "placementSurface"), 9);
    glUniform2iv(shaders_.uniform(program_, "placementSurfaceOrigin"),
                 1,
                 glm::value_ptr(placementSurfaceOrigin_));
    glUniform2iv(shaders_.uniform(program_, "placementSurfaceSize"),
                 1,
                 glm::value_ptr(placementSurfaceSize_));
    glUniform1f(shaders_.uniform(program_, "terrainHalfExtent"), terrain_.worldExtent() * .5F);
    glUniform1f(shaders_.uniform(program_, "terrainVertexSpacing"), Terrain::spacing);
    glActiveTexture(GL_TEXTURE9);
    glBindTexture(GL_TEXTURE_2D, placementSurfaceTexture_);
    bindTerrainTextures();
    resourceSites_.bind();
    glUniform1i(shaders_.uniform(program_, "resourceSiteMap"), 8);
    glUniform1i(shaders_.uniform(program_, "useResourceSites"),
                terrain_.mode() == TerrainMode::v2 && resourceSites_.ready());
    glUniform1i(shaders_.uniform(program_, "boundaryPresentation"), 0);
    glUniform1i(shaders_.uniform(program_, "regionalStyle"),
                terrain_.mode() == TerrainMode::v2 ? 1 : 0);
    glUniform1i(shaders_.uniform(program_, "grassTexture"), 0);
    glUniform1i(shaders_.uniform(program_, "dirtTexture"), 1);
    glUniform1i(shaders_.uniform(program_, "rockTexture"), 2);
    glUniform1i(shaders_.uniform(program_, "dryGroundTexture"), 3);
    glUniform1i(shaders_.uniform(program_, "crackedGroundTexture"), 5);
    glUniform1i(shaders_.uniform(program_, "useFoundationTexture"), 0);
    glUniform1i(shaders_.uniform(program_, "useScaffoldMaterial"), 0);
    glUniform1i(shaders_.uniform(program_, "terrainDebug"), terrainDebug ? 1 : 0);
    glUniform1i(shaders_.uniform(program_, "waterDebugMode"), waterDebugMode);
    const GLint location = shaders_.uniform(program_, "viewProjection");
    glUniformMatrix4fv(location, 1, GL_FALSE, glm::value_ptr(viewProjection));
    glUniform3fv(shaders_.uniform(program_, "cameraPosition"), 1, glm::value_ptr(camera.position));
    const bool closeView = camera.detailDistance < 20.0F;
    glUniform2fv(shaders_.uniform(program_, "fogRange"), 1, glm::value_ptr(worldFogRange()));
    glUniform1i(shaders_.uniform(program_, "useExploration"),
                player && !terrainDebug && waterDebugMode == 0 ? 1 : 0);
    glUniform1f(shaders_.uniform(program_, "explorationExtent"), activeWorldExtent());
    if (player) {
        updateExplorationTexture(*player);
        glUniform1i(shaders_.uniform(program_, "explorationMap"), 7);
        glActiveTexture(GL_TEXTURE0);
    }
    glUniform1f(shaders_.uniform(program_, "visibilityExtent"), visibilityTextureExtent_);
    for (const TerrainChunk& chunk : terrainChunks_) {
        const float half = activeWorldExtent() * 0.5F;
        constexpr float halfChunk = Terrain::chunkCellCount * Terrain::spacing * 0.5F;
        if (std::abs(chunk.center.x) >= half + halfChunk ||
            std::abs(chunk.center.z) >= half + halfChunk)
            continue; // Inactive chunks can still hold meshes from the previous map/mode.
        // Visibility follows the actual camera, including its far plane. A fixed distance
        // from the focus can remove still-visible horizon chunks as the camera moves.
        if (!visibleSphere(viewProjection, chunk.center, chunk.radius)) {
            continue;
        }
        std::size_t lodLevel;
        if (closeView || terrain_.mode() == TerrainMode::v2) {
            // Third-person terrain uses one topology. Independent per-chunk LODs create
            // T-junctions where a deformed fine edge meets a coarser neighboring edge.
            lodLevel = 0U;
        } else {
            lodLevel = camera.detailDistance <= 36.0F   ? 0U
                       : camera.detailDistance <= 76.0F ? 1U
                                                        : 2U;
        }
        glBindVertexArray(chunk.vao);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, chunk.ebos[lodLevel]);
        glDrawElements(GL_TRIANGLES,
                       static_cast<GLsizei>(chunk.indexCounts[lodLevel]),
                       GL_UNSIGNED_INT,
                       nullptr);
    }
    glUniform1i(shaders_.uniform(program_, "usePlacementSurface"), 0);
    if (!terrainDebug && waterDebugMode == 0) {
        glUniform1i(shaders_.uniform(program_, "boundaryPresentation"), 1);
        terrainBackdrop_.draw();
        glUniform1i(shaders_.uniform(program_, "boundaryPresentation"), 0);
    }
    for (const FoundationMesh& mesh : foundationMeshes_) {
        if (!mesh.visible || mesh.indexCount == 0)
            continue;
        if (mesh.scaffold) {
            glUniform1i(shaders_.uniform(program_, "useScaffoldMaterial"), 1);
            glUniform1f(shaders_.uniform(program_, "foundationProgress"), mesh.progress);
            glBindVertexArray(mesh.vao);
            glDrawElements(
                GL_TRIANGLES, static_cast<GLsizei>(mesh.indexCount), GL_UNSIGNED_INT, nullptr);
            glUniform1i(shaders_.uniform(program_, "useScaffoldMaterial"), 0);
            continue;
        }
        if (!foundationTexture_)
            foundationTexture_ = resources_.requestTexture("foundation_concrete");
        resources_.textureOrMarker(foundationTexture_)->bind(4, true);
        glUniform1i(shaders_.uniform(program_, "foundationTexture"), 4);
        glUniform1i(shaders_.uniform(program_, "useFoundationTexture"), 1);
        glUniform1i(shaders_.uniform(program_, "terrainDebug"), 0);
        if (!mesh.visible || mesh.indexCount == 0)
            continue;
        glBindVertexArray(mesh.vao);
        glDrawElements(
            GL_TRIANGLES, static_cast<GLsizei>(mesh.indexCount), GL_UNSIGNED_INT, nullptr);
    }
    glUniform1i(shaders_.uniform(program_, "useFoundationTexture"), 0);
    glUniform1i(shaders_.uniform(program_, "terrainDebug"), 0);
    glUniform1i(shaders_.uniform(program_, "waterDebugMode"), 0);
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(0);
    drawWater(camera, player, waterDebugMode);
}

void Renderer::drawWater(const CameraView& camera, const Player* player, int debugMode) const {
    renderGraph_.enter(RenderPassKind::water);
    ProfileScope profile(profiler_, "render.water");
    RenderPass pass(RenderPassKind::water);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    shaders_.use(waterProgram_);
    glUniformMatrix4fv(shaders_.uniform(waterProgram_, "viewProjection"),
                       1,
                       GL_FALSE,
                       glm::value_ptr(camera.viewProjection()));
    glUniform3fv(
        shaders_.uniform(waterProgram_, "cameraPosition"), 1, glm::value_ptr(camera.position));
    glUniform1f(shaders_.uniform(waterProgram_, "waterLevel"), terrain_.waterLevel());
    glUniform1i(shaders_.uniform(waterProgram_, "exactWaterSurface"),
                terrain_.mode() == TerrainMode::v2 ? 1 : 0);
    glUniform1f(shaders_.uniform(waterProgram_, "timeSeconds"),
                static_cast<float>(SDL_GetTicks()) * 0.001F);
    glUniform2fv(shaders_.uniform(waterProgram_, "fogRange"), 1, glm::value_ptr(worldFogRange()));
    glUniform1f(shaders_.uniform(waterProgram_, "explorationExtent"), activeWorldExtent());
    glUniform1f(shaders_.uniform(waterProgram_, "visibilityExtent"), visibilityTextureExtent_);
    glUniform1i(shaders_.uniform(waterProgram_, "explorationMap"), 7);
    glUniform1i(shaders_.uniform(waterProgram_, "useExploration"),
                player && debugMode == 0 ? 1 : 0);
    glUniform1i(shaders_.uniform(waterProgram_, "waterDebugMode"), debugMode);

    const auto viewProjection = camera.viewProjection();
    // Water always uses the fine terrain topology. Switching coastline topology by camera
    // distance makes shores crawl and exposes cracks where neighboring LODs disagree.
    constexpr std::size_t lodLevel = 0U;
    for (const TerrainChunk& chunk : terrainChunks_) {
        const float half = activeWorldExtent() * 0.5F;
        constexpr float halfChunk = Terrain::chunkCellCount * Terrain::spacing * 0.5F;
        if (std::abs(chunk.center.x) >= half + halfChunk ||
            std::abs(chunk.center.z) >= half + halfChunk)
            continue;
        if (!visibleSphere(viewProjection, chunk.center, chunk.radius))
            continue;
        glBindVertexArray(chunk.vao);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, chunk.ebos[lodLevel]);
        glDrawElements(GL_TRIANGLES,
                       static_cast<GLsizei>(chunk.indexCounts[lodLevel]),
                       GL_UNSIGNED_INT,
                       nullptr);
    }
    glBindVertexArray(0);
}

void Renderer::drawEntityModels(std::span<const Entity> entities,
                                const CameraView& camera,
                                const Player* player,
                                bool powerOverlayVisible,
                                const TerrainFoundation* placementPlane) const {
    shaders_.use(modelProgram_);
    glUniform3fv(
        shaders_.uniform(modelProgram_, "cameraPosition"), 1, glm::value_ptr(camera.position));
    glUniform2fv(shaders_.uniform(modelProgram_, "fogRange"), 1, glm::value_ptr(worldFogRange()));
    glUniform1i(shaders_.uniform(modelProgram_, "rememberedEntity"), 0);
    glUniform1i(shaders_.uniform(modelProgram_, "explorationMap"), 7);
    glUniform1f(shaders_.uniform(modelProgram_, "explorationExtent"), visibilityTextureExtent_);

    for (const Entity& entity : entities) {
        if (entity.kind == EntityKind::resource && entity.resource &&
            entity.resource.remaining <= 0.0F)
            continue;
        if (entity.resource && entity.resource.fieldId != 0)
            continue; // Persistent field nodes use the shared instanced buffers below.
        const ModelHandle handle = modelHandle(entity.renderId());
        const Model* model = resources_.modelOrMarker(handle);
        if (model == nullptr) {
            continue;
        }
        const EntityDefinition* definition = resources_.entityDefinition(entity.renderId());
        const glm::mat4 transform = groundedEntityTransform(terrain_,
                                                            entity.transform,
                                                            definition,
                                                            entity.id,
                                                            model->baseY(),
                                                            1.0F,
                                                            placementPlane);
        std::string animation;
        if (definition) {
            const bool moving = entity.authority.directController != 0
                                    ? glm::length(entity.unitControl.directInput) > 0.01F
                                    : entity.unitControl.hasStrategicDestination;
            const std::string animationState =
                moving ? (entity.unitControl.running ? "run" : "walk") : "idle";
            const auto selected = definition->animations.find(animationState);
            if (selected != definition->animations.end())
                animation = selected->second;
        }
        const double animationSeconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch())
                .count();
        glm::vec3 tint = entity.construction && !isOperational(entity)
                             ? (entity.construction.placementValid ? glm::vec3{0.45F}
                                                                   : glm::vec3{0.85F, 0.12F, 0.10F})
                             : glm::vec3{1.0F};
        // Power information is presentation-only. It is derived from authoritative power
        // state and shown only for the local player's devices, so the overlay cannot reveal
        // hidden enemy infrastructure.
        if (powerOverlayVisible && player && entity.authority.owner == player->id && entity.power) {
            if (!entity.power.enabled || entity.power.gridId == 0 ||
                entity.power.state == PowerOperationalState::offline) {
                tint = {0.62F, 0.20F, 0.16F};
            } else if (entity.power.state == PowerOperationalState::underpowered) {
                tint = {0.96F, 0.62F, 0.12F};
            } else {
                tint = {0.18F, 0.88F, 0.30F};
            }
        }
        commandQueue_.submit({handle,
                              worldMaterial_,
                              transform,
                              std::move(animation),
                              animationSeconds,
                              tint,
                              player ? (entity.resource || entity.kind == EntityKind::decoration ? 2
                                        : entity.authority.owner != player->id                   ? 1
                                                                               : 0)
                                     : 0, weaponPose(entity,definition,transform)});
    }
    flushModelCommands(camera);
}

void Renderer::drawPlacementGhost(const Entity& ghost,
                                  const CameraView& camera,
                                  const TerrainFoundation* plane) const {
    renderGraph_.enter(RenderPassKind::world);
    ProfileScope profile(profiler_, "render.placement_ghost");
    RenderPass pass(RenderPassKind::world);
    drawEntityModels(std::span<const Entity>{&ghost, 1}, camera, nullptr, false, plane);
}

void Renderer::flushModelCommands(const CameraView& camera) const {
    const auto viewProjection = camera.viewProjection();
    commandQueue_.sort();
    for (const ModelRenderCommand& command : commandQueue_.commands()) {
        const RenderMaterial& material = materials_.get(command.material);
        material.depthTest ? glEnable(GL_DEPTH_TEST) : glDisable(GL_DEPTH_TEST);
        material.cullFace ? glEnable(GL_CULL_FACE) : glDisable(GL_CULL_FACE);
        material.blending ? glEnable(GL_BLEND) : glDisable(GL_BLEND);
        glDepthMask(material.depthWrite ? GL_TRUE : GL_FALSE);
        shaders_.use(material.shader);
        glUniform4fv(
            shaders_.uniform(material.shader, "materialTint"), 1, glm::value_ptr(material.tint));
        glUniform1f(shaders_.uniform(material.shader, "materialRoughness"), material.roughness);
        const bool tinted = material.rememberedEntity || command.tint != glm::vec3{1.0F};
        glUniform1i(shaders_.uniform(material.shader, "rememberedEntity"), tinted ? 1 : 0);
        glUniform1i(shaders_.uniform(material.shader, "visibilityMode"), command.visibilityMode);
        if (tinted)
            glUniform3fv(shaders_.uniform(material.shader, "rememberedTint"),
                         1,
                         glm::value_ptr(command.tint));
        const Texture* albedo =
            material.albedo ? resources_.textureOrMarker(material.albedo) : nullptr;
        if (const Model* model = resources_.modelOrMarker(command.model))
            model->draw(modelBindings_,
                        viewProjection,
                        command.transform,
                        command.animation,
                        command.animationSeconds,
                        albedo ? albedo->id() : 0,
                        command.parts);
    }
    glDepthMask(GL_TRUE);
    glUniform1i(shaders_.uniform(modelProgram_, "rememberedEntity"), 0);
    commandQueue_.clear();
}

void Renderer::drawWorld(const World& world,
                         const CameraView& camera,
                         const Player* player,
                         bool powerOverlayVisible,
                         const TerrainFoundation* placementPlane) const {
    renderGraph_.enter(RenderPassKind::world);
    ProfileScope profile(profiler_, "render.world");
    RenderPass pass(RenderPassKind::world);
    drawEntityModels(world.entities(), camera, player, powerOverlayVisible, placementPlane);
    const auto viewProjection = camera.viewProjection();
    shaders_.use(modelProgram_);
    {
        const auto& field = resourceNodePresentation_.update(world);
        resourceNodeCache_.beginFrame(field, false);
        const auto& material = materials_.get(worldMaterial_);
        glUniform4fv(
            shaders_.uniform(modelProgram_, "materialTint"), 1, glm::value_ptr(material.tint));
        glUniform1f(shaders_.uniform(modelProgram_, "materialRoughness"), material.roughness);
        glUniform1i(shaders_.uniform(modelProgram_, "visibilityMode"), player ? 2 : 0);
        struct Group {
            const Model* model{};
            std::vector<ModelInstanceRange> ranges;
        };
        std::map<std::uint32_t, Group> groups;
        for (std::size_t index = 0; index < field.chunks().size(); ++index) {
            const auto& chunk = field.chunks()[index];
            if (!visibleSphere(viewProjection,
                               {chunk.center.x,
                                terrain_.heightAt(chunk.center.x, chunk.center.y),
                                chunk.center.y},
                               chunk.radius + 16))
                continue;
            for (const auto& [key, batch] : resourceNodeCache_.prepareChunk(
                     index,
                     chunk,
                     resources_,
                     [&](const VegetationInstance& instance,
                         const EntityDefinition* definition,
                         float baseY) {
                         return groundedEntityTransform(
                             terrain_, instance.transform, definition, instance.id, baseY);
                     })) {
                if (!batch.model || !batch.count)
                    continue;
                auto& group = groups[batch.buffer];
                group.model = batch.model;
                group.ranges.push_back({batch.first, static_cast<std::uint32_t>(batch.count)});
                resourceNodeCache_.recordSubmitted(batch.count);
            }
        }
        for (const auto& [buffer, group] : groups)
            group.model->drawInstancedRanges(modelBindings_, viewProjection, buffer, group.ranges);
    }
    // Visibility is evaluated against each object's bounds, independently of the
    // playable rectangle. Live objects never submit redundant remembered geometry.
    if (player)
        for (const LastKnownEntity& known : player->intelligence) {
            const auto* current = world.findEntity(known.id);
            if (current && current->resource && current->resource.remaining > 0)
                continue; // Explored resources already use the static/instanced draw path.
            const Model* model = resources_.modelOrMarker(modelHandle(known.modelKey));
            if (!model)
                continue;
            const EntityDefinition* definition = resources_.entityDefinition(known.modelKey);
            const Transform shown{known.position, known.rotationDegrees, known.scale};
            const glm::mat4 transform =
                groundedEntityTransform(terrain_, shown, definition, known.id, model->baseY());
            const float radius = model->boundingRadius() *
                                 std::max({glm::length(glm::vec3{transform[0]}),
                                           glm::length(glm::vec3{transform[1]}),
                                           glm::length(glm::vec3{transform[2]})});
            const glm::vec3 center{transform[3]};
            if (!visibleSphere(viewProjection, center, radius))
                continue;
            // Use conservative model bounds, not just its center: an object straddling
            // the vision boundary still needs the shader's per-fragment fog clipping.
            // The fog texture is linearly filtered, so include adjacent texels too.
            const float margin = radius + player->visibility.cellSize();
            const bool live = player->visibility.coversArea(
                glm::vec2{center.x, center.z} - margin, glm::vec2{center.x, center.z} + margin, true);
            if (live)
                continue;
            const glm::vec3 tint =
                known.building ? glm::vec3{0.22F, 0.34F, 0.40F} : glm::vec3{0.27F, 0.29F, 0.31F};
            commandQueue_.submit(
                {modelHandle(known.modelKey), rememberedMaterial_, transform, {}, 0.0, tint, -1});
        }
    flushModelCommands(camera);
    drawPowerCables(world, camera, player, powerOverlayVisible);
    std::vector<glm::vec2> healthBack, healthDamage, healthRemaining, constructionProgress;
    for (const Entity& entity : world.entities()) {
        const bool constructing = entity.construction && !isOperational(entity) &&
                                  entity.construction.powerRequired > 0.0F;
        const bool damaged = entity.health && entity.health.current > 0.0F &&
                             entity.health.maximum > 0.0F &&
                             entity.health.current < entity.health.maximum - 0.001F;
        if (!constructing && !damaged)
            continue;
        if (player && entity.authority.owner != player->id) {
            if (!player->visibility.visibleAt({entity.transform.position.x, entity.transform.position.z}))
                continue;
        }
        const EntityDefinition* definition = resources_.entityDefinition(entity.renderId());
        const float height = definition ? definition->selectionHeight : 2.0F;
        const float ground = terrain_.entityBaseHeight(entity.id,
                                                       entity.transform.position.x,
                                                       entity.transform.position.z) +
                             (entity.flight ? entity.transform.position.y : 0.0F);
        const glm::vec4 clip =
            viewProjection * glm::vec4{entity.transform.position.x,
                                       ground + entity.transform.position.y + height + 0.65F,
                                       entity.transform.position.z,
                                       1.0F};
        if (clip.w <= 0.0F)
            continue;
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        if (ndc.z < -1.0F || ndc.z > 1.0F)
            continue;
        const float screenX = (ndc.x + 1.0F) * 0.5F * viewportWidth_,
                    screenY = (1.0F - ndc.y) * 0.5F * viewportHeight_;
        if (screenX < 0.0F || screenX > viewportWidth_ || screenY < 0.0F ||
            screenY > viewportHeight_)
            continue;
        const float width = entity.unitControl ? 48.0F : 72.0F, left = screenX - width * 0.5F,
                    top = screenY - 4.0F;
        const float ratio =
            constructing
                ? std::clamp(entity.construction.powerProgress / entity.construction.powerRequired,
                             0.0F,
                             1.0F)
                : std::clamp(entity.health.current / entity.health.maximum, 0.0F, 1.0F);
        appendHudRectangle(healthBack,
                           left - 2.0F,
                           top - 2.0F,
                           left + width + 2.0F,
                           top + 8.0F,
                           viewportWidth_,
                           viewportHeight_);
        if (!constructing)
            appendHudRectangle(
                healthDamage, left, top, left + width, top + 6.0F, viewportWidth_, viewportHeight_);
        auto& progressVertices = constructing ? constructionProgress : healthRemaining;
        appendHudRectangle(progressVertices,
                           left,
                           top,
                           left + width * ratio,
                           top + 6.0F,
                           viewportWidth_,
                           viewportHeight_);
    }
    if (!healthBack.empty()) {
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        shaders_.use(hudProgram_);
        glBindVertexArray(hudVao_);
        glBindBuffer(GL_ARRAY_BUFFER, hudVbo_);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(glm::vec2), nullptr);
        const auto draw = [this](const std::vector<glm::vec2>& vertices, const glm::vec3& color) {
            glUniform3fv(shaders_.uniform(hudProgram_, "hudColor"), 1, glm::value_ptr(color));
            glBufferData(GL_ARRAY_BUFFER,
                         static_cast<GLsizeiptr>(vertices.size() * sizeof(glm::vec2)),
                         vertices.data(),
                         GL_DYNAMIC_DRAW);
            glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices.size()));
        };
        draw(healthBack, {0.01F, 0.015F, 0.02F});
        draw(healthDamage, {0.55F, 0.07F, 0.05F});
        draw(healthRemaining, {0.16F, 0.78F, 0.20F});
        draw(constructionProgress, {0.95F, 0.72F, 0.12F});
        glBindVertexArray(0);
        glEnable(GL_CULL_FACE);
        glEnable(GL_DEPTH_TEST);
    }
}

void Renderer::drawVegetation(const VegetationField& vegetation,
                              const CameraView& camera,
                              const Player* player) const {
    renderGraph_.enter(RenderPassKind::world);
    ProfileScope profile(profiler_, "render.vegetation");
    const glm::mat4 viewProjection = camera.viewProjection();
    vegetationCache_.beginFrame(vegetation, false);

    shaders_.use(modelProgram_);
    glUniform3fv(
        shaders_.uniform(modelProgram_, "cameraPosition"), 1, glm::value_ptr(camera.position));
    glUniform2fv(shaders_.uniform(modelProgram_, "fogRange"), 1, glm::value_ptr(worldFogRange()));
    glUniform1i(shaders_.uniform(modelProgram_, "rememberedEntity"), 0);
    glUniform1i(shaders_.uniform(modelProgram_, "visibilityMode"), player ? 2 : 0);
    glUniform1i(shaders_.uniform(modelProgram_, "explorationMap"), 7);
    glUniform1f(shaders_.uniform(modelProgram_, "explorationExtent"), visibilityTextureExtent_);
    const RenderMaterial& material = materials_.get(worldMaterial_);
    // Most natural ground-cover meshes use crossed alpha cards and need both faces.
    glDisable(GL_CULL_FACE);
    glUniform4fv(shaders_.uniform(modelProgram_, "materialTint"), 1, glm::value_ptr(material.tint));
    glUniform1f(shaders_.uniform(modelProgram_, "materialRoughness"), material.roughness);
    // V2 overview haze reaches farther than the former fixed vegetation cutoff.
    // Keep visible horizon groups in the cached draw instead of exposing a bare ring.
    const float renderDistance =
        terrain_.mode() == TerrainMode::v2 ? std::max(300.0F, worldFogRange().y) : 300.0F;
    struct DrawGroup {
        const Model* model{nullptr};
        std::vector<ModelInstanceRange> ranges;
    };
    std::map<std::uint32_t, DrawGroup> groups;
    const VegetationRenderCache::PrepareTransform prepare =
        [&](const VegetationInstance& instance, const EntityDefinition* definition, float baseY) {
            return groundedEntityTransform(terrain_, instance.transform, definition, 0, baseY);
        };
    for (std::size_t index = 0; index < vegetation.chunks().size(); ++index) {
        const VegetationChunk& chunk = vegetation.chunks()[index];
        const glm::vec2 delta = chunk.center - glm::vec2{camera.position.x, camera.position.z};
        const float maximumDistance = renderDistance + chunk.radius;
        if (glm::dot(delta, delta) > maximumDistance * maximumDistance)
            continue;
        for (const auto& [key, batch] :
             vegetationCache_.prepareChunk(index, chunk, resources_, prepare)) {
            if (!batch.model || !batch.count)
                continue;
            auto& group = groups[batch.buffer];
            group.model = batch.model;
            group.ranges.push_back({batch.first, static_cast<std::uint32_t>(batch.count)});
            vegetationCache_.recordSubmitted(batch.count);
        }
    }
    for (const auto& [buffer, group] : groups)
        group.model->drawInstancedRanges(modelBindings_, viewProjection, buffer, group.ranges);
    glEnable(GL_CULL_FACE);
}

void Renderer::drawDebugHud(const RtsCamera& camera, std::size_t entityCount) const {
    renderGraph_.enter(RenderPassKind::overlay);
    std::vector<glm::vec2> vertices;
    std::ostringstream fps;
    fps << std::fixed << std::setprecision(1) << framesPerSecond_;
    std::ostringstream cameraLine;
    cameraLine << std::fixed << std::setprecision(1) << camera.focus().x;
    std::ostringstream cameraZ;
    cameraZ << std::fixed << std::setprecision(1) << camera.focus().z;
    std::ostringstream counts;
    counts << entityCount;
    appendHudText(vertices,
                  Text::format("hud.fps", {fps.str()}),
                  14.0F,
                  14.0F,
                  2.0F,
                  viewportWidth_,
                  viewportHeight_);
    appendHudText(vertices,
                  Text::format("hud.camera", {cameraLine.str(), cameraZ.str()}),
                  14.0F,
                  34.0F,
                  2.0F,
                  viewportWidth_,
                  viewportHeight_);
    appendHudText(
        vertices,
        Text::format("hud.counts", {counts.str(), std::to_string(resources_.modelCount())}),
        14.0F,
        54.0F,
        2.0F,
        viewportWidth_,
        viewportHeight_);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    shaders_.use(hudProgram_);
    glUniform3f(shaders_.uniform(hudProgram_, "hudColor"), 0.95F, 0.98F, 0.82F);
    glBindVertexArray(hudVao_);
    glBindBuffer(GL_ARRAY_BUFFER, hudVbo_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(vertices.size() * sizeof(glm::vec2)),
                 vertices.data(),
                 GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(glm::vec2), nullptr);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices.size()));
    glBindVertexArray(0);
    drawText(Text::format("hud.fps", {fps.str()}), 14.0F, 14.0F, 2.0F);
    drawText(Text::format("hud.camera", {cameraLine.str(), cameraZ.str()}), 14.0F, 34.0F, 2.0F);
    drawText(Text::format("hud.counts", {counts.str(), std::to_string(resources_.modelCount())}),
             14.0F,
             54.0F,
             2.0F);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
}

void Renderer::drawVisionRanges(const CameraView& camera, const Entity* entity) const {
    renderGraph_.enter(RenderPassKind::overlay);
    if (!entity || !entity->unitControl || !entity->vision)
        return;
    const float elevation = terrain_.entityBaseHeight(
        entity->id, entity->transform.position.x, entity->transform.position.z);
    const float base = entity->vision.sightRange;
    const float effective = effectiveSightRange(base, elevation, entity->vision.heightBonus);
    constexpr int segments = 128;
    const auto drawCircle = [&](float radius, glm::vec3 color, float heightOffset) {
        std::vector<TerrainVertex> vertices;
        vertices.reserve(segments);
        for (int index = 0; index < segments; ++index) {
            const float angle = glm::two_pi<float>() * static_cast<float>(index) / segments;
            const float x = entity->transform.position.x + std::cos(angle) * radius,
                        z = entity->transform.position.z + std::sin(angle) * radius;
            vertices.push_back({{x, terrain_.heightAt(x, z) + heightOffset, z}, {0, 1, 0}, color});
        }
        shaders_.use(program_);
        const glm::mat4 viewProjection = camera.viewProjection();
        glUniformMatrix4fv(shaders_.uniform(program_, "viewProjection"),
                           1,
                           GL_FALSE,
                           glm::value_ptr(viewProjection));
        glUniform3fv(
            shaders_.uniform(program_, "cameraPosition"), 1, glm::value_ptr(camera.position));
        glUniform2f(shaders_.uniform(program_, "fogRange"), 10000.0F, 10001.0F);
        glUniform1i(shaders_.uniform(program_, "useExploration"), 0);
        glUniform1i(shaders_.uniform(program_, "terrainDebug"), 0);
        glBindVertexArray(hudVao_);
        glBindBuffer(GL_ARRAY_BUFFER, hudVbo_);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(vertices.size() * sizeof(TerrainVertex)),
                     vertices.data(),
                     GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glEnableVertexAttribArray(2);
        glDisableVertexAttribArray(3);
        glVertexAttrib4f(3, 0.0F, 0.0F, 0.0F, 0.0F);
        glVertexAttribPointer(0,
                              3,
                              GL_FLOAT,
                              GL_FALSE,
                              sizeof(TerrainVertex),
                              reinterpret_cast<void*>(offsetof(TerrainVertex, position)));
        glVertexAttribPointer(1,
                              3,
                              GL_FLOAT,
                              GL_FALSE,
                              sizeof(TerrainVertex),
                              reinterpret_cast<void*>(offsetof(TerrainVertex, normal)));
        glVertexAttribPointer(2,
                              3,
                              GL_FLOAT,
                              GL_FALSE,
                              sizeof(TerrainVertex),
                              reinterpret_cast<void*>(offsetof(TerrainVertex, color)));
        glLineWidth(3.0F);
        glDrawArrays(GL_LINE_LOOP, 0, segments);
    };
    drawCircle(base, {0.10F, 0.78F, 1.0F}, 0.18F);
    drawCircle(effective, {1.0F, 0.72F, 0.08F}, 0.24F);
    glLineWidth(1.0F);
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(2);
    glBindVertexArray(0);
}

void Renderer::drawResourceFieldDebug(const ResourceLayout& layout,
                                      const CameraView& camera) const {
    renderGraph_.enter(RenderPassKind::overlay);
    constexpr int segments = 64;
    const auto colorFor = [](const ResourceFieldId& id) {
        if (id.value.find("scrap") != std::string::npos)
            return glm::vec3{1.0F, 0.72F, 0.18F};
        if (id.value.find("oil") != std::string::npos)
            return glm::vec3{0.24F, 0.78F, 1.0F};
        if (id.value.find("uranium") != std::string::npos)
            return glm::vec3{0.30F, 1.0F, 0.34F};
        return glm::vec3{0.92F, 0.42F, 1.0F};
    };
    std::vector<TerrainVertex> lines;
    for (const GeneratedResourceField& field : layout.fields) {
        const glm::vec3 color = colorFor(field.definition);
        for (int index = 0; index < segments; ++index) {
            const float first = glm::two_pi<float>() * static_cast<float>(index) / segments;
            const float second = glm::two_pi<float>() * static_cast<float>(index + 1) / segments;
            for (const float angle : {first, second}) {
                const float x = field.center.x + std::cos(angle) * field.radius;
                const float z = field.center.y + std::sin(angle) * field.radius;
                lines.push_back({{x, terrain_.heightAt(x, z) + 0.28F, z}, {0, 1, 0}, color});
            }
        }
        constexpr float marker = 0.8F;
        const float y = terrain_.heightAt(field.center.x, field.center.y) + 0.34F;
        lines.push_back({{field.center.x - marker, y, field.center.y}, {0, 1, 0}, color});
        lines.push_back({{field.center.x + marker, y, field.center.y}, {0, 1, 0}, color});
        lines.push_back({{field.center.x, y, field.center.y - marker}, {0, 1, 0}, color});
        lines.push_back({{field.center.x, y, field.center.y + marker}, {0, 1, 0}, color});
    }
    for (const GeneratedResourceNode& node : layout.nodes) {
        const glm::vec3 color = colorFor(node.field);
        constexpr float marker = 0.45F;
        const float y = terrain_.heightAt(node.position.x, node.position.y) + 0.42F;
        lines.push_back(
            {{node.position.x - marker, y, node.position.y - marker}, {0, 1, 0}, color});
        lines.push_back(
            {{node.position.x + marker, y, node.position.y + marker}, {0, 1, 0}, color});
        lines.push_back(
            {{node.position.x - marker, y, node.position.y + marker}, {0, 1, 0}, color});
        lines.push_back(
            {{node.position.x + marker, y, node.position.y - marker}, {0, 1, 0}, color});
    }
    if (lines.empty())
        return;
    shaders_.use(program_);
    const glm::mat4 viewProjection = camera.viewProjection();
    glUniformMatrix4fv(
        shaders_.uniform(program_, "viewProjection"), 1, GL_FALSE, glm::value_ptr(viewProjection));
    glUniform3fv(shaders_.uniform(program_, "cameraPosition"), 1, glm::value_ptr(camera.position));
    glUniform2f(shaders_.uniform(program_, "fogRange"), 10000.0F, 10001.0F);
    glUniform1i(shaders_.uniform(program_, "useExploration"), 0);
    glUniform1i(shaders_.uniform(program_, "terrainDebug"), 0);
    glBindVertexArray(hudVao_);
    glBindBuffer(GL_ARRAY_BUFFER, hudVbo_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(lines.size() * sizeof(TerrainVertex)),
                 lines.data(),
                 GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glDisableVertexAttribArray(3);
    glVertexAttrib4f(3, 0.0F, 0.0F, 0.0F, 0.0F);
    glVertexAttribPointer(0,
                          3,
                          GL_FLOAT,
                          GL_FALSE,
                          sizeof(TerrainVertex),
                          reinterpret_cast<void*>(offsetof(TerrainVertex, position)));
    glVertexAttribPointer(1,
                          3,
                          GL_FLOAT,
                          GL_FALSE,
                          sizeof(TerrainVertex),
                          reinterpret_cast<void*>(offsetof(TerrainVertex, normal)));
    glVertexAttribPointer(2,
                          3,
                          GL_FLOAT,
                          GL_FALSE,
                          sizeof(TerrainVertex),
                          reinterpret_cast<void*>(offsetof(TerrainVertex, color)));
    glLineWidth(2.0F);
    glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(lines.size()));
    glLineWidth(1.0F);
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(2);
    glBindVertexArray(0);
}

void Renderer::drawTerrainDebugHud(glm::vec3 worldPosition, const ResourceLayout& resources) const {
    renderGraph_.enter(RenderPassKind::userInterface);
    const TerrainSample& sample = terrain_.sampleAt(worldPosition.x, worldPosition.z);
    const auto number = [](float value, int precision = 2) {
        std::ostringstream stream;
        stream << std::fixed << std::setprecision(precision) << value;
        return stream.str();
    };
    const auto traversal = [](TerrainTraversalClass value) {
        switch (value) {
        case TerrainTraversalClass::open:
            return "open";
        case TerrainTraversalClass::difficult:
            return "difficult";
        case TerrainTraversalClass::impassable:
            return "impassable";
        }
        return "unknown";
    };
    const auto buildability = [](TerrainBuildabilityClass value) {
        switch (value) {
        case TerrainBuildabilityClass::buildable:
            return "buildable";
        case TerrainBuildabilityClass::restricted:
            return "restricted";
        case TerrainBuildabilityClass::forbidden:
            return "forbidden";
        }
        return "unknown";
    };

    const glm::vec2 cursor{worldPosition.x, worldPosition.z};
    std::vector<std::string> containingFields;
    const GeneratedResourceNode* nearestNode = nullptr;
    float nearestNodeDistance = std::numeric_limits<float>::max();
    for (const GeneratedResourceField& field : resources.fields)
        if (glm::distance(cursor, field.center) <= field.radius)
            containingFields.push_back(field.definition.value);
    for (const GeneratedResourceNode& node : resources.nodes) {
        const float distance = glm::distance(cursor, node.position);
        if (distance < nearestNodeDistance) {
            nearestNodeDistance = distance;
            nearestNode = &node;
        }
    }
    std::ostringstream fieldNames;
    for (std::size_t index = 0; index < containingFields.size(); ++index) {
        if (index)
            fieldNames << ", ";
        fieldNames << containingFields[index];
    }
    const std::vector<std::string> lines{
        Text::get("terrain_debug.title"),
        Text::format("terrain_debug.cursor",
                     {number(worldPosition.x),
                      number(sample.baseHeight),
                      number(worldPosition.z),
                      number(sample.slopeDegrees)}),
        Text::format("terrain_debug.identity", {sample.biome.value, sample.surface.value}),
        Text::format("terrain_debug.rules",
                     {traversal(sample.traversal), buildability(sample.buildability)}),
        Text::format("terrain_debug.fields_a",
                     {number(sample.continentalness, 3), number(sample.erosion, 3)}),
        Text::format(
            "terrain_debug.fields_b",
            {number(sample.peaks, 3), number(sample.moisture, 3), number(sample.temperature, 3)}),
        Text::format(
            "terrain_debug.landforms_a",
            {number(sample.plains, 3), number(sample.hills, 3), number(sample.mountainBelt, 3)}),
        Text::format("terrain_debug.landforms_b",
                     {number(sample.rockyOutcrops, 3),
                      number(sample.coastalShelf, 3),
                      number(sample.basin, 3)}),
        Text::format("terrain_debug.water",
                     {number(terrain_.waterLevel()),
                      number(sample.waterDepth),
                      sample.submerged ? "yes" : "no"}),
        Text::format("terrain_debug.hydrology",
                     {number(sample.waterSurfaceHeight),
                      number(sample.drainage, 3),
                      sample.river                           ? "river"
                      : sample.lake                          ? "lake"
                      : sample.waterKind == WaterKind::ocean ? "ocean"
                      : sample.wetland                       ? "wetland"
                                                             : "none",
                      number(sample.waterCoverage, 3)}),
        Text::format("terrain_debug.river",
                     {number(sample.riverDistance, 2),
                      number(sample.riverHalfWidth, 2),
                      std::to_string(sample.streamOrder),
                      sample.floodplain ? "yes" : "no"}),
        Text::format("terrain_debug.river_zones",
                     {sample.riverBank ? "yes" : "no",
                      sample.confluence ? "yes" : "no",
                      sample.estuary ? "yes" : "no",
                      sample.sediment ? "yes" : "no"}),
        Text::format("terrain_debug.domains",
                     {number(sample.movementCosts[0]),
                      number(sample.movementCosts[1]),
                      number(sample.movementCosts[2])}),
        Text::format("terrain_debug.grid", {number(Terrain::semanticCellSize, 1)}),
        Text::format("terrain_debug.resource_fields",
                     {std::to_string(resources.fields.size()),
                      fieldNames.str().empty() ? "none" : fieldNames.str()}),
        Text::format("terrain_debug.resource_node",
                     {nearestNode ? nearestNode->archetype.value : "none",
                      nearestNode ? number(nearestNodeDistance, 1) : "-"})};
    drawDiagnosticPanel(lines, {1.0F, 0.82F, 0.28F}, 780.0F);
}

void Renderer::drawWaterDebugHud(glm::vec3 worldPosition, int mode) const {
    renderGraph_.enter(RenderPassKind::userInterface);
    const TerrainSample& sample = terrain_.sampleAt(worldPosition.x, worldPosition.z);
    const float generatedSurface =
        terrain_.generatedWaterSurfaceAt(worldPosition.x, worldPosition.z);
    const float generatedCoverage =
        terrain_.generatedWaterCoverageAt(worldPosition.x, worldPosition.z);
    const float generatedDepth = std::max(0.0F, generatedSurface - sample.baseHeight);
    const float smoothedDepth = std::max(0.0F, sample.waterSurfaceHeight - sample.baseHeight);
    const glm::vec2 flow = terrain_.riverFlowAt(worldPosition.x, worldPosition.z);
    const auto number = [](float value, int precision = 3) {
        std::ostringstream stream;
        stream << std::fixed << std::setprecision(precision) << value;
        return stream.str();
    };
    const char* modeName = mode == 1   ? "RAW GENERATION"
                           : mode == 2 ? "SMOOTHED RESULT"
                                       : "SMOOTHING DIFFERENCE";
    const std::vector<std::string> lines{
        std::string{"WATER DEBUG - "} + modeName + "  F6 TO CYCLE",
        "CURSOR  X " + number(worldPosition.x, 2) + "  Z " + number(worldPosition.z, 2),
        "GENERATED  SURFACE " + number(generatedSurface) + "  DEPTH " + number(generatedDepth) +
            "  COVERAGE " + number(generatedCoverage),
        "SMOOTHED   SURFACE " + number(sample.waterSurfaceHeight) + "  DEPTH " +
            number(smoothedDepth) + "  COVERAGE " + number(sample.waterCoverage),
        "DELTA      SURFACE " + number(sample.waterSurfaceHeight - generatedSurface) + "  DEPTH " +
            number(smoothedDepth - generatedDepth),
        "FLOW       X " + number(flow.x) + "  Z " + number(flow.y) + "  LENGTH " +
            number(glm::length(flow))};
    drawDiagnosticPanel(lines, {0.25F, 0.82F, 1.0F}, 780.0F);
}

void Renderer::drawDetailedDebugHud(const CameraView& camera,
                                    const Entity* entity,
                                    const Player* player,
                                    std::uint32_t seed,
                                    std::uint64_t tick,
                                    std::size_t entityCount,
                                    const std::string& navigationDiagnostics) const {
    renderGraph_.enter(RenderPassKind::userInterface);
    (void)player;
    const auto number = [](float value) {
        std::ostringstream stream;
        stream << std::fixed << std::setprecision(3) << value;
        return stream.str();
    };
    const auto vector = [&](glm::vec3 value) {
        return "[" + number(value.x) + ", " + number(value.y) + ", " + number(value.z) + "]";
    };
    std::vector<std::string> lines{
        Text::get("debug.title"),
        Text::format(
            "debug.camera",
            {number(camera.position.x), number(camera.position.y), number(camera.position.z)}),
        Text::format("debug.target",
                     {number(camera.target.x), number(camera.target.y), number(camera.target.z)}),
        Text::format("debug.world", {std::to_string(seed), std::to_string(tick)}),
        Text::format("debug.performance",
                     {number(framesPerSecond_),
                      std::to_string(entityCount),
                      std::to_string(resources_.modelCount())})};
    lines.push_back("TIMINGS (last / average / peak ms)");
    for (const ProfileMetric& metric : profiler_.snapshot()) {
        std::ostringstream timing;
        timing << "  " << metric.name << ": " << std::fixed << std::setprecision(2)
               << metric.lastMilliseconds << " / " << metric.averageMilliseconds << " / "
               << metric.peakMilliseconds;
        lines.push_back(timing.str());
    }
    lines.push_back("  navigation: " + navigationDiagnostics);
    const FoundationUpdateDiagnostics& foundationProfile = terrain_.foundationDiagnostics();
    {
        std::ostringstream timing;
        timing << "  terrain.foundations: " << std::fixed << std::setprecision(2)
               << foundationProfile.lastMilliseconds << " / peak "
               << foundationProfile.peakMilliseconds << " ms, reset vertices "
               << foundationProfile.lastResetVertices << ", rebuilds "
               << foundationProfile.rebuildCount;
        lines.push_back(timing.str());
    }
    if (entity) {
        const char* kinds[] = {"decoration", "unit", "building", "resource"};
        lines.push_back("ENTITY (saved component state)");
        lines.push_back("Identity");
        lines.push_back("  id: " + std::to_string(entity->id));
        lines.push_back("  archetype: " + entity->archetype.value);
        lines.push_back("  presentation: " + entity->presentation.value);
        lines.push_back("  kind: " + std::string(kinds[static_cast<unsigned>(entity->kind)]));
        lines.push_back("  owner: " + std::to_string(entity->authority.owner));
        lines.push_back("Transform");
        lines.push_back("  position: " + vector(entity->transform.position));
        lines.push_back("  rotation: " + vector(entity->transform.rotationDegrees));
        lines.push_back("  scale: " + vector(entity->transform.scale));
        if (entity->health) {
            lines.push_back("Health");
            lines.push_back("  current [saved]: " + number(entity->health.current));
            lines.push_back("  maximum [saved]: " + number(entity->health.maximum));
        }
        if (entity->vision) {
            lines.push_back("Vision");
            lines.push_back("  range [resolved]: " + number(entity->vision.sightRange));
        }
        if (entity->unitControl) {
            lines.push_back("Unit");
            lines.push_back("  controller [saved]: " +
                            std::to_string(entity->authority.directController));
            lines.push_back("  order [saved]: " +
                            std::to_string(static_cast<unsigned>(entity->unitControl.order)));
            lines.push_back("  orderTarget [saved]: " +
                            std::to_string(entity->unitControl.orderTarget));
            lines.push_back("  movementSpeed [resolved]: " +
                            number(entity->unitControl.movementSpeed));
        }
        if (entity->gatherer) {
            lines.push_back("Gatherer");
            lines.push_back("  carriedResource [saved]: " + entity->gatherer.carriedResource);
            lines.push_back("  carriedAmount [saved]: " + number(entity->gatherer.carriedAmount));
            lines.push_back("  capacity [resolved]: " + number(entity->gatherer.carryCapacity));
            lines.push_back("  rate [resolved]: " + number(entity->gatherer.gatherPerSecond));
        }
        if (entity->battery) {
            lines.push_back("Battery");
            lines.push_back("  charge [saved]: " + number(entity->battery.charge));
            lines.push_back("  capacity [resolved]: " + number(entity->battery.capacity));
            lines.push_back("  reserve [resolved]: " + number(entity->battery.reserveThreshold));
            lines.push_back("  returningToCharge [saved]: " +
                            std::string(entity->battery.returningToCharge ? "true" : "false"));
            lines.push_back("  chargerTarget [saved]: " +
                            std::to_string(entity->battery.chargerTarget));
            lines.push_back("  recoveryReason [saved]: " +
                            std::to_string(static_cast<unsigned>(entity->battery.recoveryReason)));
            lines.push_back("  suspendedOrder [saved]: " +
                            std::to_string(static_cast<unsigned>(entity->battery.suspendedOrder)));
            lines.push_back("  suspendedTarget [saved]: " +
                            std::to_string(entity->battery.suspendedTarget));
        }
        if (entity->combat) {
            lines.push_back("Combat");
            lines.push_back("  damage [resolved]: " + number(entity->combat.damage));
            lines.push_back("  range [resolved]: " + number(entity->combat.range));
        }
        if (entity->resource) {
            lines.push_back("Resource");
            lines.push_back("  type [saved]: " + entity->resource.type);
            lines.push_back("  remaining [saved]: " + number(entity->resource.remaining));
        }
        if (entity->production) {
            lines.push_back("Production");
            lines.push_back("  speedMultiplier [saved]: " +
                            number(entity->production.productionSpeedMultiplier));
            lines.push_back("  speedUpgrades [saved]: " +
                            std::to_string(entity->production.productionSpeedUpgrades));
            lines.push_back("  queue [saved]: " + std::to_string(entity->production.queue.size()));
        }
        if (entity->buildingUpgrades) {
            lines.push_back("Building upgrades");
            lines.push_back("  level [saved]: " + std::to_string(entity->buildingUpgrades.level));
        }
        if (entity->upgrades) {
            lines.push_back("Selectable upgrades");
            if (entity->upgrades.levels.empty())
                lines.push_back("  none configured");
            for (const auto& [id, level] : entity->upgrades.levels)
                lines.push_back("  " + id + ": " + std::to_string(level));
        }
    } else
        lines.push_back(Text::get("debug.no_entity"));
    if (entity && entity->vision) {
        const float elevation = terrain_.entityBaseHeight(
            entity->id, entity->transform.position.x, entity->transform.position.z);
        lines.push_back("  terrainHeight: " + number(elevation));
        lines.push_back("  effectiveRange [height modified]: " +
                        number(effectiveSightRange(entity->vision.sightRange, elevation, entity->vision.heightBonus)));
        lines.push_back("  circles: cyan=unit range, yellow=height modified");
    }
    drawDiagnosticPanel(lines, {0.20F, 0.82F, 0.94F}, 1160.0F);
}

void Renderer::drawUnitFormationPreview(const std::vector<FormationSlot>& slots, const CameraView& camera) const {
    if (slots.empty()) return;
    renderGraph_.enter(RenderPassKind::overlay);
    RenderPass pass(RenderPassKind::overlay);
    std::vector<TerrainVertex> vertices;
    const auto line=[&](glm::vec2 a,glm::vec2 b,glm::vec3 color) {
        // Subdivide so the destination markers follow hills instead of clipping through them.
        const int steps=std::max(1,static_cast<int>(std::ceil(glm::length(b-a))));
        for (int i=0;i<steps;++i)
            for (float t:{static_cast<float>(i)/steps,static_cast<float>(i+1)/steps}) {
                const auto p=glm::mix(a,b,t);
                vertices.push_back({{p.x,terrain_.heightAt(p.x,p.y)+.3F,p.y},{0,1,0},color});
            }
    };
    for (const auto& slot:slots) {
        const glm::vec2 center{slot.position.x,slot.position.z};
        const auto color=!slot.valid ? glm::vec3{1,.25F,.15F} : slot.adjusted ? glm::vec3{1,.75F,.2F} : glm::vec3{.2F,1,.85F};
        const float radius=std::max(.8F,slot.radius);
        for (int i=0;i<16;++i) {
            const float a=i*glm::two_pi<float>()/16,b=(i+1)*glm::two_pi<float>()/16;
            line(center+glm::vec2{std::cos(a),std::sin(a)}*radius,center+glm::vec2{std::cos(b),std::sin(b)}*radius,color);
        }
        const float angle=glm::radians(slot.facingDegrees);
        const glm::vec2 forward{std::sin(angle),std::cos(angle)},right{forward.y,-forward.x};
        const auto tip=center+forward*(radius+2.F);
        line(center,tip,color);
        line(tip,tip-forward+right*.7F,color); line(tip,tip-forward-right*.7F,color);
    }
    shaders_.use(powerOverlayProgram_);
    const auto matrix=camera.viewProjection();
    glUniformMatrix4fv(shaders_.uniform(powerOverlayProgram_,"viewProjection"),1,GL_FALSE,glm::value_ptr(matrix));
    glUniform1i(shaders_.uniform(powerOverlayProgram_,"clipPlacementDisk"),0);
    glUniform1f(shaders_.uniform(powerOverlayProgram_,"overlayAlpha"),1);
    glBindVertexArray(hudVao_); glBindBuffer(GL_ARRAY_BUFFER,hudVbo_);
    glBufferData(GL_ARRAY_BUFFER,static_cast<GLsizeiptr>(vertices.size()*sizeof(TerrainVertex)),vertices.data(),GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(2);
    glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,sizeof(TerrainVertex),reinterpret_cast<void*>(offsetof(TerrainVertex,position)));
    glVertexAttribPointer(2,3,GL_FLOAT,GL_FALSE,sizeof(TerrainVertex),reinterpret_cast<void*>(offsetof(TerrainVertex,color)));
    glDepthMask(GL_FALSE); glLineWidth(2);
    glDrawArrays(GL_LINES,0,static_cast<GLsizei>(vertices.size()));
    glLineWidth(1); glDepthMask(GL_TRUE); glDisableVertexAttribArray(2); glBindVertexArray(0);
}

void Renderer::drawPowerRanges(const World& world, const CameraView& camera, PlayerId owner) const {
    renderGraph_.enter(RenderPassKind::overlay);
    constexpr int segments = 96;
    constexpr int radialSteps = 8;
    std::vector<TerrainVertex> fill;
    std::vector<TerrainVertex> outline;
    const glm::vec3 color{0.16F, 0.92F, 0.32F};
    const auto appendDisc = [&](glm::vec3 center, float radius) {
        if (radius <= 0.0F)
            return;
        fill.reserve(fill.size() + segments * radialSteps * 6);
        outline.reserve(outline.size() + segments * 2);
        for (int ring = 0; ring < radialSteps; ++ring) {
            const float innerRadius = radius * static_cast<float>(ring) / radialSteps;
            const float outerRadius = radius * static_cast<float>(ring + 1) / radialSteps;
            for (int index = 0; index < segments; ++index) {
                const float first = glm::two_pi<float>() * static_cast<float>(index) / segments;
                const float second =
                    glm::two_pi<float>() * static_cast<float>(index + 1) / segments;
                const auto vertex = [&](float distance, float angle) {
                    const float x = center.x + std::cos(angle) * distance;
                    const float z = center.z + std::sin(angle) * distance;
                    return TerrainVertex{{x, terrain_.heightAt(x, z) + 0.22F, z}, {0, 1, 0}, color};
                };
                const TerrainVertex innerFirst = vertex(innerRadius, first);
                const TerrainVertex outerFirst = vertex(outerRadius, first);
                const TerrainVertex outerSecond = vertex(outerRadius, second);
                const TerrainVertex innerSecond = vertex(innerRadius, second);
                fill.insert(
                    fill.end(),
                    {innerFirst, outerFirst, outerSecond, innerFirst, outerSecond, innerSecond});
            }
        }
        for (int index = 0; index < segments; ++index) {
            const float first = glm::two_pi<float>() * static_cast<float>(index) / segments;
            const float second = glm::two_pi<float>() * static_cast<float>(index + 1) / segments;
            for (float angle : {first, second}) {
                const float x = center.x + std::cos(angle) * radius;
                const float z = center.z + std::sin(angle) * radius;
                outline.push_back({{x, terrain_.heightAt(x, z) + 0.28F, z}, {0, 1, 0}, color});
            }
        }
    };
    for (const Entity& entity : world.entities()) {
        if (entity.authority.owner != owner || !entity.power ||
            entity.power.connectionRange <= 0.0F)
            continue;
        appendDisc(entity.transform.position, entity.power.connectionRange);
    }
    if (fill.empty())
        return;
    shaders_.use(powerOverlayProgram_);
    const glm::mat4 viewProjection = camera.viewProjection();
    glUniformMatrix4fv(shaders_.uniform(powerOverlayProgram_, "viewProjection"),
                       1,
                       GL_FALSE,
                       glm::value_ptr(viewProjection));
    glBindVertexArray(hudVao_);
    glBindBuffer(GL_ARRAY_BUFFER, hudVbo_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(fill.size() * sizeof(TerrainVertex)),
                 fill.data(),
                 GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(0,
                          3,
                          GL_FLOAT,
                          GL_FALSE,
                          sizeof(TerrainVertex),
                          reinterpret_cast<void*>(offsetof(TerrainVertex, position)));
    glVertexAttribPointer(2,
                          3,
                          GL_FLOAT,
                          GL_FALSE,
                          sizeof(TerrainVertex),
                          reinterpret_cast<void*>(offsetof(TerrainVertex, color)));
    glDepthMask(GL_FALSE);
    glUniform1f(shaders_.uniform(powerOverlayProgram_, "overlayAlpha"), 0.14F);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(fill.size()));
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(outline.size() * sizeof(TerrainVertex)),
                 outline.data(),
                 GL_DYNAMIC_DRAW);
    glUniform1f(shaders_.uniform(powerOverlayProgram_, "overlayAlpha"), 0.72F);
    glLineWidth(2.0F);
    glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(outline.size()));
    glLineWidth(1.0F);
    glDepthMask(GL_TRUE);
    glDisableVertexAttribArray(2);
    glBindVertexArray(0);
}

void Renderer::drawBuildingPlacementPreview(glm::vec2 center,
                                            const TerrainFootprint& footprint,
                                            const TerrainPlacementProfile& profile,
                                            const TerrainPlacementResult& result,
                                            bool valid,
                                            const CameraView& camera) const {
    ProfileScope profileTiming(profiler_, "render.placement_overlay");
    renderGraph_.enter(RenderPassKind::overlay);
    RenderPass pass(RenderPassKind::overlay);
    struct OverlayVertex {
        glm::vec3 position, color;
    };
    auto& cache = placementPreview_;
    const bool changed =
        !cache.initialized || cache.center != center || cache.footprint != footprint ||
        cache.profile != profile || cache.valid != valid || cache.fit.height != result.fit.height ||
        cache.fit.gradient != result.fit.gradient || cache.fit.valid != result.fit.valid ||
        cache.terrainRevision != terrain_.placementRevision() || cache.geometry != result.geometry;
    if (changed) {
        cache.initialized = true;
        cache.center = center;
        cache.footprint = footprint;
        cache.profile = profile;
        cache.valid = valid;
        cache.fit = result.fit;
        cache.terrainRevision = terrain_.placementRevision();
        cache.geometry = result.geometry;
        const bool circle = footprint.shape == FootprintShape::circle;
        const auto extent = circle ? glm::vec2{footprint.radius} : footprint.halfExtents;
        const float angle = glm::radians(footprint.rotationDegrees);
        const float c = std::cos(angle), s = std::sin(angle);
        const auto world = [&](glm::vec2 p) {
            return center + glm::vec2{c * p.x - s * p.y, s * p.x + c * p.y};
        };
        const float plane =
            result.fit.valid ? result.fit.height : terrain_.heightAt(center.x, center.y);
        const bool v2 = terrain_.mode() == TerrainMode::v2;
        const auto height = [&](glm::vec2 p) {
            return plane + glm::dot(result.fit.gradient, p - center);
        };
        const glm::vec3 green{.22F, .85F, .64F}, amber{1, .65F, .18F}, red{1, .24F, .16F},
            cyan{.25F, .8F, 1};
        std::vector<OverlayVertex> fill, structure, lines;
        const auto vertex = [](glm::vec2 p, float h, glm::vec3 color) {
            return OverlayVertex{{p.x, h, p.y}, color};
        };
        const auto triangle = [&](glm::vec2 a, glm::vec2 b, glm::vec2 d) {
            const auto middle = (a + b + d) / 3.0F;
            const bool supported =
                terrain_.waterCoverageAt(middle.x, middle.y) <= .01F &&
                (!v2 || (std::abs(terrain_.heightAt(middle.x, middle.y) - height(middle)) <=
                             profile.supportHeightTolerance + 1e-5F &&
                         terrain_.sampleAt(middle.x, middle.y).slopeDegrees <=
                             footprint.maximumTiltDegrees));
            // This is a visual sample, not the exact clipped-area acceptance test above.
            const auto color = supported ? green : amber;
            for (const auto p : {a, b, d})
                fill.push_back(vertex(p, height(p) + .055F, color));
        };
        if (v2 && result.geometry) {
            const auto emit =
                [&](const surface_geometry::Polygon& polygon, glm::vec3 color, float lift) {
                    for (std::size_t i = 1; i + 1 < polygon.size(); ++i)
                        for (const auto local : {polygon[0], polygon[i], polygon[i + 1]}) {
                            const auto p = world(glm::vec2{local});
                            fill.push_back(vertex(p, height(p) + lift, color));
                        }
                };
            for (const auto& polygon : result.geometry->unsupported)
                emit(polygon, amber, .05F);
            for (const auto& polygon : result.geometry->supported)
                emit(polygon, green, .055F);
        } else if (circle) {
            constexpr int segments = 64, rings = 8;
            for (int ring = 0; ring < rings; ++ring)
                for (int i = 0; i < segments; ++i) {
                    const float a = glm::two_pi<float>() * i / segments,
                                b = glm::two_pi<float>() * (i + 1) / segments;
                    const float inner = extent.x * ring / rings,
                                outer = extent.x * (ring + 1) / rings;
                    const auto p = world(glm::vec2{std::cos(a), std::sin(a)} * inner);
                    const auto q = world(glm::vec2{std::cos(a), std::sin(a)} * outer);
                    const auto r = world(glm::vec2{std::cos(b), std::sin(b)} * outer);
                    const auto t = world(glm::vec2{std::cos(b), std::sin(b)} * inner);
                    triangle(p, q, r);
                    triangle(p, r, t);
                }
        } else {
            const int nx = std::max(1, static_cast<int>(std::ceil(extent.x * 2 / .75F)));
            const int nz = std::max(1, static_cast<int>(std::ceil(extent.y * 2 / .75F)));
            for (int z = 0; z < nz; ++z)
                for (int x = 0; x < nx; ++x) {
                    const auto p = [&](int ix, int iz) {
                        return world({-extent.x + 2 * extent.x * ix / nx,
                                      -extent.y + 2 * extent.y * iz / nz});
                    };
                    triangle(p(x, z), p(x + 1, z), p(x + 1, z + 1));
                    triangle(p(x, z), p(x + 1, z + 1), p(x, z + 1));
                }
        }
        std::vector<glm::vec2> perimeter;
        if (circle) {
            const int n =
                std::max(32, static_cast<int>(std::ceil(glm::two_pi<float>() * extent.x / .75F)));
            for (int i = 0; i < n; ++i) {
                const float a = glm::two_pi<float>() * i / n;
                perimeter.push_back(world({std::cos(a) * extent.x, std::sin(a) * extent.x}));
            }
        } else {
            const std::array<glm::vec2, 4> corners{{{-extent.x, -extent.y},
                                                    {extent.x, -extent.y},
                                                    {extent.x, extent.y},
                                                    {-extent.x, extent.y}}};
            for (int edge = 0; edge < 4; ++edge) {
                const auto a = corners[edge], b = corners[(edge + 1) % 4];
                const int n = std::max(1, static_cast<int>(std::ceil(glm::distance(a, b) / .75F)));
                for (int i = 0; i < n; ++i)
                    perimeter.push_back(world(glm::mix(a, b, static_cast<float>(i) / n)));
            }
        }
        for (std::size_t i = 0; i < perimeter.size(); ++i) {
            const auto a = perimeter[i], b = perimeter[(i + 1) % perimeter.size()];
            lines.push_back(vertex(a, height(a) + .09F, valid ? green : red));
            lines.push_back(vertex(b, height(b) + .09F, valid ? green : red));
        }
        if (v2 && result.fit.valid && profile.support != TerrainBuildingSupport::floating) {
            TerrainFoundation foundation = result.leveling.value_or(
                TerrainFoundation{0, {center.x, plane, center.y}, footprint, result.fit.gradient});
            foundation.requiresSlab =
                result.requiresScaffold();
            const auto geometry = buildScaffoldGeometry(terrain_, foundation);
            for (auto index : geometry.indices) {
                const auto& v = geometry.vertices[index];
                // The filled footprint already shows the capped deck. Reveal its actual supports.
                if (v.stage < .78F)
                    structure.push_back({v.position, cyan});
            }
        }
        if (!cache.buffers[0])
            glGenBuffers(3, cache.buffers.data());
        const std::array<const std::vector<OverlayVertex>*, 3> batches{&fill, &structure, &lines};
        for (std::size_t i = 0; i < batches.size(); ++i) {
            cache.counts[i] = batches[i]->size();
            glBindBuffer(GL_ARRAY_BUFFER, cache.buffers[i]);
            glBufferData(GL_ARRAY_BUFFER,
                         static_cast<GLsizeiptr>(cache.counts[i] * sizeof(OverlayVertex)),
                         batches[i]->data(),
                         GL_DYNAMIC_DRAW);
        }
    }
    shaders_.use(powerOverlayProgram_);
    const auto matrix = camera.viewProjection();
    glUniformMatrix4fv(shaders_.uniform(powerOverlayProgram_, "viewProjection"),
                       1,
                       GL_FALSE,
                       glm::value_ptr(matrix));
    glBindVertexArray(hudVao_);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(2);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glUniform2fv(
        shaders_.uniform(powerOverlayProgram_, "placementCenter"), 1, glm::value_ptr(center));
    glUniform1f(shaders_.uniform(powerOverlayProgram_, "placementRadius"), footprint.radius);
    const auto draw = [&](std::size_t index, GLenum mode, float alpha) {
        glBindBuffer(GL_ARRAY_BUFFER, cache.buffers[index]);
        glVertexAttribPointer(0,
                              3,
                              GL_FLOAT,
                              GL_FALSE,
                              sizeof(OverlayVertex),
                              reinterpret_cast<void*>(offsetof(OverlayVertex, position)));
        glVertexAttribPointer(2,
                              3,
                              GL_FLOAT,
                              GL_FALSE,
                              sizeof(OverlayVertex),
                              reinterpret_cast<void*>(offsetof(OverlayVertex, color)));
        glUniform1i(shaders_.uniform(powerOverlayProgram_, "clipPlacementDisk"),
                    index == 0 && footprint.shape == FootprintShape::circle);
        glUniform1f(shaders_.uniform(powerOverlayProgram_, "overlayAlpha"), alpha);
        glDrawArrays(mode, 0, static_cast<GLsizei>(cache.counts[index]));
    };
    draw(0, GL_TRIANGLES, .16F);
    draw(1, GL_TRIANGLES, .48F);
    glLineWidth(2);
    draw(2, GL_LINES, .85F);
    glUniform1i(shaders_.uniform(powerOverlayProgram_, "clipPlacementDisk"), 0);
    glLineWidth(1);
    glDepthMask(GL_TRUE);
    glDisableVertexAttribArray(2);
    glBindVertexArray(0);
}

void Renderer::drawPowerPlacementConnection(const CameraView& camera,
                                            const Entity& placementPreview,
                                            const Entity& endpoint,
                                            const Entity& rangeAnchor) const {
    const PlayerId owner = placementPreview.authority.owner;
    const float range = powerPlacementRange(placementPreview, rangeAnchor, owner);
    if (range <= 0.0F)
        return;
    const float endpointRange = powerPlacementRange(placementPreview, endpoint, owner);
    const glm::vec2 delta{placementPreview.transform.position.x - endpoint.transform.position.x,
                          placementPreview.transform.position.z - endpoint.transform.position.z};
    const bool connected =
        endpointRange > 0.0F && glm::dot(delta, delta) <= endpointRange * endpointRange;
    renderGraph_.enter(RenderPassKind::overlay);
    constexpr int samples = 32;
    std::vector<TerrainVertex> line;
    line.reserve(320);
    const glm::vec3 color =
        connected ? glm::vec3{0.16F, 1.0F, 0.36F} : glm::vec3{1.0F, 0.65F, 0.18F};
    const auto appendVertex = [&](float x, float z) {
        line.push_back({{x, terrain_.heightAt(x, z) + 0.42F, z}, {0, 1, 0}, color});
    };
    const auto circle = [&](glm::vec3 center, float radius, int segments) {
        for (int i = 0; i < segments; ++i)
            for (int edge : {i, i + 1}) {
                const float angle = glm::two_pi<float>() * edge / segments;
                appendVertex(center.x + std::cos(angle) * radius,
                             center.z + std::sin(angle) * radius);
            }
    };
    circle(rangeAnchor.transform.position, range, 96);
    circle(endpoint.transform.position, 1.0F, 16);
    if (connected)
        for (int index = 0; index < samples - 1; ++index)
            for (int edge : {index, index + 1}) {
                const auto position = glm::mix(placementPreview.transform.position,
                                               endpoint.transform.position,
                                               static_cast<float>(edge) / (samples - 1));
                appendVertex(position.x, position.z);
            }
    shaders_.use(powerOverlayProgram_);
    const glm::mat4 viewProjection = camera.viewProjection();
    glUniformMatrix4fv(shaders_.uniform(powerOverlayProgram_, "viewProjection"),
                       1,
                       GL_FALSE,
                       glm::value_ptr(viewProjection));
    glUniform1f(shaders_.uniform(powerOverlayProgram_, "overlayAlpha"), 0.92F);
    glBindVertexArray(hudVao_);
    glBindBuffer(GL_ARRAY_BUFFER, hudVbo_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(line.size() * sizeof(TerrainVertex)),
                 line.data(),
                 GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(0,
                          3,
                          GL_FLOAT,
                          GL_FALSE,
                          sizeof(TerrainVertex),
                          reinterpret_cast<void*>(offsetof(TerrainVertex, position)));
    glVertexAttribPointer(2,
                          3,
                          GL_FLOAT,
                          GL_FALSE,
                          sizeof(TerrainVertex),
                          reinterpret_cast<void*>(offsetof(TerrainVertex, color)));
    glDepthMask(GL_FALSE);
    glLineWidth(3.0F);
    glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(line.size()));
    glLineWidth(1.0F);
    glDepthMask(GL_TRUE);
    glDisableVertexAttribArray(2);
    glBindVertexArray(0);
}

void Renderer::drawPowerCables(const World& world,
                               const CameraView& camera,
                               const Player* player,
                               bool powerOverlayVisible) const {
    // The overlay recolors this same world geometry; depth/occlusion remain unchanged.
    // Never reveal an enemy's hidden network.
    if (!player)
        return;
    std::vector<TerrainVertex> vertices;
    constexpr int segments = 12;
    const auto attachment = [&](const Entity& entity) {
        const auto* definition = resources_.entityDefinition(entity.renderId());
        const float height = definition ? definition->selectionHeight * 0.8F : 2.0F;
        return glm::vec3{entity.transform.position.x,
                         terrain_.entityBaseHeight(
                             entity.id, entity.transform.position.x, entity.transform.position.z) +
                             height,
                         entity.transform.position.z};
    };
    for (const auto& source : world.entities()) {
        if (!source.power || source.authority.owner != player->id)
            continue;
        for (EntityId id : source.power.connections) {
            if (id <= source.id)
                continue;
            const auto* target = world.findEntity(id);
            if (!target || !target->power || target->authority.owner != player->id)
                continue;
            const glm::vec3 start = attachment(source), end = attachment(*target);
            const float distance = glm::length(end - start);
            if (distance < 0.01F ||
                !visibleSphere(camera.viewProjection(), (start + end) * 0.5F, distance * 0.5F + 2))
                continue;
            const bool planned = !isOperational(source) || !isOperational(*target);
            glm::vec3 color =
                planned ? glm::vec3{0.22F, 0.48F, 0.53F} : glm::vec3{0.19F, 0.17F, 0.12F};
            if (powerOverlayVisible && !planned) {
                const bool connected = source.power.enabled && target->power.enabled &&
                                       source.power.gridId != 0 && source.power.gridId == target->power.gridId;
                const bool underpowered = source.power.state == PowerOperationalState::underpowered ||
                                          target->power.state == PowerOperationalState::underpowered;
                color = !connected ? glm::vec3{0.95F, 0.28F, 0.18F}
                        : underpowered ? glm::vec3{0.96F, 0.62F, 0.12F}
                                       : glm::vec3{0.18F, 0.90F, 0.32F};
            }
            const auto point = [&](float t) {
                auto position = glm::mix(start, end, t);
                position.y -= std::min(distance * 0.05F, 1.2F) * 4 * t * (1 - t);
                return position;
            };
            for (int segment = 0; segment < segments; ++segment) {
                if (planned && segment % 2)
                    continue;
                const auto a = point(static_cast<float>(segment) / segments);
                const auto b = point(static_cast<float>(segment + 1) / segments);
                const auto direction = glm::normalize(b - a);
                const auto reference =
                    std::abs(direction.y) > 0.95F ? glm::vec3{1, 0, 0} : glm::vec3{0, 1, 0};
                const auto side = glm::normalize(glm::cross(direction, reference)) * 0.09F;
                const auto up = glm::normalize(glm::cross(direction, side)) * 0.09F;
                const std::array<glm::vec3, 4> offsets{side, up, -side, -up};
                for (int face = 0; face < 4; ++face) {
                    const auto u = offsets[face], v = offsets[(face + 1) % 4];
                    const auto shade = color * (face % 2 ? 0.75F : 1.0F);
                    for (const auto position : {a + u, b + u, b + v, a + u, b + v, a + v})
                        vertices.push_back({position, {0, 1, 0}, shade});
                }
            }
        }
    }
    if (vertices.empty())
        return;
    shaders_.use(powerOverlayProgram_);
    const auto matrix = camera.viewProjection();
    glUniformMatrix4fv(shaders_.uniform(powerOverlayProgram_, "viewProjection"),
                       1,
                       GL_FALSE,
                       glm::value_ptr(matrix));
    glUniform1i(shaders_.uniform(powerOverlayProgram_, "clipPlacementDisk"), 0);
    glUniform1f(shaders_.uniform(powerOverlayProgram_, "overlayAlpha"), 1.0F);
    glBindVertexArray(hudVao_);
    glBindBuffer(GL_ARRAY_BUFFER, hudVbo_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(vertices.size() * sizeof(TerrainVertex)),
                 vertices.data(),
                 GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(0,
                          3,
                          GL_FLOAT,
                          GL_FALSE,
                          sizeof(TerrainVertex),
                          reinterpret_cast<void*>(offsetof(TerrainVertex, position)));
    glVertexAttribPointer(2,
                          3,
                          GL_FLOAT,
                          GL_FALSE,
                          sizeof(TerrainVertex),
                          reinterpret_cast<void*>(offsetof(TerrainVertex, color)));
    glDisable(GL_CULL_FACE);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices.size()));
    glEnable(GL_CULL_FACE);
    glDisableVertexAttribArray(2);
    glBindVertexArray(0);
}

void Renderer::drawPowerPriorityMarkers(const World& world,
                                        const CameraView& camera,
                                        PlayerId owner) const {
    renderGraph_.enter(RenderPassKind::overlay);
    std::vector<glm::vec2> highNodes, mediumNodes, lowNodes;
    const auto screen = [this, &camera](const Entity& entity) -> std::optional<glm::vec2> {
        const float ground = terrain_.entityBaseHeight(
            entity.id, entity.transform.position.x, entity.transform.position.z);
        const glm::vec4 clip = camera.viewProjection() * glm::vec4{entity.transform.position.x,
                                                                   ground + 2.0F,
                                                                   entity.transform.position.z,
                                                                   1.0F};
        if (clip.w <= 0.0F)
            return std::nullopt;
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        return glm::vec2{(ndc.x + 1.0F) * 0.5F * viewportWidth_,
                         (1.0F - ndc.y) * 0.5F * viewportHeight_};
    };
    for (const Entity& entity : world.entities()) {
        if (entity.authority.owner != owner || !entity.power)
            continue;
        const auto center = screen(entity);
        if (!center)
            continue;
        std::vector<glm::vec2>* marker =
            entity.transient.powerBranchPriority == PowerPriority::high  ? &highNodes
            : entity.transient.powerBranchPriority == PowerPriority::low ? &lowNodes
                                                                         : &mediumNodes;
        appendHudLine(*marker,
                      *center + glm::vec2{-7.0F, 0.0F},
                      *center + glm::vec2{7.0F, 0.0F},
                      3.0F,
                      viewportWidth_,
                      viewportHeight_);
        appendHudLine(*marker,
                      *center + glm::vec2{0.0F, -7.0F},
                      *center + glm::vec2{0.0F, 7.0F},
                      3.0F,
                      viewportWidth_,
                      viewportHeight_);
    }
    if (highNodes.empty() && mediumNodes.empty() && lowNodes.empty())
        return;
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    shaders_.use(hudProgram_);
    glBindVertexArray(hudVao_);
    glBindBuffer(GL_ARRAY_BUFFER, hudVbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(glm::vec2), nullptr);
    const auto draw = [this](const std::vector<glm::vec2>& vertices, glm::vec3 color) {
        if (vertices.empty())
            return;
        glUniform3fv(shaders_.uniform(hudProgram_, "hudColor"), 1, glm::value_ptr(color));
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(vertices.size() * sizeof(glm::vec2)),
                     vertices.data(),
                     GL_DYNAMIC_DRAW);
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices.size()));
    };
    draw(highNodes, {1.0F, 0.25F, 0.78F});
    draw(mediumNodes, {0.92F, 0.92F, 0.25F});
    draw(lowNodes, {0.62F, 0.62F, 0.68F});
    glBindVertexArray(0);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
}

void Renderer::drawPowerDebugHud(const World& world,
                                 PlayerId owner,
                                 glm::vec3 worldPosition) const {
    renderGraph_.enter(RenderPassKind::userInterface);
    const Entity* nearest = nullptr;
    float nearestDistance = std::numeric_limits<float>::max();
    float generation = 0.0F, demand = 0.0F, supplied = 0.0F;
    float stored = 0.0F, storageCapacity = 0.0F;
    float generatedTick = 0.0F, dischargedTick = 0.0F, consumedTick = 0.0F;
    float chargedTick = 0.0F, curtailedTick = 0.0F, sentTick = 0.0F, receivedTick = 0.0F;
    std::size_t devices = 0, powered = 0, underpowered = 0, offline = 0;
    std::vector<std::uint64_t> grids;
    for (const Entity& entity : world.entities()) {
        if (entity.authority.owner != owner || !entity.power)
            continue;
        ++devices;
        generation +=
            entity.power.enabled && isOperational(entity) ? entity.power.generation : 0.0F;
        demand += entity.power.enabled && entity.power.consumptionEnabled && isOperational(entity)
                      ? entity.power.demand
                      : 0.0F;
        supplied += entity.power.supplied;
        stored += entity.power.stored;
        storageCapacity += entity.power.storageCapacity;
        generatedTick += entity.transient.powerGeneratedLastTick;
        dischargedTick += entity.transient.powerDischargedLastTick;
        consumedTick += entity.transient.powerConsumedLastTick;
        chargedTick += entity.transient.powerChargedLastTick;
        curtailedTick += entity.transient.powerCurtailedLastTick;
        sentTick += entity.transient.powerSentLastTick;
        receivedTick += entity.transient.powerReceivedLastTick;
        if (entity.power.gridId != 0)
            grids.push_back(entity.power.gridId);
        if (entity.power.state == PowerOperationalState::powered)
            ++powered;
        else if (entity.power.state == PowerOperationalState::underpowered)
            ++underpowered;
        else
            ++offline;
        const float dx = entity.transform.position.x - worldPosition.x;
        const float dz = entity.transform.position.z - worldPosition.z;
        const float distance = dx * dx + dz * dz;
        if (distance < nearestDistance) {
            nearestDistance = distance;
            nearest = &entity;
        }
    }
    std::sort(grids.begin(), grids.end());
    grids.erase(std::unique(grids.begin(), grids.end()), grids.end());
    const auto number = [](float value) {
        std::ostringstream output;
        output << std::fixed << std::setprecision(1) << value;
        return output.str();
    };
    const auto priority = [](PowerPriority value) {
        return value == PowerPriority::high  ? "HIGH"
               : value == PowerPriority::low ? "LOW"
                                             : "MEDIUM";
    };
    std::vector<std::string> lines{
        "POWER DEBUG  F7 TO CLOSE",
        "DEVICES " + std::to_string(devices) + "  GRIDS " + std::to_string(grids.size()) +
            "  POWERED " + std::to_string(powered) + "  LOW " + std::to_string(underpowered) +
            "  OFFLINE " + std::to_string(offline),
        "GENERATION " + number(generation) + "  DEMAND " + number(demand) + "  SUPPLIED " +
            number(supplied),
        "STORAGE " + number(stored) + "/" + number(storageCapacity),
        "LAST TICK  GENERATED " + number(generatedTick) + "  DISCHARGED " + number(dischargedTick) +
            "  CONSUMED " + number(consumedTick),
        "LAST TICK  CHARGED " + number(chargedTick) + "  CURTAILED " + number(curtailedTick) +
            "  SENT/RECEIVED " + number(sentTick) + "/" + number(receivedTick),
        "LEGEND  CYAN FLOW  GREEN READY  ORANGE UNDERPOWERED  RED BROKEN",
        "PRIORITY MARKERS  MAGENTA HIGH  YELLOW MEDIUM  GREY LOW"};
    if (nearest) {
        lines.push_back("CURSOR DEVICE " + nearest->name + "  ID " + std::to_string(nearest->id) +
                        "  GRID " + std::to_string(nearest->power.gridId) + "  ROOT " +
                        std::to_string(nearest->transient.powerRoot) + "  PRIMARY " +
                        std::to_string(nearest->transient.powerPrimaryRoot));
        lines.push_back("PRIORITY " + std::string{priority(nearest->power.priority)} + "  BRANCH " +
                        priority(nearest->transient.powerBranchPriority) +
                        (nearest->transient.powerFallbackActive ? "  FALLBACK ACTIVE" : "") +
                        "  OUT LIMIT " + number(nearest->power.transferLimit));
        lines.push_back("LAST TICK  SENT " + number(nearest->transient.powerSentLastTick) +
                        "  RECEIVED " + number(nearest->transient.powerReceivedLastTick) +
                        "  PARENT " + std::to_string(nearest->transient.powerParent));
        lines.push_back("ENERGY  GEN " + number(nearest->transient.powerGeneratedLastTick) +
                        "  DIS " + number(nearest->transient.powerDischargedLastTick) + "  USE " +
                        number(nearest->transient.powerConsumedLastTick));
        lines.push_back("ENERGY  CHARGE " + number(nearest->transient.powerChargedLastTick) +
                        "  CURTAIL " + number(nearest->transient.powerCurtailedLastTick) +
                        (nearest->power.consumptionEnabled ? "  USE ON" : "  USE OFF") +
                        (nearest->power.outputEnabled ? "  OUT ON" : "  OUT OFF"));
    }
    drawDiagnosticPanel(lines, {0.22F, 0.86F, 1.0F}, 780.0F);
}

void Renderer::regenerateTerrain(std::uint32_t seed,
                                 std::uint32_t chunksPerSide,
                                 TerrainLayoutId layout,
                                 TerrainMode mode,
                                 std::uint32_t repairLevel) {
    cancelPresentationPreparation();
    clearParticles();
    vegetationCache_.clear();
    resourceNodeCache_.clear();
    resourceNodePresentation_.clear();
    resourceSites_.clear();
    terrainSeed_ = seed;
    activeTerrainChunksPerSide_ =
        std::clamp(chunksPerSide, 10U, static_cast<std::uint32_t>(Terrain::chunksPerSide));
    terrain_ = Terrain(seed, layout, mode, activeTerrainChunksPerSide_);
    if (repairLevel)
        terrain_.repairV2Resources(seed, layout, repairLevel);
    terrainFoundations_.clear();
    syncFoundationMeshes();
    ensureTerrainChunks();
    terrain_.rebuildFoundations(terrainFoundations_);
    terrainBackdrop_.rebuild(terrain_, activeWorldExtent());
    for (int z = 0; z < Terrain::chunksPerSide; ++z)
        for (int x = 0; x < Terrain::chunksPerSide; ++x)
            uploadTerrainChunk(x, z);
}

void Renderer::stageGeneratedTerrain(const Terrain& terrain,
                                     std::uint32_t seed,
                                     std::uint32_t chunksPerSide,
                                     const std::vector<TerrainFoundation>& foundations) {
    placementSurfaceCut_.reset();
    cancelPresentationPreparation();
    clearParticles();
    vegetationCache_.clear();
    resourceNodeCache_.clear();
    resourceNodePresentation_.clear();
    resourceSites_.clear();
    terrainSeed_ = seed;
    activeTerrainChunksPerSide_ =
        std::clamp(chunksPerSide, 10U, static_cast<std::uint32_t>(Terrain::chunksPerSide));
    terrainFoundations_.clear();
    syncFoundationMeshes();
    terrain_ = terrain;
    ensureTerrainChunks();
    terrainFoundations_ = foundations;
    terrain_.rebuildFoundations(terrainFoundations_);
    syncFoundationMeshes();
    terrainBackdrop_.rebuild(terrain_, activeWorldExtent());
    const MapArea map = activeMapArea();
    const int firstChunk = map.firstTerrainChunk();
    const int chunkEnd = map.terrainChunkEnd();
    const int uploadSide = map.intersectingTerrainChunksPerSide();
    pendingInitialTerrainUploads_.clear();
    pendingInitialTerrainUploads_.reserve(static_cast<std::size_t>(uploadSide * uploadSide));
    // Reverse insertion makes pop_back() upload from the visible map's first chunk onward.
    for (int z = chunkEnd - 1; z >= firstChunk; --z)
        for (int x = chunkEnd - 1; x >= firstChunk; --x)
            pendingInitialTerrainUploads_.push_back({x, z});
    initialTerrainUploadCount_ = pendingInitialTerrainUploads_.size();
}

float Renderer::terrainUploadProgress() const {
    if (initialTerrainUploadCount_ == 0)
        return 1.0F;
    return 1.0F - static_cast<float>(pendingInitialTerrainUploads_.size()) /
                      static_cast<float>(initialTerrainUploadCount_);
}

void Renderer::setPlacementTerrainPreview(const TerrainFoundation* cut) {
    if (!cut || !cut->levelsTerrain || terrain_.mode() != TerrainMode::v2) {
        placementSurfaceCut_.reset();
        return;
    }
    if (placementSurfaceCut_ && placementSurfaceRevision_ == terrain_.placementRevision()) {
        const auto& previous = *placementSurfaceCut_;
        if (previous.center == cut->center && previous.gradient == cut->gradient &&
            previous.shape == cut->shape && previous.halfExtents == cut->halfExtents &&
            previous.outerRadius == cut->outerRadius &&
            previous.rotationDegrees == cut->rotationDegrees &&
            previous.levelingBlendWidth == cut->levelingBlendWidth &&
            previous.levelingMaximumCut == cut->levelingMaximumCut &&
            previous.levelingMaximumFill == cut->levelingMaximumFill)
            return;
    }
    placementSurfaceCut_ = *cut;
    placementSurfaceRevision_ = terrain_.placementRevision();
    const float half = terrain_.worldExtent() * .5F;
    const float reach = cut->outerRadius + cut->levelingBlendWidth + Terrain::spacing * 3;
    const auto grid = [&](float v) {
        return static_cast<int>(std::floor((v + half) / Terrain::spacing));
    };
    placementSurfaceOrigin_ = glm::max(
        glm::ivec2{grid(cut->center.x - reach), grid(cut->center.z - reach)}, glm::ivec2{0});
    const auto end =
        glm::min(glm::ivec2{grid(cut->center.x + reach) + 1, grid(cut->center.z + reach) + 1},
                 glm::ivec2{Terrain::cellCount});
    placementSurfaceSize_ = end - placementSurfaceOrigin_ + glm::ivec2{1};
    ProfileScope profile(profiler_, "render.placement_surface");
    const auto padded = placementSurfaceSize_ + glm::ivec2{2};
    placementScratchHeights_.resize(static_cast<std::size_t>(padded.x * padded.y));
    placementScratchPixels_.resize(
        static_cast<std::size_t>(placementSurfaceSize_.x * placementSurfaceSize_.y));
    for (int z = 0; z < padded.y; ++z)
        for (int x = 0; x < padded.x; ++x) {
            const auto p = placementSurfaceOrigin_ + glm::ivec2{x - 1, z - 1};
            placementScratchHeights_[static_cast<std::size_t>(z * padded.x + x)] =
                terrain_.foundationTerrainVertexHeight(*cut,
                                                       std::clamp(p.x, 0, Terrain::cellCount),
                                                       std::clamp(p.y, 0, Terrain::cellCount));
        }
    for (int z = 0; z < placementSurfaceSize_.y; ++z)
        for (int x = 0; x < placementSurfaceSize_.x; ++x) {
            const auto index = static_cast<std::size_t>((z + 1) * padded.x + x + 1);
            const auto& h = placementScratchHeights_;
            const auto normal =
                glm::normalize(glm::vec3{h[index - 1] - h[index + 1],
                                         Terrain::spacing * 2,
                                         h[index - padded.x] - h[index + padded.x]});
            placementScratchPixels_[static_cast<std::size_t>(z * placementSurfaceSize_.x + x)] = {
                h[index], normal.x, normal.y, normal.z};
        }
    if (!placementSurfaceTexture_)
        glGenTextures(1, &placementSurfaceTexture_);
    glActiveTexture(GL_TEXTURE9);
    glBindTexture(GL_TEXTURE_2D, placementSurfaceTexture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    if (placementSurfaceSize_.x > placementSurfaceCapacity_.x ||
        placementSurfaceSize_.y > placementSurfaceCapacity_.y) {
        const auto capacity = [](int required) {
            int side = 1;
            while (side < required)
                side *= 2;
            return side;
        };
        placementSurfaceCapacity_ = {capacity(placementSurfaceSize_.x),
                                     capacity(placementSurfaceSize_.y)};
        glTexImage2D(GL_TEXTURE_2D,
                     0,
                     GL_RGBA32F,
                     placementSurfaceCapacity_.x,
                     placementSurfaceCapacity_.y,
                     0,
                     GL_RGBA,
                     GL_FLOAT,
                     nullptr);
    }
    glTexSubImage2D(GL_TEXTURE_2D,
                    0,
                    0,
                    0,
                    placementSurfaceSize_.x,
                    placementSurfaceSize_.y,
                    GL_RGBA,
                    GL_FLOAT,
                    placementScratchPixels_.data());
    ++placementSurfaceUploads_;
    glActiveTexture(GL_TEXTURE0);
}

void Renderer::setTerrainFoundations(const std::vector<TerrainFoundation>& foundations) {
    const auto equal = [](const TerrainFoundation& a, const TerrainFoundation& b) {
        return a.sourceEntity == b.sourceEntity && a.shape == b.shape && a.center == b.center &&
               a.innerRadius == b.innerRadius && a.outerRadius == b.outerRadius &&
               a.edgeFalloff == b.edgeFalloff && a.halfExtents == b.halfExtents &&
               a.rotationDegrees == b.rotationDegrees && a.gradient == b.gradient &&
               a.influence == b.influence && a.sourceSlopeDegrees == b.sourceSlopeDegrees &&
               a.requiresSlab == b.requiresSlab && a.levelsTerrain == b.levelsTerrain &&
               a.levelingBlendWidth == b.levelingBlendWidth &&
               a.levelingMaximumCut == b.levelingMaximumCut &&
               a.levelingMaximumFill == b.levelingMaximumFill;
    };
    if (terrainFoundations_.size() == foundations.size() &&
        std::equal(
            terrainFoundations_.begin(), terrainFoundations_.end(), foundations.begin(), equal))
        return;
    terrainFoundations_ = foundations;
    terrain_.rebuildFoundations(terrainFoundations_);
    syncFoundationMeshes();
    for (const auto chunk : terrain_.dirtyChunks()) {
        const float chunkSize = Terrain::chunkCellCount * Terrain::spacing;
        const glm::vec2 minimum =
            glm::vec2{chunk.first, chunk.second} * chunkSize - terrain_.worldExtent() * 0.5F;
        // Include neighboring samples used by terrain-aligned decoration.
        const glm::vec2 margin{Terrain::spacing * 2.0F};
        vegetationCache_.invalidateTerrainRegion(minimum - margin,
                                                 minimum + glm::vec2{chunkSize} + margin);
        resourceNodeCache_.invalidateTerrainRegion(minimum - margin,
                                                   minimum + glm::vec2{chunkSize} + margin);
        if (std::find(pendingTerrainChunkUploads_.begin(),
                      pendingTerrainChunkUploads_.end(),
                      chunk) == pendingTerrainChunkUploads_.end())
            pendingTerrainChunkUploads_.push_back(chunk);
    }
    terrain_.clearDirtyChunks();
}

void Renderer::flushTerrainUpdates() {
    for (const auto [x, z] : pendingTerrainChunkUploads_)
        uploadTerrainChunk(x, z);
    pendingTerrainChunkUploads_.clear();
}

void Renderer::syncScaffoldMeshes() {
    const auto release = [](const FoundationMesh& mesh) {
        if (mesh.ebo)
            glDeleteBuffers(1, &mesh.ebo);
        if (mesh.vbo)
            glDeleteBuffers(1, &mesh.vbo);
        if (mesh.vao)
            glDeleteVertexArrays(1, &mesh.vao);
    };
    std::erase_if(foundationMeshes_, [&](const auto& mesh) {
        const bool absent = std::none_of(
            terrainFoundations_.begin(), terrainFoundations_.end(), [&](const auto& f) {
                return f.requiresSlab && f.sourceEntity == mesh.sourceEntity;
            });
        if (absent || !mesh.scaffold) {
            release(mesh);
            return true;
        }
        return false;
    });
    for (const auto& foundation : terrainFoundations_) {
        if (!foundation.requiresSlab)
            continue;
        auto found =
            std::find_if(foundationMeshes_.begin(), foundationMeshes_.end(), [&](const auto& mesh) {
                return mesh.sourceEntity == foundation.sourceEntity;
            });
        const bool bedChanged = std::any_of(
            terrain_.dirtyChunks().begin(), terrain_.dirtyChunks().end(), [&](const auto& chunk) {
                const float side = Terrain::chunkCellCount * Terrain::spacing;
                const glm::vec2 minimum = glm::vec2{chunk.first, chunk.second} * side -
                                          glm::vec2{terrain_.worldExtent() * .5F};
                const glm::vec2 point{foundation.center.x, foundation.center.z};
                const auto nearest = glm::clamp(point, minimum, minimum + glm::vec2{side});
                return glm::distance(nearest, point) <= foundation.outerRadius;
            });
        if (found != foundationMeshes_.end() && sameScaffoldGeometry(found->geometry, foundation) &&
            !bedChanged) {
            found->progress = glm::clamp(foundation.influence, 0.0F, 1.0F);
            continue;
        }
        if (found != foundationMeshes_.end()) {
            release(*found);
            foundationMeshes_.erase(found);
        }
        const auto geometry = buildScaffoldGeometry(terrain_, foundation);
        if (geometry.indices.empty())
            continue;
        FoundationMesh mesh;
        mesh.sourceEntity = foundation.sourceEntity;
        mesh.center = foundation.center;
        mesh.halfExtents = foundation.halfExtents;
        mesh.rotationDegrees = foundation.rotationDegrees;
        mesh.scaffold = true;
        mesh.progress = glm::clamp(foundation.influence, 0.0F, 1.0F);
        mesh.geometry = foundation;
        mesh.indexCount = static_cast<std::uint32_t>(geometry.indices.size());
        glGenVertexArrays(1, &mesh.vao);
        glGenBuffers(1, &mesh.vbo);
        glGenBuffers(1, &mesh.ebo);
        glBindVertexArray(mesh.vao);
        glBindBuffer(GL_ARRAY_BUFFER, mesh.vbo);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(geometry.vertices.size() * sizeof(ScaffoldVertex)),
                     geometry.vertices.data(),
                     GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh.ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(geometry.indices.size() * sizeof(std::uint32_t)),
                     geometry.indices.data(),
                     GL_STATIC_DRAW);
        const auto attribute = [](GLuint location, GLint size, std::size_t offset) {
            glEnableVertexAttribArray(location);
            glVertexAttribPointer(location,
                                  size,
                                  GL_FLOAT,
                                  GL_FALSE,
                                  sizeof(ScaffoldVertex),
                                  reinterpret_cast<void*>(offset));
        };
        attribute(0, 3, offsetof(ScaffoldVertex, position));
        attribute(1, 3, offsetof(ScaffoldVertex, normal));
        attribute(2, 3, offsetof(ScaffoldVertex, color));
        attribute(4, 1, offsetof(ScaffoldVertex, stage));
        attribute(5, 1, offsetof(ScaffoldVertex, waterSurface));
        attribute(6, 1, offsetof(ScaffoldVertex, waterCoverage));
        glBindVertexArray(0);
        foundationMeshes_.push_back(mesh);
        ++foundationMeshUploads_;
    }
}

void Renderer::syncFoundationMeshes() {
    if (terrain_.mode() == TerrainMode::v2) {
        syncScaffoldMeshes();
        return;
    }
    std::vector<std::uint64_t> expected;
    for (const TerrainFoundation& foundation : terrainFoundations_)
        if (foundation.requiresSlab)
            expected.push_back(foundation.sourceEntity);
    const bool unchanged = foundationMeshes_.size() == expected.size() &&
                           std::equal(foundationMeshes_.begin(),
                                      foundationMeshes_.end(),
                                      expected.begin(),
                                      [](const FoundationMesh& mesh, std::uint64_t source) {
                                          return mesh.sourceEntity == source;
                                      });
    if (unchanged)
        return;
    for (const FoundationMesh& mesh : foundationMeshes_) {
        if (mesh.ebo)
            glDeleteBuffers(1, &mesh.ebo);
        if (mesh.vbo)
            glDeleteBuffers(1, &mesh.vbo);
        if (mesh.vao)
            glDeleteVertexArrays(1, &mesh.vao);
    }
    foundationMeshes_.clear();
    for (const TerrainFoundation& foundation : terrainFoundations_) {
        if (!foundation.requiresSlab)
            continue;
        std::vector<TerrainVertex> vertices;
        std::vector<std::uint32_t> indices;
        const glm::vec3 normal =
            glm::normalize(glm::vec3{-foundation.gradient.x, 1.0F, -foundation.gradient.y});
        const glm::vec3 sideColor{0.20F, 0.22F, 0.23F};
        const float excessSlope = std::max(foundation.sourceSlopeDegrees - 5.0F, 0.0F);
        const float thickness = std::clamp(
            0.15F + std::tan(glm::radians(excessSlope)) * foundation.outerRadius, 0.15F, 2.5F);
        const auto height = [&](glm::vec2 point) {
            const glm::vec2 offset = point - glm::vec2{foundation.center.x, foundation.center.z};
            return foundation.center.y + glm::dot(foundation.gradient, offset);
        };
        if (foundation.shape == FootprintShape::circle) {
            constexpr std::uint32_t segments = 24;
            for (std::uint32_t i = 0; i < segments; ++i) {
                const float angle = glm::two_pi<float>() * static_cast<float>(i) / segments;
                const glm::vec2 point{
                    foundation.center.x + std::cos(angle) * foundation.outerRadius,
                    foundation.center.z + std::sin(angle) * foundation.outerRadius};
                vertices.push_back({{point.x, height(point) - 0.06F, point.y}, normal, sideColor});
                vertices.push_back({{point.x, height(point) - thickness, point.y},
                                    {std::cos(angle), 0.0F, std::sin(angle)},
                                    sideColor});
            }
            for (std::uint32_t i = 0; i < segments; ++i) {
                const std::uint32_t next = (i + 1) % segments;
                indices.insert(indices.end(),
                               {i * 2, i * 2 + 1, next * 2 + 1, i * 2, next * 2 + 1, next * 2});
            }
        } else {
            const float radians = glm::radians(foundation.rotationDegrees);
            const float c = std::cos(radians), s = std::sin(radians);
            const std::array<glm::vec2, 4> local{
                {{-foundation.halfExtents.x, -foundation.halfExtents.y},
                 {foundation.halfExtents.x, -foundation.halfExtents.y},
                 {foundation.halfExtents.x, foundation.halfExtents.y},
                 {-foundation.halfExtents.x, foundation.halfExtents.y}}};
            for (const glm::vec2 p : local) {
                const glm::vec2 point{foundation.center.x + c * p.x - s * p.y,
                                      foundation.center.z + s * p.x + c * p.y};
                vertices.push_back({{point.x, height(point) - 0.06F, point.y}, normal, sideColor});
                vertices.push_back(
                    {{point.x, height(point) - thickness, point.y}, normal, sideColor});
            }
            for (std::uint32_t i = 0; i < 4; ++i) {
                const std::uint32_t next = (i + 1) % 4;
                indices.insert(indices.end(),
                               {i * 2, i * 2 + 1, next * 2 + 1, i * 2, next * 2 + 1, next * 2});
            }
        }
        FoundationMesh mesh;
        mesh.sourceEntity = foundation.sourceEntity;
        mesh.center = foundation.center;
        mesh.halfExtents = foundation.halfExtents;
        mesh.rotationDegrees = foundation.rotationDegrees;
        mesh.indexCount = static_cast<std::uint32_t>(indices.size());
        glGenVertexArrays(1, &mesh.vao);
        glGenBuffers(1, &mesh.vbo);
        glGenBuffers(1, &mesh.ebo);
        glBindVertexArray(mesh.vao);
        glBindBuffer(GL_ARRAY_BUFFER, mesh.vbo);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(vertices.size() * sizeof(TerrainVertex)),
                     vertices.data(),
                     GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh.ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(indices.size() * sizeof(std::uint32_t)),
                     indices.data(),
                     GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0,
                              3,
                              GL_FLOAT,
                              GL_FALSE,
                              sizeof(TerrainVertex),
                              reinterpret_cast<void*>(offsetof(TerrainVertex, position)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1,
                              3,
                              GL_FLOAT,
                              GL_FALSE,
                              sizeof(TerrainVertex),
                              reinterpret_cast<void*>(offsetof(TerrainVertex, normal)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2,
                              3,
                              GL_FLOAT,
                              GL_FALSE,
                              sizeof(TerrainVertex),
                              reinterpret_cast<void*>(offsetof(TerrainVertex, color)));
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3,
                              4,
                              GL_FLOAT,
                              GL_FALSE,
                              sizeof(TerrainVertex),
                              reinterpret_cast<void*>(offsetof(TerrainVertex, materialWeights)));
        glEnableVertexAttribArray(4);
        glVertexAttribPointer(4,
                              1,
                              GL_FLOAT,
                              GL_FALSE,
                              sizeof(TerrainVertex),
                              reinterpret_cast<void*>(offsetof(TerrainVertex, traversalClass)));
        glBindVertexArray(0);
        foundationMeshes_.push_back(mesh);
    }
}

void Renderer::uploadTerrainChunk(int chunkX, int chunkZ) {
    constexpr int chunkSide = Terrain::chunkCellCount + 1;
    constexpr float halfExtent = static_cast<float>(Terrain::cellCount) * Terrain::spacing * 0.5F;
    std::vector<TerrainVertex> vertices;
    vertices.reserve(chunkSide * chunkSide);
    const int startX = chunkX * Terrain::chunkCellCount;
    const int startZ = chunkZ * Terrain::chunkCellCount;
    for (int localZ = 0; localZ < chunkSide; ++localZ)
        for (int localX = 0; localX < chunkSide; ++localX) {
            const int x = startX + localX, z = startZ + localZ;
            const float worldX = x * Terrain::spacing - halfExtent;
            const float worldZ = z * Terrain::spacing - halfExtent;
            vertices.push_back(
                {{worldX, terrain_.vertexHeight(x, z), worldZ},
                 terrain_.normalAt(x, z),
                 terrain_.colorAt(worldX, worldZ),
                 terrain_.materialWeightsAt(worldX, worldZ),
                 terrain_.traversalAt(worldX, worldZ) == TerrainTraversalClass::impassable
                     ? 1.0F
                     : (terrain_.traversalAt(worldX, worldZ) == TerrainTraversalClass::difficult
                            ? 0.5F
                            : 0.0F),
                 terrain_.waterSurfaceAt(worldX, worldZ),
                 terrain_.waterCoverageAt(worldX, worldZ),
                 terrain_.riverFlowAt(worldX, worldZ),
                 terrain_.generatedWaterSurfaceAt(worldX, worldZ),
                 terrain_.generatedWaterCoverageAt(worldX, worldZ)});
        }
    const std::size_t index = static_cast<std::size_t>(chunkZ * Terrain::chunksPerSide + chunkX);
    if (index < terrainChunks_.size()) {
        glBindBuffer(GL_ARRAY_BUFFER, terrainChunks_[index].vbo);
        glBufferSubData(GL_ARRAY_BUFFER,
                        0,
                        static_cast<GLsizeiptr>(vertices.size() * sizeof(TerrainVertex)),
                        vertices.data());
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
}

void Renderer::drawStrategyHud(const World& world,
                               EntityId selected,
                               const Player* player,
                               const RmlUiRect& minimap) const {
    renderGraph_.enter(RenderPassKind::overlay);
    (void)selected;
    std::vector<glm::vec2> dots, rememberedFog, visibleFog, rememberedDots;
    const float mapLeft = minimap.left, mapTop = minimap.top,
                mapRight = minimap.right, mapBottom = minimap.bottom;
    uiRenderer_->rectangle(mapLeft,
                           mapTop,
                           mapRight,
                           mapBottom,
                           {0.008F, 0.020F, 0.024F},
                           viewportWidth_,
                           viewportHeight_);
    const MapArea map = activeMapArea();
    if (player)
        for (int z = 0; z < 16; ++z)
            for (int x = 0; x < 16; ++x) {
                const auto point = map.gridCellCenter({x, z}, 16);
                const bool live = player->visibility.visibleAt(point);
                auto& layer = live ? visibleFog : rememberedFog;
                if (player->visibility.exploredAt(point)) {
                    const float l = mapLeft + x * (mapRight - mapLeft) / 16.0F,
                                t = mapTop + z * (mapBottom - mapTop) / 16.0F;
                    appendHudRectangle(layer,
                                       l,
                                       t,
                                       l + (mapRight - mapLeft) / 16.0F + 0.5F,
                                       t + (mapBottom - mapTop) / 16.0F + 0.5F,
                                       viewportWidth_,
                                       viewportHeight_);
                }
            }
    for (const Entity& entity : world.entities()) {
        if (entity.kind == EntityKind::resource && entity.resource && entity.resource.remaining <= 0)
            continue;
        bool rememberedResource = false;
        if (player && entity.authority.owner != player->id) {
            const glm::vec2 point{entity.transform.position.x, entity.transform.position.z};
            const bool live = player->visibility.visibleAt(point);
            rememberedResource = entity.resource && player->visibility.exploredAt(point) && !live;
            if (!live && !rememberedResource)
                continue;
        }
        const glm::vec2 normalized =
            map.normalized({entity.transform.position.x, entity.transform.position.z});
        const float x = mapLeft + normalized.x * (mapRight - mapLeft);
        const float y = mapTop + normalized.y * (mapBottom - mapTop);
        appendHudRectangle(
            rememberedResource ? rememberedDots : dots, x - 2.5F, y - 2.5F, x + 2.5F, y + 2.5F, viewportWidth_, viewportHeight_);
    }
    if (player)
        for (const LastKnownEntity& known : player->intelligence) {
            const auto* current = world.findEntity(known.id);
            if (current && current->resource && current->resource.remaining > 0)
                continue;
            if (player->visibility.visibleAt({known.position.x, known.position.z}))
                continue;
            const glm::vec2 normalized = map.normalized({known.position.x, known.position.z});
            const float x = mapLeft + normalized.x * (mapRight - mapLeft),
                        y = mapTop + normalized.y * (mapBottom - mapTop);
            appendHudRectangle(rememberedDots,
                               x - 2.0F,
                               y - 2.0F,
                               x + 2.0F,
                               y + 2.0F,
                               viewportWidth_,
                               viewportHeight_);
        }
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    shaders_.use(hudProgram_);
    glBindVertexArray(hudVao_);
    glBindBuffer(GL_ARRAY_BUFFER, hudVbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(glm::vec2), nullptr);
    auto draw = [this](const std::vector<glm::vec2>& v, const glm::vec3& c) {
        glUniform3fv(shaders_.uniform(hudProgram_, "hudColor"), 1, glm::value_ptr(c));
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(v.size() * sizeof(glm::vec2)),
                     v.data(),
                     GL_DYNAMIC_DRAW);
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(v.size()));
    };
    draw(rememberedFog, {0.055F, 0.085F, 0.085F});
    draw(visibleFog, {0.10F, 0.22F, 0.18F});
    draw(rememberedDots, {0.32F, 0.38F, 0.40F});
    draw(dots, {0.92F, 0.82F, 0.25F});
    // Overlay team markers in their faction colours.
    for (PlayerId team : {PlayerId{1}, PlayerId{2}}) {
        std::vector<glm::vec2> teamDots;
        for (const Entity& e : world.entities())
            if (e.authority.owner == team) {
                if (player && team != player->id) {
                    if (!player->visibility.visibleAt({e.transform.position.x, e.transform.position.z}))
                        continue;
                }
                const glm::vec2 normalized =
                    map.normalized({e.transform.position.x, e.transform.position.z});
                float x = mapLeft + normalized.x * (mapRight - mapLeft);
                float y = mapTop + normalized.y * (mapBottom - mapTop);
                appendHudRectangle(teamDots,
                                   x - 3.5F,
                                   y - 3.5F,
                                   x + 3.5F,
                                   y + 3.5F,
                                   viewportWidth_,
                                   viewportHeight_);
            }
        draw(teamDots, team == 1 ? glm::vec3{0.2F, 0.55F, 1.0F} : glm::vec3{0.95F, 0.22F, 0.18F});
    }
    glBindVertexArray(0);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
}

void Renderer::drawCrosshair() const {
    renderGraph_.enter(RenderPassKind::overlay);
    const float cx = viewportWidth_ * 0.5F, cy = viewportHeight_ * 0.5F;
    std::vector<glm::vec2> vertices;
    appendHudRectangle(
        vertices, cx - 10.0F, cy - 1.0F, cx + 10.0F, cy + 1.0F, viewportWidth_, viewportHeight_);
    appendHudRectangle(
        vertices, cx - 1.0F, cy - 10.0F, cx + 1.0F, cy + 10.0F, viewportWidth_, viewportHeight_);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    shaders_.use(hudProgram_);
    glUniform3f(shaders_.uniform(hudProgram_, "hudColor"), 0.95F, 0.95F, 0.84F);
    glBindVertexArray(hudVao_);
    glBindBuffer(GL_ARRAY_BUFFER, hudVbo_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(vertices.size() * sizeof(glm::vec2)),
                 vertices.data(),
                 GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(glm::vec2), nullptr);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices.size()));
    glBindVertexArray(0);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
}

void Renderer::drawSelectionBox(const glm::vec2& start, const glm::vec2& end) const {
    renderGraph_.enter(RenderPassKind::overlay);
    const float left = std::min(start.x, end.x), right = std::max(start.x, end.x);
    const float top = std::min(start.y, end.y), bottom = std::max(start.y, end.y);
    std::vector<glm::vec2> border;
    appendHudRectangle(border, left, top, right, top + 2.0F, viewportWidth_, viewportHeight_);
    appendHudRectangle(border, left, bottom - 2.0F, right, bottom, viewportWidth_, viewportHeight_);
    appendHudRectangle(border, left, top, left + 2.0F, bottom, viewportWidth_, viewportHeight_);
    appendHudRectangle(border, right - 2.0F, top, right, bottom, viewportWidth_, viewportHeight_);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    shaders_.use(hudProgram_);
    glUniform3f(shaders_.uniform(hudProgram_, "hudColor"), 1.0F, 0.82F, 0.05F);
    glBindVertexArray(hudVao_);
    glBindBuffer(GL_ARRAY_BUFFER, hudVbo_);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(border.size() * sizeof(glm::vec2)),
                 border.data(),
                 GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(glm::vec2), nullptr);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(border.size()));
    glBindVertexArray(0);
    glEnable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
}

std::vector<EntityId> Renderer::unitsInScreenRectangle(const glm::vec2& start,
                                                       const glm::vec2& end,
                                                       const World& world,
                                                       const CameraView& camera,
                                                       PlayerId owner) const {
    const float left = std::min(start.x, end.x), right = std::max(start.x, end.x);
    const float top = std::min(start.y, end.y), bottom = std::max(start.y, end.y);
    const glm::mat4 viewProjection = camera.viewProjection();
    std::vector<EntityId> result;
    for (const Entity& entity : world.entities()) {
        if (entity.authority.owner != owner || entity.kind != EntityKind::unit)
            continue;
        const EntityDefinition* definition = resources_.entityDefinition(entity.renderId());
        const float height = definition ? definition->selectionHeight : 1.8F;
        const float radius = definition ? definition->selectionRadius : 0.6F;
        const float ground = terrain_.entityBaseHeight(entity.id,
                                                       entity.transform.position.x,
                                                       entity.transform.position.z) +
                             (entity.flight ? entity.transform.position.y : 0.0F);
        const glm::vec3 center{
            entity.transform.position.x, ground + height * 0.5F, entity.transform.position.z};
        const std::array<glm::vec3, 6> points{center + glm::vec3{-radius, 0, 0},
                                              center + glm::vec3{radius, 0, 0},
                                              center + glm::vec3{0, -height * 0.5F, 0},
                                              center + glm::vec3{0, height * 0.5F, 0},
                                              center + glm::vec3{0, 0, -radius},
                                              center + glm::vec3{0, 0, radius}};
        float entityLeft = std::numeric_limits<float>::max(), entityRight = -entityLeft,
              entityTop = entityLeft, entityBottom = -entityLeft;
        bool projected = false;
        for (const glm::vec3& point : points) {
            const glm::vec4 clip = viewProjection * glm::vec4{point, 1.0F};
            if (clip.w <= 0.0F)
                continue;
            const glm::vec3 ndc = glm::vec3(clip) / clip.w;
            const float screenX = (ndc.x + 1.0F) * 0.5F * viewportWidth_,
                        screenY = (1.0F - ndc.y) * 0.5F * viewportHeight_;
            entityLeft = std::min(entityLeft, screenX);
            entityRight = std::max(entityRight, screenX);
            entityTop = std::min(entityTop, screenY);
            entityBottom = std::max(entityBottom, screenY);
            projected = true;
        }
        if (projected && entityRight >= left && entityLeft <= right && entityBottom >= top &&
            entityTop <= bottom)
            result.push_back(entity.id);
    }
    return result;
}

void Renderer::drawOrderMarkers(const std::vector<OrderMarker>& markers, const CameraView& camera) const {
    if (markers.empty()) return;
    renderGraph_.enter(RenderPassKind::overlay);
    RenderPass pass(RenderPassKind::overlay);
    std::vector<TerrainVertex> lines;
    std::vector<TextDraw> labels;
    const auto project = [&](glm::vec2 p) -> std::optional<glm::vec2> {
        const auto clip = camera.viewProjection() * glm::vec4{p.x,terrain_.heightAt(p.x,p.y)+.3F,p.y,1};
        if (clip.w <= .001F) return std::nullopt;
        return glm::vec2{(clip.x/clip.w+1)*.5F*viewportWidth_,(1-clip.y/clip.w)*.5F*viewportHeight_};
    };
    const auto line = [&](glm::vec2 a, glm::vec2 b, glm::vec3 color) {
        for (const auto p : {a,b})
            lines.push_back({{p.x/viewportWidth_*2-1,1-p.y/viewportHeight_*2,0},{0,1,0},color});
    };
    // Coalesce common group destinations and queue labels without merging order types.
    std::set<std::tuple<int,int,int,unsigned,int>> drawn;
    std::set<std::tuple<int,int,int,int,int>> routes;
    for (const auto& marker : markers) {
        const glm::vec3 baseColor = marker.kind == OrderMarkerKind::attack ? glm::vec3{1,.25F,.2F}
            : marker.kind == OrderMarkerKind::attackMove ? glm::vec3{1,.6F,.12F}
            : marker.kind == OrderMarkerKind::rally ? glm::vec3{1,.85F,.15F}
            : glm::vec3{.15F,1,.9F};
        const auto color = baseColor * (marker.queueIndex ? .7F : 1.F);
        if (marker.from && routes.emplace(static_cast<int>(marker.kind),
            static_cast<int>(marker.from->x*2),static_cast<int>(marker.from->y*2),
            static_cast<int>(marker.position.x*2),static_cast<int>(marker.position.y*2)).second) {
            const float distance = glm::length(marker.position-*marker.from);
            const int steps = std::clamp(static_cast<int>(std::ceil(distance/1.5F)),1,64);
            for (int i=0;i<steps;i+=2) {
                const auto a=project(glm::mix(*marker.from,marker.position,static_cast<float>(i)/steps));
                const auto b=project(glm::mix(*marker.from,marker.position,static_cast<float>(i+1)/steps));
                if (a && b) line(*a,*b,color*.7F);
            }
        }
        const auto screen = project(marker.position);
        if (!screen || screen->x < -24 || screen->x > viewportWidth_+24 || screen->y < -24 || screen->y > viewportHeight_+24) continue;
        if (!drawn.emplace(static_cast<int>(marker.kind),static_cast<int>(screen->x/4),
                           static_cast<int>(screen->y/4),marker.queueIndex,
                           marker.facing ? static_cast<int>(*marker.facing) : 1000).second) continue;
        auto p=*screen;
        float r=marker.queueIndex ? 7.F : 9.F;
        if (marker.facing && !marker.queueIndex)
            if (auto edge=project(marker.position+glm::vec2{marker.radius,0}))
                r=std::clamp(glm::length(*edge-p),7.F,18.F);
        if (marker.queueIndex && marker.from && glm::length(marker.position-*marker.from)<.5F) {
            p+=glm::vec2{r+18.F,-18.F};
            line(*screen,p,color*.6F);
        }
        if (marker.kind == OrderMarkerKind::rally) {
            line(p,p+glm::vec2{0,-28},color);
            line(p+glm::vec2{0,-28},p+glm::vec2{17,-23},color);
            line(p+glm::vec2{17,-23},p+glm::vec2{0,-18},color);
        } else if (marker.kind == OrderMarkerKind::attack) {
            for (const auto sign : {glm::vec2{-1,-1},glm::vec2{-1,1},glm::vec2{1,-1},glm::vec2{1,1}}) {
                const auto corner=p+sign*r;
                line(corner,corner-glm::vec2{sign.x*5,0},color);
                line(corner,corner-glm::vec2{0,sign.y*5},color);
            }
        } else if (marker.kind == OrderMarkerKind::attackMove) {
            line(p+glm::vec2{-r,0},p+glm::vec2{0,-r},color);
            line(p+glm::vec2{0,-r},p+glm::vec2{r,0},color);
            line(p+glm::vec2{-r,r*.65F},p+glm::vec2{0,-r*.35F},color);
            line(p+glm::vec2{0,-r*.35F},p+glm::vec2{r,r*.65F},color);
        } else if (marker.kind == OrderMarkerKind::hold) {
            line(p+glm::vec2{-r,-r},p+glm::vec2{r,-r},color);
            line(p+glm::vec2{-r,-r},p+glm::vec2{-r,r*.3F},color);
            line(p+glm::vec2{r,-r},p+glm::vec2{r,r*.3F},color);
            line(p+glm::vec2{-r,r*.3F},p+glm::vec2{0,r},color);
            line(p+glm::vec2{0,r},p+glm::vec2{r,r*.3F},color);
            for (float x : {-.3F,.3F}) line(p+glm::vec2{x*r,-r*.55F},p+glm::vec2{x*r,r*.2F},color);
        } else {
            for (int i=0;i<20;++i) {
                const float a=i*glm::two_pi<float>()/20,b=(i+1)*glm::two_pi<float>()/20;
                line(p+glm::vec2{std::cos(a),std::sin(a)}*r,p+glm::vec2{std::cos(b),std::sin(b)}*r,color);
            }
        }
        if (marker.facing) {
            const float angle=glm::radians(*marker.facing);
            if (const auto toward=project(marker.position+glm::vec2{std::sin(angle),std::cos(angle)}*4.F)) {
                const auto d=*toward-p;
                if (glm::length(d)>.001F) {
                    const auto f=glm::normalize(d),side=glm::vec2{f.y,-f.x},tip=p+f*(r+12);
                    line(p,tip,color); line(tip,tip-f*6.F+side*4.F,color); line(tip,tip-f*6.F-side*4.F,color);
                }
            }
        }
        if (marker.queueIndex) labels.push_back({std::to_string(marker.queueIndex),p.x+r+3,p.y-r-4,13,color});
    }
    if (lines.empty()) return;
    shaders_.use(powerOverlayProgram_);
    const glm::mat4 identity{1};
    glUniformMatrix4fv(shaders_.uniform(powerOverlayProgram_,"viewProjection"),1,GL_FALSE,glm::value_ptr(identity));
    glUniform1i(shaders_.uniform(powerOverlayProgram_,"clipPlacementDisk"),0);
    glUniform1f(shaders_.uniform(powerOverlayProgram_,"overlayAlpha"),1);
    glBindVertexArray(hudVao_); glBindBuffer(GL_ARRAY_BUFFER,hudVbo_);
    glBufferData(GL_ARRAY_BUFFER,static_cast<GLsizeiptr>(lines.size()*sizeof(TerrainVertex)),lines.data(),GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(2);
    glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,sizeof(TerrainVertex),reinterpret_cast<void*>(offsetof(TerrainVertex,position)));
    glVertexAttribPointer(2,3,GL_FLOAT,GL_FALSE,sizeof(TerrainVertex),reinterpret_cast<void*>(offsetof(TerrainVertex,color)));
    glDisable(GL_DEPTH_TEST); glDepthMask(GL_FALSE); glLineWidth(2);
    glDrawArrays(GL_LINES,0,static_cast<GLsizei>(lines.size()));
    glLineWidth(1); glDepthMask(GL_TRUE); glDisableVertexAttribArray(2); glBindVertexArray(0);
    // Draw labels now, before opaque HUD panels, instead of queuing them above the UI.
    font_.drawBatch(labels,viewportWidth_,viewportHeight_);
}
glm::vec3 Renderer::screenToTerrain(float pixelX,
                                    float pixelY,
                                    const CameraView& camera,
                                    const Terrain* authoritativeTerrain) const {
    const Terrain& surface = authoritativeTerrain ? *authoritativeTerrain : terrain_;
    const glm::vec3 focus = camera.target;
    const float ground = surface.heightAt(focus.x, focus.z);
    const glm::mat4 inverseViewProjection = glm::inverse(camera.viewProjection());
    const float x = 2.0F * pixelX / static_cast<float>(viewportWidth_) - 1.0F;
    const float y = 1.0F - 2.0F * pixelY / static_cast<float>(viewportHeight_);
    glm::vec4 nearPoint = inverseViewProjection * glm::vec4{x, y, -1.0F, 1.0F};
    glm::vec4 farPoint = inverseViewProjection * glm::vec4{x, y, 1.0F, 1.0F};
    nearPoint /= nearPoint.w;
    farPoint /= farPoint.w;
    const glm::vec3 origin{nearPoint};
    const glm::vec3 direction = glm::normalize(glm::vec3(farPoint - nearPoint));
    glm::vec3 previous = origin;
    float previousDelta = previous.y - surface.heightAt(previous.x, previous.z);
    for (float distance = 1.0F; distance <= 350.0F; distance += 1.0F) {
        const glm::vec3 point = origin + direction * distance;
        const float delta = point.y - surface.heightAt(point.x, point.z);
        if (previousDelta >= 0.0F && delta <= 0.0F) {
            glm::vec3 low = previous, high = point;
            for (int i = 0; i < 8; ++i) {
                const glm::vec3 middle = (low + high) * 0.5F;
                if (middle.y > surface.heightAt(middle.x, middle.z))
                    low = middle;
                else
                    high = middle;
            }
            glm::vec3 result = (low + high) * 0.5F;
            result.y = surface.heightAt(result.x, result.z);
            return result;
        }
        previous = point;
        previousDelta = delta;
    }
    return {focus.x, ground, focus.z};
}

EntityId Renderer::pickEntity(float pixelX,
                              float pixelY,
                              const World& world,
                              const CameraView& camera,
                              const Player* player,
                              bool currentlyVisibleOnly) const {
    const float x = 2.0F * pixelX / static_cast<float>(viewportWidth_) - 1.0F;
    const float y = 1.0F - 2.0F * pixelY / static_cast<float>(viewportHeight_);
    const glm::mat4 inverseViewProjection = glm::inverse(camera.viewProjection());
    glm::vec4 nearPoint = inverseViewProjection * glm::vec4{x, y, -1.0F, 1.0F};
    glm::vec4 farPoint = inverseViewProjection * glm::vec4{x, y, 1.0F, 1.0F};
    nearPoint /= nearPoint.w;
    farPoint /= farPoint.w;
    const glm::vec3 origin{nearPoint};
    const glm::vec3 direction = glm::normalize(glm::vec3(farPoint - nearPoint));
    EntityId best = 0;
    float bestDistance = std::numeric_limits<float>::max();
    for (const Entity& entity : world.entities()) {
        if (entity.kind == EntityKind::decoration)
            continue;
        if (entity.kind == EntityKind::resource && entity.resource && entity.resource.remaining <= 0.0F)
            continue;
        glm::vec3 pickPosition = entity.transform.position;
        if (player && entity.authority.owner != player->id) {
            const glm::vec2 point{entity.transform.position.x, entity.transform.position.z};
            const bool live = player->visibility.visibleAt(point);
            if (!player->visibility.exploredAt(point) ||
                (currentlyVisibleOnly && !live && !entity.resource))
                continue;
            if (!live && !entity.resource) {
                const auto known =
                    std::find_if(player->intelligence.begin(),
                                 player->intelligence.end(),
                                 [&](const LastKnownEntity& item) { return item.id == entity.id; });
                if (known == player->intelligence.end())
                    continue;
                pickPosition = known->position;
            }
        }
        const EntityDefinition* definition = resources_.entityDefinition(entity.renderId());
        if (!definition)
            continue;
        const bool airborne =
            entity.flight || (player && pickPosition.y > 0.5F &&
                              entity.renderId().find("drone") != std::string::npos);
        const float groundHeight =
            terrain_.heightAt(pickPosition.x, pickPosition.z) + (airborne ? pickPosition.y : 0.0F);
        const glm::vec3 center{
            pickPosition.x, groundHeight + definition->selectionHeight * 0.5F, pickPosition.z};
        // Ray/ellipsoid intersection keeps tall buildings from acquiring a huge
        // spherical click area over nearby empty terrain.
        const float horizontalRadius = std::max(0.15F, definition->selectionRadius);
        const float verticalRadius = std::max(0.15F, definition->selectionHeight * 0.5F);
        const glm::vec3 inverseRadii{
            1.0F / horizontalRadius, 1.0F / verticalRadius, 1.0F / horizontalRadius};
        const glm::vec3 offset = (origin - center) * inverseRadii;
        const glm::vec3 scaledDirection = direction * inverseRadii;
        const float a = glm::dot(scaledDirection, scaledDirection);
        const float b = glm::dot(offset, scaledDirection);
        const float c = glm::dot(offset, offset) - 1.0F;
        const float discriminant = b * b - a * c;
        if (discriminant < 0.0F)
            continue;
        const float distance = (-b - std::sqrt(discriminant)) / a;
        if (distance >= 0.0F && distance < bestDistance) {
            bestDistance = distance;
            best = entity.id;
        }
    }
    return best;
}

void Renderer::drawEntityOutline(const World& world,
                                 EntityId id,
                                 const CameraView& camera,
                                 const Player* player) const {
    renderGraph_.enter(RenderPassKind::overlay);
    RenderPass pass(RenderPassKind::overlay);
    const Entity* entity = world.findEntity(id);
    if (!entity)
        return;
    std::string modelKey = entity->renderId();
    Transform shown = entity->transform;
    bool remembered = false;
    if (player && entity->authority.owner != player->id) {
        const glm::vec2 point{shown.position.x, shown.position.z};
        if (entity->resource && (!player->visibility.exploredAt(point) || (entity->kind == EntityKind::resource && entity->resource.remaining <= 0)))
            return;
        if (!player->visibility.visibleAt(point) && !entity->resource) {
            const auto known =
                std::find_if(player->intelligence.begin(),
                             player->intelligence.end(),
                             [&](const LastKnownEntity& item) { return item.id == id; });
            if (known == player->intelligence.end())
                return;
            modelKey = known->modelKey;
            shown.position = known->position;
            shown.rotationDegrees = known->rotationDegrees;
            shown.scale = known->scale;
            remembered = true;
        }
    }
    const Model* model = resources_.modelOrMarker(modelHandle(modelKey));
    if (!model)
        return;
    const EntityDefinition* definition = resources_.entityDefinition(modelKey);
    const glm::mat4 transform =
        groundedEntityTransform(terrain_, shown, definition, id, model->baseY(), 1.035F);
    std::string animation;
    if (definition) {
        const bool moving = !remembered && (glm::length(entity->unitControl.directInput) > 0.01F ||
                                            entity->unitControl.hasStrategicDestination);
        const auto found = definition->animations.find(
            moving ? (entity->unitControl.running ? "run" : "walk") : "idle");
        if (found != definition->animations.end())
            animation = found->second;
    }
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const RenderMaterial& outlineMaterial = materials_.get(outlineMaterial_);
    outlineMaterial.depthTest ? glEnable(GL_DEPTH_TEST) : glDisable(GL_DEPTH_TEST);
    outlineMaterial.blending ? glEnable(GL_BLEND) : glDisable(GL_BLEND);
    glDepthMask(outlineMaterial.depthWrite ? GL_TRUE : GL_FALSE);
    glCullFace(GL_FRONT);
    model->draw(outlineBindings_, camera.viewProjection(), transform, animation, seconds,0,
                remembered ? std::vector<ModelPartPose>{} : weaponPose(*entity,definition,transform));
    glDepthMask(GL_TRUE);
    glCullFace(GL_BACK);
}

CameraView Renderer::constrainThirdPersonCamera(const CameraView& desired,
                                                const World& world,
                                                EntityId followed,std::optional<glm::vec3> anchor) const {
    const auto pivot=anchor.value_or(desired.target);
    const glm::vec3 segment = desired.position - pivot;
    const float desiredDistance = glm::length(segment);
    if (desiredDistance < 0.001F)
        return desired;
    const glm::vec3 direction = segment / desiredDistance;
    float allowed = desiredDistance;
    const float half = activeWorldExtent() * 0.5F - 0.5F;
    for (float distance = 0.5F; distance <= desiredDistance; distance += 0.25F) {
        const glm::vec3 point = pivot + direction * distance;
        if (std::abs(point.x) > half || std::abs(point.z) > half ||
            point.y < terrain_.heightAt(point.x, point.z) + 0.45F) {
            allowed = std::max(0.5F, distance - 0.35F);
            break;
        }
    }
    for (const Entity& entity : world.entities()) {
        if (entity.id == followed)
            continue;
        const EntityDefinition* definition = resources_.entityDefinition(entity.renderId());
        if (!definition || definition->selectionRadius < 1.0F)
            continue;
        const float ground = terrain_.entityBaseHeight(entity.id,
                                                       entity.transform.position.x,
                                                       entity.transform.position.z) +
                             (entity.flight ? entity.transform.position.y : 0.0F);
        const glm::vec3 center{entity.transform.position.x,
                               ground + definition->selectionHeight * 0.5F,
                               entity.transform.position.z};
        const glm::vec3 offset = pivot - center;
        const float radius = definition->selectionRadius + 0.3F;
        const float b = glm::dot(offset, direction);
        const float c = glm::dot(offset, offset) - radius * radius;
        const float discriminant = b * b - c;
        if (discriminant < 0.0F)
            continue;
        const float hit = -b - std::sqrt(discriminant);
        if (hit > 0.5F && hit < allowed)
            allowed = std::max(0.5F, hit - 0.3F);
    }
    CameraView result = desired;
    result.position = pivot + direction * allowed;
    if (anchor) result.target=result.position+glm::normalize(desired.target-desired.position)*100.F;
    result.view = glm::lookAt(result.position, result.target, {0.0F, 1.0F, 0.0F});
    return result;
}

float Renderer::terrainHeightAt(float worldX, float worldZ) const {
    return terrain_.heightAt(worldX, worldZ);
}

} // namespace strategy
