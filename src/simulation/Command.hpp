#pragma once

#include "players/Player.hpp"
#include "gameplay/DefinitionRegistry.hpp"
#include "world/Entity.hpp"
#include "simulation/UnitFormation.hpp"

#include <cstdint>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <string>
#include <variant>
#include <vector>

namespace strategy {

struct PossessUnitCommand {
    EntityId entity{0};
};
struct ReleaseUnitCommand {
    EntityId entity{0};
};
struct DirectUnitInputCommand {
    EntityId entity{0};
    glm::vec2 movement{0.0F};
    bool running{false};
    float facingDegrees{0.0F};
};
struct MoveUnitCommand {
    EntityId entity{0};
    glm::vec3 destination{0.0F};
};
struct GatherResourceCommand {
    EntityId entity{0};
    EntityId resource{0};
    EntityId processor{0};
};
struct DeliverResourceCommand { EntityId entity{0}; EntityId processor{0}; };
struct SetPreferredProcessorCommand { EntityId entity{0}; EntityId processor{0}; };
struct SetDeliveryOutputCommand { EntityId entity{0}; std::string output; };
struct ConnectPowerCommand { EntityId entity{0}; EntityId target{0}; };
struct DisconnectPowerCommand { EntityId entity{0}; EntityId target{0}; };
struct SetPowerPriorityCommand { EntityId entity{0}; PowerPriority priority{PowerPriority::medium}; };
struct SetPowerEnabledCommand { EntityId entity{0}; bool enabled{true}; };
struct SetPowerDischargeEnabledCommand { EntityId entity{0}; bool enabled{true}; };
struct SetPowerConsumptionEnabledCommand { EntityId entity{0}; bool enabled{true}; };
struct SetPowerOutputEnabledCommand { EntityId entity{0}; bool enabled{true}; };
struct AttackEntityCommand {
    EntityId entity{0};
    EntityId target{0};
};
struct StartRecipeCommand {
    EntityId entity{0};
    RecipeId recipeId;
    StartRecipeCommand() = default;
    StartRecipeCommand(EntityId id, RecipeId recipe) : entity(id), recipeId(std::move(recipe)) {}
    StartRecipeCommand(EntityId id, std::string recipe) : entity(id), recipeId(std::move(recipe)) {}
};
struct StartUpgradeCommand {
    EntityId entity{0};
    std::string upgradeId;
};
// Player-wide instant grant; the common command envelope reserves entity 0.
struct AdvanceSatelliteCommand { EntityId entity{0}; };
struct PlaceBuildingCommand {
    EntityId entity{0};
    std::string buildingId;
    glm::vec3 position{0.0F};
    std::vector<EntityId> builders;
    float rotationDegrees{};
    bool queueBuilders{};
};
struct ConstructCommand {
    EntityId entity{0};
    EntityId building{0};
    bool queued{};
};
struct StopConstructionCommand { EntityId entity{0}; };
struct CancelConstructionCommand { EntityId entity{0}; };
struct RepairCommand { EntityId entity{0}; EntityId target{0}; };
struct CancelProductionCommand { EntityId entity{0}; std::uint32_t queueIndex{0}; };
struct RechargeCommand { EntityId entity{0}; };
struct StopUnitCommand { EntityId entity{0}; };
// Empty position clears the producer's rally point.
struct SetRallyPointCommand { EntityId entity{0}; std::optional<glm::vec2> position; };

struct AimWeaponCommand {
    EntityId entity{};
    glm::vec3 position{};
    bool firing{};
    bool pressed{};
};
struct GrantResourcesCommand { EntityId entity{0}; };
struct DirectVehicleInputCommand {
    EntityId entity{0};
    float throttle{0.0F};
    float steering{0.0F};
    bool brake{false};
};

struct TacticalOrderCommand {
    EntityId entity{};
    TacticalOrder order;
    bool queued{};
};

struct FormationMoveCommand {
    EntityId entity{};
    std::vector<EntityId> units;
    glm::vec2 center{};
    float facingDegrees{};
    FormationSpacing spacing{FormationSpacing::standard};
    FormationLayout layout{FormationLayout::box};
    bool queued{};
    bool attackMove{};
};

struct SetCombatStanceCommand {
    EntityId entity{};
    CombatStance stance{CombatStance::defensive};
};

using CommandPayload = std::variant<PossessUnitCommand,
                                    ReleaseUnitCommand,
                                    DirectUnitInputCommand,
                                    MoveUnitCommand,
                                    GatherResourceCommand,
                                    AttackEntityCommand,
                                    StartRecipeCommand,
                                    StartUpgradeCommand,
                                    PlaceBuildingCommand,
                                    ConstructCommand,
                                    StopConstructionCommand,
                                    CancelConstructionCommand,
                                    RepairCommand,
                                    CancelProductionCommand,
                                    RechargeCommand,
                                    StopUnitCommand,
                                    DeliverResourceCommand,
                                    SetPreferredProcessorCommand,
                                    SetDeliveryOutputCommand,
                                    ConnectPowerCommand,
                                    DisconnectPowerCommand,
                                    SetPowerPriorityCommand,
                                    SetPowerEnabledCommand,
                                    SetPowerDischargeEnabledCommand,
                                    SetPowerConsumptionEnabledCommand,
                                    SetPowerOutputEnabledCommand,
                                    AdvanceSatelliteCommand,
                                    SetRallyPointCommand,
                                    AimWeaponCommand,
                                    GrantResourcesCommand,
                                    DirectVehicleInputCommand,
                                    TacticalOrderCommand,
                                    FormationMoveCommand,
                                    SetCombatStanceCommand>;
// Keep new commands appended so their serialized variant indices remain stable.

struct PlayerCommand {
    PlayerId player{0};
    std::uint64_t sequence{0};
    CommandPayload payload;
};

} // namespace strategy
