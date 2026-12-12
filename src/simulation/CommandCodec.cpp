#include "simulation/CommandCodec.hpp"

#include <bit>
#include <cmath>
#include <type_traits>

namespace strategy {
namespace {
template <class Value> void write(std::vector<std::byte>& output, Value value) {
    using Bits = std::conditional_t<sizeof(Value) == 8, std::uint64_t, std::uint32_t>;
    Bits bits = std::bit_cast<Bits>(value);
    for (std::size_t index = 0; index < sizeof(Value); ++index)
        output.push_back(static_cast<std::byte>((bits >> (index * 8)) & 0xffU));
}
template <class Value> bool read(std::span<const std::byte>& input, Value& value) {
    if (input.size() < sizeof(Value)) return false;
    using Bits = std::conditional_t<sizeof(Value) == 8, std::uint64_t, std::uint32_t>;
    Bits bits = 0;
    for (std::size_t index = 0; index < sizeof(Value); ++index)
        bits |= static_cast<Bits>(std::to_integer<unsigned>(input[index])) << (index * 8);
    value = std::bit_cast<Value>(bits);
    input = input.subspan(sizeof(Value));
    return true;
}
void writeString(std::vector<std::byte>& output, std::string_view value) {
    write(output, static_cast<std::uint32_t>(value.size()));
    for (char character : value)
        output.push_back(static_cast<std::byte>(character));
}
bool readString(std::span<const std::byte>& input, std::string& value) {
    std::uint32_t size = 0;
    if (!read(input, size) || input.size() < size)
        return false;
    value.assign(reinterpret_cast<const char*>(input.data()), size);
    input = input.subspan(size);
    return true;
}
} // namespace

std::vector<std::byte> CommandCodec::encode(const PlayerCommand& command) {
    std::vector<std::byte> result;
    result.push_back(std::byte{18});
    write(result, command.player);
    write(result, command.sequence);
    result.push_back(static_cast<std::byte>(command.payload.index()));
    std::visit([&](const auto& payload) {
        write(result, payload.entity);
        using T = std::decay_t<decltype(payload)>;
        if constexpr (std::is_same_v<T, SetCombatStanceCommand>) {
            result.push_back(static_cast<std::byte>(payload.stance));
        } else if constexpr (std::is_same_v<T, FormationMoveCommand>) {
            write(result,static_cast<std::uint32_t>(payload.units.size()));
            for (auto id:payload.units) write(result,id);
            write(result,payload.center.x); write(result,payload.center.y);
            write(result,payload.facingDegrees);
            result.push_back(static_cast<std::byte>(payload.spacing));
            result.push_back(static_cast<std::byte>(payload.layout));
            result.push_back(payload.queued ? std::byte{1} : std::byte{0});
            result.push_back(payload.attackMove ? std::byte{1} : std::byte{0});
        } else if constexpr (std::is_same_v<T, TacticalOrderCommand>) {
            result.push_back(static_cast<std::byte>(payload.order.kind));
            write(result, payload.order.destination.x);
            write(result, payload.order.destination.y);
            write(result, payload.order.destination.z);
            write(result, payload.order.target);
            result.push_back(payload.order.facingDegrees ? std::byte{1} : std::byte{0});
            if (payload.order.facingDegrees) write(result,*payload.order.facingDegrees);
            result.push_back(payload.queued ? std::byte{1} : std::byte{0});
        } else if constexpr (std::is_same_v<T, DirectVehicleInputCommand>) {
            write(result, payload.throttle);
            write(result, payload.steering);
            result.push_back(payload.brake ? std::byte{1} : std::byte{0});
        } else if constexpr (std::is_same_v<T, AimWeaponCommand>) {
            write(result,payload.position.x); write(result,payload.position.y); write(result,payload.position.z);
            result.push_back(payload.firing ? std::byte{1} : std::byte{0});
            result.push_back(payload.pressed ? std::byte{1} : std::byte{0});
        } else if constexpr (std::is_same_v<T, DirectUnitInputCommand>) {
            write(result, payload.movement.x); write(result, payload.movement.y);
            result.push_back(payload.running ? std::byte{1} : std::byte{0});
            write(result, payload.facingDegrees);
        } else if constexpr (std::is_same_v<T, MoveUnitCommand>) {
            write(result, payload.destination.x); write(result, payload.destination.y);
            write(result, payload.destination.z);
        } else if constexpr (std::is_same_v<T, SetRallyPointCommand>) {
            result.push_back(payload.position ? std::byte{1} : std::byte{0});
            if (payload.position) {
                write(result, payload.position->x);
                write(result, payload.position->y);
            }
        } else if constexpr (std::is_same_v<T, GatherResourceCommand>) {
            write(result, payload.resource); write(result, payload.processor);
        }
        else if constexpr (std::is_same_v<T, DeliverResourceCommand>) write(result, payload.processor);
        else if constexpr (std::is_same_v<T, SetPreferredProcessorCommand>) write(result, payload.processor);
        else if constexpr (std::is_same_v<T, SetDeliveryOutputCommand>) writeString(result, payload.output);
        else if constexpr (std::is_same_v<T, ConnectPowerCommand> ||
                           std::is_same_v<T, DisconnectPowerCommand>) write(result, payload.target);
        else if constexpr (std::is_same_v<T, SetPowerPriorityCommand>)
            result.push_back(static_cast<std::byte>(payload.priority));
        else if constexpr (std::is_same_v<T, SetPowerEnabledCommand> ||
                           std::is_same_v<T, SetPowerDischargeEnabledCommand> ||
                           std::is_same_v<T, SetPowerConsumptionEnabledCommand> ||
                           std::is_same_v<T, SetPowerOutputEnabledCommand>)
            result.push_back(payload.enabled ? std::byte{1} : std::byte{0});
        else if constexpr (std::is_same_v<T, AttackEntityCommand>) write(result, payload.target);
        else if constexpr (std::is_same_v<T, StartRecipeCommand>) writeString(result, payload.recipeId.value);
        else if constexpr (std::is_same_v<T, StartUpgradeCommand>) writeString(result, payload.upgradeId);
        else if constexpr (std::is_same_v<T, PlaceBuildingCommand>) {
            writeString(result, payload.buildingId);
            write(result,payload.position.x); write(result,payload.position.y); write(result,payload.position.z);
            write(result, static_cast<std::uint32_t>(payload.builders.size()));
            for (EntityId builder : payload.builders) write(result, builder);
            write(result, payload.rotationDegrees);
            result.push_back(payload.queueBuilders ? std::byte{1} : std::byte{0});
        } else if constexpr (std::is_same_v<T, ConstructCommand>) {
            write(result, payload.building);
            result.push_back(payload.queued ? std::byte{1} : std::byte{0});
        } else if constexpr (std::is_same_v<T, RepairCommand>)
            write(result, payload.target);
        else if constexpr (std::is_same_v<T, CancelProductionCommand>) write(result, payload.queueIndex);
    }, command.payload);
    return result;
}

std::optional<PlayerCommand> CommandCodec::decode(std::span<const std::byte> input) {
    if (input.empty() || input.front() != std::byte{18})
        return std::nullopt;
    input = input.subspan(1);
    PlayerCommand result;
    if (!read(input, result.player) || !read(input, result.sequence) || input.empty()) return std::nullopt;
    const unsigned kind = std::to_integer<unsigned>(input.front()); input = input.subspan(1);
    EntityId entity{}; if (!read(input, entity)) return std::nullopt;
    switch (kind) {
    case 0: result.payload = PossessUnitCommand{entity}; break;
    case 1: result.payload = ReleaseUnitCommand{entity}; break;
    case 2: { DirectUnitInputCommand value{entity};
        if (!read(input,value.movement.x)||!read(input,value.movement.y)||input.empty()) return std::nullopt;
        value.running=input.front()!=std::byte{0}; input=input.subspan(1);
        if(!read(input,value.facingDegrees)) return std::nullopt; result.payload=value; break; }
    case 3: { MoveUnitCommand value{entity}; if(!read(input,value.destination.x)||!read(input,value.destination.y)||!read(input,value.destination.z)) return std::nullopt; result.payload=value; break; }
    case 4: { EntityId target{}, processor{}; if(!read(input,target)||!read(input,processor)) return std::nullopt; result.payload=GatherResourceCommand{entity,target,processor}; break; }
    case 5: { EntityId target{}; if(!read(input,target)) return std::nullopt; result.payload=AttackEntityCommand{entity,target}; break; }
    case 6: {
        StartRecipeCommand value;
        value.entity = entity;
        std::string recipe;
        if (!readString(input, recipe)) return std::nullopt;
        value.recipeId = RecipeId{recipe};
        result.payload = std::move(value);
        break;
    }
    case 7: {
        StartUpgradeCommand value{entity};
        if (!readString(input, value.upgradeId)) return std::nullopt;
        result.payload = std::move(value);
        break;
    }
    case 8: {
        PlaceBuildingCommand value{entity};
        std::uint32_t builderCount = 0;
        if(!readString(input,value.buildingId)||!read(input,value.position.x)||
           !read(input,value.position.y)||!read(input,value.position.z)||
           !read(input,builderCount) || builderCount > 1024) return std::nullopt;
        value.builders.reserve(builderCount);
        for (std::uint32_t index = 0; index < builderCount; ++index) {
            EntityId builder = 0;
            if (!read(input, builder)) return std::nullopt;
            value.builders.push_back(builder);
        }
        if (!read(input, value.rotationDegrees))
            return std::nullopt;
        if (input.empty() || std::to_integer<unsigned>(input.front()) > 1)
            return std::nullopt;
        value.queueBuilders = input.front() == std::byte{1};
        input = input.subspan(1);
        result.payload=std::move(value); break;
    }
    case 9: {
        EntityId building{};
        if (!read(input, building) || input.empty() || std::to_integer<unsigned>(input.front()) > 1)
            return std::nullopt;
        const bool queued = input.front() == std::byte{1};
        input = input.subspan(1);
        result.payload = ConstructCommand{entity, building, queued};
        break;
    }
    case 10: result.payload=StopConstructionCommand{entity}; break;
    case 11: result.payload=CancelConstructionCommand{entity}; break;
    case 12: { EntityId target{}; if(!read(input,target)) return std::nullopt; result.payload=RepairCommand{entity,target}; break; }
    case 13: { std::uint32_t index{}; if(!read(input,index)) return std::nullopt; result.payload=CancelProductionCommand{entity,index}; break; }
    case 14: result.payload=RechargeCommand{entity}; break;
    case 15: result.payload=StopUnitCommand{entity}; break;
    case 16: { EntityId processor{}; if(!read(input,processor)) return std::nullopt; result.payload=DeliverResourceCommand{entity,processor}; break; }
    case 17: { EntityId processor{}; if(!read(input,processor)) return std::nullopt; result.payload=SetPreferredProcessorCommand{entity,processor}; break; }
    case 18: { std::string output; if(!readString(input,output)) return std::nullopt; result.payload=SetDeliveryOutputCommand{entity,std::move(output)}; break; }
    case 19: { EntityId target{}; if(!read(input,target)) return std::nullopt; result.payload=ConnectPowerCommand{entity,target}; break; }
    case 20: { EntityId target{}; if(!read(input,target)) return std::nullopt; result.payload=DisconnectPowerCommand{entity,target}; break; }
    case 21: { if(input.empty()) return std::nullopt;
        const unsigned priority=std::to_integer<unsigned>(input.front()); input=input.subspan(1);
        if(priority>static_cast<unsigned>(PowerPriority::high)) return std::nullopt;
        result.payload=SetPowerPriorityCommand{entity,static_cast<PowerPriority>(priority)}; break; }
    case 22: { if(input.empty()) return std::nullopt; const bool enabled=input.front()!=std::byte{0}; input=input.subspan(1); result.payload=SetPowerEnabledCommand{entity,enabled}; break; }
    case 23: { if(input.empty()) return std::nullopt; const bool enabled=input.front()!=std::byte{0}; input=input.subspan(1); result.payload=SetPowerDischargeEnabledCommand{entity,enabled}; break; }
    case 24: { if(input.empty()) return std::nullopt; const bool enabled=input.front()!=std::byte{0}; input=input.subspan(1); result.payload=SetPowerConsumptionEnabledCommand{entity,enabled}; break; }
    case 25: { if(input.empty()) return std::nullopt; const bool enabled=input.front()!=std::byte{0}; input=input.subspan(1); result.payload=SetPowerOutputEnabledCommand{entity,enabled}; break; }
    case 26: {
        if (entity != 0) return std::nullopt;
        result.payload = AdvanceSatelliteCommand{};
        break;
    }
    case 30: {
        DirectVehicleInputCommand value{entity};
        if (!read(input, value.throttle) || !read(input, value.steering) || input.empty() ||
            !std::isfinite(value.throttle) || !std::isfinite(value.steering) ||
            std::abs(value.throttle) > 1 || std::abs(value.steering) > 1 ||
            std::to_integer<unsigned>(input.front()) > 1)
            return std::nullopt;
        value.brake = input.front() == std::byte{1};
        input = input.subspan(1);
        result.payload = value;
        break;
    }
    case 29: {
        if (entity != 0) return std::nullopt;
        result.payload = GrantResourcesCommand{};
        break;
    }
    case 27: {
        if (input.empty() || std::to_integer<unsigned>(input.front()) > 1) return std::nullopt;
        const bool enabled = input.front() == std::byte{1}; input = input.subspan(1);
        SetRallyPointCommand value{entity, std::nullopt};
        if (enabled) {
            glm::vec2 position;
            if (!read(input,position.x) || !read(input,position.y) ||
                !std::isfinite(position.x) || !std::isfinite(position.y)) return std::nullopt;
            value.position = position;
        }
        result.payload = value;
        break;
    }
    case 28: {
        AimWeaponCommand value{entity};
        if (!read(input,value.position.x) || !read(input,value.position.y) || !read(input,value.position.z) ||
            !std::isfinite(value.position.x) || !std::isfinite(value.position.y) || !std::isfinite(value.position.z) ||
            input.empty() || std::to_integer<unsigned>(input.front())>1) return std::nullopt;
        value.firing=input.front()==std::byte{1}; input=input.subspan(1);
        if (input.empty() || std::to_integer<unsigned>(input.front())>1) return std::nullopt;
        value.pressed=input.front()==std::byte{1}; input=input.subspan(1); result.payload=value; break;
    }
    case 31: {
        TacticalOrderCommand value{entity};
        if (input.empty() || std::to_integer<unsigned>(input.front()) > static_cast<unsigned>(TacticalOrderKind::hold)) return std::nullopt;
        value.order.kind = static_cast<TacticalOrderKind>(input.front()); input = input.subspan(1);
        if (!read(input,value.order.destination.x) || !read(input,value.order.destination.y) ||
            !read(input,value.order.destination.z) || !read(input,value.order.target) ||
            !std::isfinite(value.order.destination.x) || !std::isfinite(value.order.destination.y) ||
            !std::isfinite(value.order.destination.z) || input.empty() || std::to_integer<unsigned>(input.front()) > 1) return std::nullopt;
        const bool hasFacing=input.front()==std::byte{1}; input=input.subspan(1);
        if (hasFacing) {
            float facing{};
            if (!read(input,facing) || !std::isfinite(facing) || std::abs(facing)>360) return std::nullopt;
            value.order.facingDegrees=facing;
        }
        if (input.empty() || std::to_integer<unsigned>(input.front())>1) return std::nullopt;
        value.queued = input.front() == std::byte{1}; input = input.subspan(1);
        result.payload = value; break;
    }
    case 32: {
        FormationMoveCommand value{entity};
        std::uint32_t count{};
        if (!read(input,count) || count==0 || count>maximumFormationUnits) return std::nullopt;
        value.units.resize(count);
        for (auto& id:value.units) if (!read(input,id) || id==0) return std::nullopt;
        if (!read(input,value.center.x) || !read(input,value.center.y) ||
            !read(input,value.facingDegrees) || !std::isfinite(value.center.x) ||
            !std::isfinite(value.center.y) || !std::isfinite(value.facingDegrees) ||
            std::abs(value.facingDegrees) > 360.F || input.size()!=4 ||
            std::to_integer<unsigned>(input[0])>static_cast<unsigned>(FormationSpacing::wide) ||
            std::to_integer<unsigned>(input[1])>static_cast<unsigned>(FormationLayout::v) ||
            std::to_integer<unsigned>(input[2])>1 || std::to_integer<unsigned>(input[3])>1) return std::nullopt;
        value.spacing=static_cast<FormationSpacing>(input[0]);
        value.layout=static_cast<FormationLayout>(input[1]);
        value.queued=input[2]==std::byte{1}; value.attackMove=input[3]==std::byte{1};
        input=input.subspan(4); result.payload=std::move(value); break;
    }
    case 33: {
        if (input.size() != 1 || std::to_integer<unsigned>(input.front()) >
            static_cast<unsigned>(CombatStance::holdFire)) return std::nullopt;
        result.payload = SetCombatStanceCommand{entity, static_cast<CombatStance>(input.front())};
        input = input.subspan(1);
        break;
    }
    default: return std::nullopt;
    }
    return input.empty() ? std::optional<PlayerCommand>{std::move(result)} : std::nullopt;
}

} // namespace strategy
