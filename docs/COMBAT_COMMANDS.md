# Unit commands and combat stances

The Orders settings section and unit action palette expose the following actions. The default
keys avoid the strategy camera's WASD keys, hub focus H, and possession P. All are remappable.

| Action | Default | Behaviour |
| --- | --- | --- |
| Context order | Right-click | Move on ground; attack an enemy. Existing drone work actions retain precedence. |
| Formation move | Right-drag ground | Draw frontage, preview slots and facing, release to commit. Shift queues. |
| Move | M, then left-click | Move without stopping to acquire or pursue enemies. |
| Attack / Attack-move | J, then left-click | Focus an enemy, or advance to ground while engaging enemies encountered within weapon range. |
| Hold position | K | Stop translating and fire at eligible visible enemies within range and with a clear firing line. |
| Stop | X | Cancel the active order and all pending tactical and construction orders. |
| Queue unit order | Shift | Append Move, Attack, Attack-move or Hold to that unit's queue. |
| Cancel target selection | Escape | Leave the command targeting mode without pausing. |

Hold is persistent: orders queued after it wait until Hold is replaced or Stop clears the queue.
Hold Fire suppresses its automatic firing; Hold still prevents translation in every stance.
Unqueued orders replace the active tactical order and queue. Stop never queues. General tactical
queues are separate from drone construction batches and producer training queues; Shift on drone
work targets continues to use the existing work behaviour. General gather/repair/patrol queues
are not introduced here. Direct control cancels the possessed unit's tactical plan.

Attack-move retains its original requested destination separately from the temporary firing route.
It resumes after the enemy dies, becomes invalid, exceeds the stance's pursuit limit or disappears
from current visibility. Defensive attack-move fires from its engagement point and resumes if the
target leaves range or the shot becomes blocked. Aggressive attack-move can pursue and find a firing
position within its fixed leash. A blocked attack-move target with no reachable firing position is
skipped while the unit resumes its route; it will not immediately reacquire that same target during
the resumed order. Explicit attacks search for a clear position from the unit's current side first,
then widen around the target. If none is reachable, the attack ends once and queued orders continue.
The failed target is excluded from automatic fire until it leaves range or visibility; a new explicit
attack command clears that exclusion.
Friendly attackers reserve their committed firing positions so they spread around a target instead
of converging on the same spot. Hold Fire attack-move travels without automatic engagement.
Movement and collision retain the shared terrain rules.
Targets are selected by nearest eligible boundary distance, with entity ID as the stable tie-breaker.
An explicit target order takes precedence over automatic acquisition. A destroyed explicit target
completes the order; a target lost in fog can only be investigated at its last observed location.
A queued target that is dead or no longer visible when its order starts is skipped.

The current tank weapon fires after stopping for an attack. Move does not add firing-on-the-move
support. Stop leaves units idle and preserves their stance, so they may automatically engage again.
Use Hold Fire to stop automatic firing. Role-based placement, shared group firing slots, patrol and
synchronized advances remain separate follow-ups.
Arrival formations are described in `UNIT_FORMATIONS.md`.

## Selection controls and order feedback

Single-type and mixed friendly selections share Move, Attack/Attack-move, Hold, Stop, formation
and stance controls. Eligibility is shared with command execution: dead, enemy, building and
possessed entities do not receive tactical unit orders. Attack and Attack-move apply only to armed
units; unarmed units keep their current orders. Explicit Move does not change producer rallies;
contextual right-click retains producer rally behaviour. Filter portraits expose specialized
construction and production controls. Construction palettes retain their existing action shortcuts.

Selected friendly units always display their tactical queues, without holding Shift. Current Move
uses a cyan destination ring, formation arrival adds a facing arrow, Attack uses red brackets,
Attack-move uses orange chevrons, Hold uses a shield, and producer rally uses a yellow flag.
Queued orders have numbered markers and dashed terrain-following connections. These connections
show order sequence, not calculated navigation routes. Common destinations and connections are
coalesced to reduce clutter. Drone construction batches also show their queued destinations.

Attack markers use a visible target or the current attack's last-observed position. Queued attacks
on hidden targets and their unknown connections are concealed. Attack-move keeps its original goal
visible during temporary engagements. Markers and numbers render before opaque HUD panels.

Immediate movement is planned before replacing existing orders. A failed destination preserves
that unit's previous task and queue. Formation commits move reachable members and retain failed
members' existing orders. Unarmed members are excluded before attack-move formation assignment.
Queued destinations are resolved when executed; an unavailable queued request is skipped with
feedback. Ordinary temporary traffic congestion retains the accepted order and retry behaviour.
The HUD aggregates failed destinations/targets, power recovery and full queues into a short alert.
Execution feedback and marker models are transient; command wire version and save format are unchanged.
Formation dragging remains local-only validation with no pathfinding.

## Combat stances

Armed mobile units expose three stance buttons in the command panel, applied to all selected units.
An active button means all applicable selected units share that stance; mixed stances have no active
button. Orders settings also expose three remappable shortcuts, initially unbound to avoid conflicts.
Stances are persistent preferences, not queued orders. Changing stance preserves active explicit
orders and queues. Explicit target attacks and direct-control fire override Hold Fire.

| Stance | Idle behaviour | Automatic pursuit |
| --- | --- | --- |
| Defensive (default) | Fire at eligible visible enemies within weapon range with a clear shot. | None; do not move around cover. |
| Aggressive | Acquire visible enemies within weapon range. | Pursue within two weapon ranges of the fixed engagement origin, then return to that origin. |
| Hold Fire | No automatic acquisition or firing. | None. |

Automatic engagements never interrupt Move, construction, gathering, repair, battery recovery or
possession. Arriving at a formation slot completes facing before idle stance behaviour resumes.
Hold Position remains stationary even in Aggressive. Queued explicit orders take precedence over
idle aggression. An aggressive idle unit returns after losing visibility, target death, switching to
Hold Fire or exceeding its pursuit leash. It does not acquire new targets during the return. An
attack-move instead resumes its original destination. Explicit new orders cancel the return.

`assets/gameplay/rules.json` owns the aggressive pursuit range multiplier (2) and idle acquisition
interval (6 fixed ticks, 0.2 seconds). Idle acquisition is staggered by entity ID; retained targets
still aim and fire each tick. Targets use the existing team, visibility, range and weapon-domain
rules, nearest boundary distance and stable ID tie-breaks on acquisition. Idle Defensive retains an
eligible current target instead of switching targets every tick. Explicit attacks retain their existing
last-observed-location behaviour; autonomous pursuit never follows targets through fog.

## Authoritative state and validation

`TacticalOrderCommand` uses variant index 31; `FormationMoveCommand` appends index 32.
`SetCombatStanceCommand` appends variant index 33. Wire version 18 includes stance commands,
formation spacing/layout and optional arrival facing; older command streams are rejected.
Each mobile unit owns an optional active tactical request, up to 128 queued requests, its engagement
anchor, engagement flag, combat stance and return phase. The existing unit order and movement destination execute the request;
transient navigation paths are rebuilt normally. Queues and engagement state participate in saves
and checksums. Save format remains 1 under the pre-release policy; older saves missing these fields
are rejected, with no fallback readers. Stance and return state are required current fields too.
The terrain generation revision is unchanged.

Focused checks: `unit_tactical_orders` covers sequential movement, persistent Hold, replacement and
Stop, ordinary movement near enemies, attack-move completion/resumption, lost visibility, obsolete
queued targets, cover, idle stances, bounded pursuit/return, Hold Fire overrides, save/load continuation,
required stance fields, checksums and command decoding. `key_bindings`
covers modifier sharing and shifted command shortcuts. `tank_direct_controls` checks the actual
HUD buttons and Shift order input as well as the existing possession controls. The existing
`unit_group_movement` and `tank_movement_combat` cases cover shared movement and combat, including
distinct firing positions for multiple tanks attacking through cover.
