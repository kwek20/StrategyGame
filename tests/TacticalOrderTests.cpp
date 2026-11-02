#include "TerrainLevelingFixture.hpp"
#include "gameplay/DefinitionRegistry.hpp"
#include "persistence/SaveGame.hpp"
#include "simulation/CommandCodec.hpp"
#include "simulation/CombatRules.hpp"
#include "simulation/GameSession.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
strategy::EntityId add(strategy::GameSession& session, const strategy::DefinitionRegistry& definitions,
                       strategy::PlayerId owner, glm::vec2 position) {
    auto& unit = session.world().createEntity("light_tank", "light_tank", owner);
    definitions.initializeEntity(unit);
    unit.transform.position = {position.x, 0, position.y};
    // These targets are passive fixtures; stance retaliation is tested separately below.
    if (owner == 2) unit.unitControl.combatStance = strategy::CombatStance::holdFire;
    return unit.id;
}
}
int strategyTestMain() {
    using namespace strategy;
    DefinitionRegistry definitions;
    GameSession session{definitions, 17, "france"};
    const_cast<Terrain&>(session.terrain()) = test::levelingFixture(0);
    std::uint64_t sequence = 0;
    const auto issue = [&](EntityId id, TacticalOrderKind kind, glm::vec3 destination = {}, EntityId target = 0, bool queued = false) {
        require(session.submit({1, ++sequence, TacticalOrderCommand{id,{kind,destination,target},queued}}), "Submit tactical order");
    };
    const auto setup = [&]() {
        session.world().replaceEntities({});
        (void)session.consumeCombatShots();
        const auto id = add(session, definitions, 1, {0,-12});
        session.advanceTicks();
        return id;
    };
    auto a = setup();
    issue(a,TacticalOrderKind::move,{0,0,0});
    issue(a,TacticalOrderKind::move,{12,0,0},0,true);
    issue(a,TacticalOrderKind::hold,{},0,true);
    session.advanceTicks();
    require(session.world().findEntity(a)->unitControl.orderQueue.size()==2, "Shift appends without replacing the active move");
    session.advanceTicks(600);
    auto* actor = session.world().findEntity(a);
    require(actor->unitControl.order==UnitOrderKind::holdPosition && actor->unitControl.orderQueue.empty() &&
            glm::length(glm::vec2{actor->transform.position.x-12,actor->transform.position.z}) < 1,
            "Move, Move, Hold executes sequentially and ends at the last destination");
    issue(a,TacticalOrderKind::move,{20,0,0},0,true);
    session.advanceTicks(20);
    require(actor->unitControl.orderQueue.size()==1 && actor->unitControl.order==UnitOrderKind::holdPosition,
            "Hold is persistent until replaced or stopped");
    session.submit({1,++sequence,StopUnitCommand{a}}); session.advanceTicks();
    require(actor->unitControl.order==UnitOrderKind::idle && actor->unitControl.orderQueue.empty() && !actor->unitControl.tacticalOrder,
            "Stop clears current and queued orders");
    issue(a,TacticalOrderKind::hold);
    issue(a,TacticalOrderKind::move,{-12,0,0},0,true);
    issue(a,TacticalOrderKind::move,{20,0,0}); session.advanceTicks();
    require(actor->unitControl.orderQueue.empty() && actor->unitControl.order==UnitOrderKind::move,
            "An unqueued order replaces the queue");

    a=setup();
    auto b=add(session,definitions,2,{0,8}); session.advanceTicks();
    issue(a,TacticalOrderKind::hold); session.advanceTicks(70);
    actor=session.world().findEntity(a);
    require(actor->transform.position==glm::vec3(0,0,-12) && actor->combat.shotsFired>0,
            "Hold fires within range without moving");
    session.world().findEntity(b)->transform.position.z=50;
    const auto shots=actor->combat.shotsFired; session.advanceTicks(90);
    require(actor->transform.position==glm::vec3(0,0,-12) && actor->combat.shotsFired==shots,
            "Hold never pursues an out-of-range target");
    issue(a,TacticalOrderKind::move,{0,0,12});
    session.world().findEntity(b)->transform.position={8,0,0};
    session.advanceTicks(180);
    require(actor->combat.shotsFired==shots && actor->transform.position.z>0,
            "Move ignores enemies and does not stop to attack");

    a=setup(); b=add(session,definitions,2,{0,8}); session.advanceTicks();
    session.world().findEntity(b)->health.current=32;
    issue(a,TacticalOrderKind::attackMove,{0,0,40});
    issue(a,TacticalOrderKind::hold,{},0,true);
    session.advanceTicks(900);
    actor=session.world().findEntity(a);
    require(!session.world().findEntity(b) && actor->combat.shotsFired>0,
            "Attack-move engages and destroys an enemy encountered en route");
    require(actor->unitControl.order==UnitOrderKind::holdPosition && actor->unitControl.orderQueue.empty() && actor->transform.position.z>38,
            "Attack-move resumes its original destination after the kill, then advances the queue");

    a=setup(); b=add(session,definitions,2,{0,8}); session.advanceTicks();
    issue(a,TacticalOrderKind::attackMove,{0,0,40}); session.advanceTicks();
    actor=session.world().findEntity(a);
    require(actor->unitControl.tacticalEngaged,"Attack-move records an engagement");
    session.world().findEntity(b)->transform.position={90,0,80}; session.advanceTicks(2);
    require(actor->unitControl.order==UnitOrderKind::move && !actor->unitControl.tacticalEngaged &&
            actor->unitControl.tacticalOrder->destination==glm::vec3(0,0,40),
            "Lost visibility abandons pursuit and retains the original attack-move goal");

    a=setup(); b=add(session,definitions,2,{0,8}); session.advanceTicks();
    issue(a,TacticalOrderKind::move,{0,0,-5});
    issue(a,TacticalOrderKind::attack,{},b,true);
    issue(a,TacticalOrderKind::hold,{},0,true);
    session.world().destroyEntity(b); session.advanceTicks(300);
    require(session.world().findEntity(a)->unitControl.order==UnitOrderKind::holdPosition,
            "A dead queued target is skipped without stalling subsequent orders");

    a=setup(); b=add(session,definitions,2,{0,8}); session.advanceTicks();
    session.world().findEntity(b)->health.current=32;
    issue(a,TacticalOrderKind::attack,{},b);
    issue(a,TacticalOrderKind::move,{12,0,-12},0,true);
    issue(a,TacticalOrderKind::hold,{},0,true);
    session.advanceTicks(600);
    actor=session.world().findEntity(a);
    require(!session.world().findEntity(b) && actor->unitControl.order==UnitOrderKind::holdPosition &&
            glm::length(glm::vec2{actor->transform.position.x-12,actor->transform.position.z+12})<1,
            "A successful explicit attack advances to queued Move and Hold");

    // Firing-line obstruction must never turn Hold into a repositioning order.
    a=setup(); b=add(session,definitions,2,{0,8});
    auto& cover=session.world().createEntity("tank_factory","tank_factory",1);
    definitions.initializeEntity(cover); cover.transform.position={0,0,0};
    session.advanceTicks(); issue(a,TacticalOrderKind::hold); session.advanceTicks(90);
    actor=session.world().findEntity(a);
    require(actor->combat.shotsFired==0 && actor->transform.position==glm::vec3(0,0,-12),
            "Hold remains stationary when terrain or a building blocks the shot");

    a=setup(); b=add(session,definitions,2,{0,8}); session.advanceTicks();
    issue(a,TacticalOrderKind::attackMove,{0,0,40});
    issue(a,TacticalOrderKind::hold,{},0,true); session.advanceTicks();
    actor=session.world().findEntity(a);
    const auto checksum=session.stateChecksum();
    actor->unitControl.orderQueue.push_back({TacticalOrderKind::move,{1,0,1}});
    require(checksum!=session.stateChecksum(),"Queued orders participate in authoritative checksums");
    actor->unitControl.orderQueue.pop_back();
    const auto path=std::filesystem::temp_directory_path()/"strategy_tactical_orders.json";
    SaveGame::write(path,17,session.world(),&session.players());
    const auto saved=SaveGame::read(path);
    const auto found=std::find_if(saved.entities.begin(),saved.entities.end(),[&](const auto& e){return e.id==a;});
    require(found!=saved.entities.end() && found->unitControl.tacticalOrder &&
            found->unitControl.tacticalOrder->kind==TacticalOrderKind::attackMove &&
            found->unitControl.tacticalOrder->destination==glm::vec3(0,0,40) &&
            found->unitControl.orderQueue.size()==1 && found->unitControl.tacticalEngaged &&
            found->unitControl.engagementAnchor==actor->unitControl.engagementAnchor,
            "Save/load retains active attack-move, engagement state and queued Hold");
    auto loadedActor=*found;
    session.world().replaceEntities({loadedActor});
    session.advanceTicks(900);
    require(session.world().findEntity(a)->unitControl.order==UnitOrderKind::holdPosition &&
            session.world().findEntity(a)->transform.position.z>38,
            "Loaded attack-move resumes after its target disappears and completes the queue");
    std::filesystem::remove(path);
    for(const auto kind:{TacticalOrderKind::move,TacticalOrderKind::attack,TacticalOrderKind::attackMove,TacticalOrderKind::hold}) {
        const PlayerCommand command{1,100,TacticalOrderCommand{a,{kind,{1,2,3},b},true}};
        auto bytes=CommandCodec::encode(command);
        const auto decoded=CommandCodec::decode(bytes);
        require(decoded && std::get<TacticalOrderCommand>(decoded->payload).queued &&
                std::get<TacticalOrderCommand>(decoded->payload).order.kind==kind &&
                std::get<TacticalOrderCommand>(decoded->payload).order.destination==glm::vec3(1,2,3),
                "Every tactical command round-trips over the wire");
        bytes.back()=std::byte{2};
        require(!CommandCodec::decode(bytes),"Malformed queue flags are rejected");
    }
    const auto stance = [&](EntityId id, CombatStance value, PlayerId owner = 1) {
        require(session.submit({owner, ++sequence, SetCombatStanceCommand{id, value}}), "Submit stance");
        session.advanceTicks();
    };
    const auto distance = [](glm::vec3 p, glm::vec3 q) { return glm::length(glm::vec2{p.x-q.x,p.z-q.z}); };
    a=setup(); b=add(session,definitions,2,{0,4});
    session.advanceTicks(90); actor=session.world().findEntity(a);
    require(actor->unitControl.combatStance==CombatStance::defensive && actor->combat.shotsFired>0 &&
            actor->transform.position==glm::vec3(0,0,-12), "Default Defensive fires while idle without moving");
    session.world().findEntity(b)->transform.position={0,0,20};
    const auto defensiveShots=actor->combat.shotsFired;
    session.advanceTicks(90);
    require(actor->combat.shotsFired==defensiveShots && actor->transform.position==glm::vec3(0,0,-12),
            "Defensive does not chase a retreating enemy");

    a=setup(); b=add(session,definitions,2,{0,4});
    auto& shield=session.world().createEntity("tank_factory","tank_factory",1);
    definitions.initializeEntity(shield); shield.transform.position={0,0,-4};
    session.advanceTicks(90); actor=session.world().findEntity(a);
    require(actor->combat.shotsFired==0 && actor->transform.position==glm::vec3(0,0,-12),
            "Defensive does not leave its post to find a firing line");

    a=setup(); b=add(session,definitions,2,{0,4}); stance(a,CombatStance::holdFire);
    issue(a,TacticalOrderKind::hold); session.advanceTicks(90); actor=session.world().findEntity(a);
    require(actor->combat.shotsFired==0, "Hold Fire suppresses automatic Hold firing");
    issue(a,TacticalOrderKind::attackMove,{0,0,30}); session.advanceTicks(100);
    require(actor->combat.shotsFired==0 && !actor->unitControl.tacticalEngaged && actor->transform.position.z>-10,
            "Hold Fire attack-move travels without acquiring enemies");
    issue(a,TacticalOrderKind::attack,{},b); session.advanceTicks(90);
    require(actor->combat.shotsFired>0, "Explicit attacks override Hold Fire");
    const auto beforeStance=actor->unitControl.combatStance;
    stance(a,CombatStance::aggressive,2);
    require(actor->unitControl.combatStance==beforeStance, "Enemy players cannot change a unit stance");
    stance(a,static_cast<CombatStance>(255));
    require(actor->unitControl.combatStance==beforeStance, "Invalid stance commands are ignored");

    a=setup(); b=add(session,definitions,2,{0,4});
    session.players().find(1)->researchedUpgrades["satellite.low_resolution"]=1;
    session.players().find(1)->researchedUpgrades["satellite.high_resolution"]=1;
    stance(a,CombatStance::aggressive); session.advanceTicks(12); actor=session.world().findEntity(a);
    require(actor->unitControl.tacticalEngaged && !actor->unitControl.tacticalOrder,
            "Aggressive idle acquisition is separate from explicit orders");
    const auto anchor=actor->unitControl.engagementAnchor;
    session.world().findEntity(b)->transform.position={0,0,16};
    session.advanceTicks(75);
    require(actor->transform.position.z>anchor.z+1 && actor->unitControl.tacticalEngaged,
            "Aggressive pursues an enemy leaving weapon range within its leash");
    const auto pursued=actor->transform.position;
    session.world().findEntity(b)->transform.position={0,0,80}; session.advanceTicks();
    require(actor->unitControl.returningToAnchor && !actor->unitControl.tacticalEngaged,
            "Aggressive abandons a visible target beyond the fixed leash and returns");
    const auto statePath=std::filesystem::temp_directory_path()/"strategy_stances.json";
    const auto fingerprint=session.stateChecksum();
    actor->unitControl.combatStance=CombatStance::holdFire;
    require(fingerprint!=session.stateChecksum(),"Stances affect authoritative checksums");
    actor->unitControl.combatStance=CombatStance::aggressive;
    actor->unitControl.returningToAnchor=false;
    require(fingerprint!=session.stateChecksum(),"Return phase affects authoritative checksums");
    actor->unitControl.returningToAnchor=true;
    SaveGame::write(statePath,17,session.world(),&session.players());
    const auto stanceSave=SaveGame::read(statePath);
    session.world().replaceEntities(stanceSave.entities); actor=session.world().findEntity(a);
    require(actor->unitControl.combatStance==CombatStance::aggressive && actor->unitControl.returningToAnchor &&
            actor->unitControl.engagementAnchor==anchor,"Save/load preserves stance and return phase");
    session.advanceTicks(400);
    require(distance(actor->transform.position,anchor)<1 && distance(pursued,anchor)>1 &&
            !actor->unitControl.returningToAnchor,"Loaded autonomous pursuit returns to its original post");
    {
        std::ifstream input(statePath);
        std::string malformed{std::istreambuf_iterator<char>{input},std::istreambuf_iterator<char>{}};
        input.close();
        const auto field=malformed.find("\"combatStance\"");
        require(field!=std::string::npos,"Current saves explicitly contain combat stance");
        malformed.replace(field,14,"\"legacyStance\"");
        std::ofstream output(statePath); output<<malformed; output.close();
        bool rejected=false;
        try { (void)SaveGame::read(statePath); } catch(const std::runtime_error&) { rejected=true; }
        require(rejected,"Saves missing the required current stance field are rejected");
    }
    std::filesystem::remove(statePath);

    a=setup(); b=add(session,definitions,2,{0,4}); stance(a,CombatStance::aggressive);
    session.advanceTicks(12); actor=session.world().findEntity(a);
    session.world().findEntity(b)->transform.position={0,0,16}; session.advanceTicks(40);
    stance(a,CombatStance::holdFire);
    require(!actor->unitControl.tacticalEngaged && actor->unitControl.returningToAnchor,
            "Switching to Hold Fire ends automatic pursuit immediately");
    session.advanceTicks(300);
    require(distance(actor->transform.position,glm::vec3{0,0,-12})<1,"Stance switch retains return destination");

    a=setup(); b=add(session,definitions,2,{0,4}); stance(a,CombatStance::aggressive);
    session.advanceTicks(12); actor=session.world().findEntity(a);
    issue(a,TacticalOrderKind::move,{12,0,-12},0,true); session.advanceTicks(240);
    require(actor->unitControl.orderQueue.empty() && actor->transform.position.x>10,
            "Queued explicit movement takes precedence over idle aggression");
    issue(a,TacticalOrderKind::hold); session.advanceTicks(12);
    const auto holdOrigin=actor->transform.position;
    session.world().findEntity(b)->transform.position={0,0,60}; session.advanceTicks(90);
    require(actor->transform.position==holdOrigin,"Hold Position forbids pursuit even in Aggressive stance");

    a=setup(); b=add(session,definitions,2,{0,4}); stance(a,CombatStance::holdFire);
    session.submit({1,++sequence,PossessUnitCommand{a}}); session.advanceTicks();
    actor=session.world().findEntity(a);
    require(actor->authority.directController==1 && !actor->unitControl.tacticalEngaged,"Possession cancels automatic engagement");
    const auto manualAim=combatAimPoint(definitions,session.terrain(),*session.world().findEntity(b));
    session.submit({1,++sequence,AimWeaponCommand{a,manualAim,true,true}}); session.advanceTicks(90);
    require(actor->combat.shotsFired>0 && actor->unitControl.combatStance==CombatStance::holdFire,
            "Direct-control fire ignores the autonomous stance");

    for(const auto value:{CombatStance::aggressive,CombatStance::defensive,CombatStance::holdFire}) {
        auto bytes=CommandCodec::encode({1,100,SetCombatStanceCommand{a,value}});
        auto decoded=CommandCodec::decode(bytes);
        require(decoded && std::get<SetCombatStanceCommand>(decoded->payload).stance==value,"Stances round-trip over the wire");
        bytes.back()=std::byte{3}; require(!CommandCodec::decode(bytes),"Invalid stance bytes are rejected");
    }
    return 0;
}
