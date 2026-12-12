# Arrival formations and camera controls

## Player interaction

Right-click retains contextual movement/attack/work/rally behaviour. With friendly movable units
selected, press and hold right-click on the desired arrival point, then drag toward the direction
the units should face. The preview arrow follows that direction; drag length also sets formation
frontage. The arrival point stays fixed if the camera moves. Release commits; Shift at release queues.
Escape, a left-click during the gesture, focus loss, Stop or possession cancels the preview.
Building placement is a separate context: right-click still rotates a building by 45 degrees.
Dragging on the minimap remains a normal click/drag distinction and does not draw a formation.

The command panel has two independent cycling controls. **Spacing** cycles Tight, Standard and Wide;
these preserve the former Line, Loose and Spread spacing distances. **Layout** cycles Line, Box and V.
The click point is the formation center, and drag direction sets arrival facing. Layout and spacing
determine every slot, so drag length does not change formation size. Passing lanes are retained
between parked ground units. Single-unit drags set that destination and facing.
This is an arrival arrangement, not a rigid marching formation: units keep independent movement
speeds, route through gaps separately, engage independently during attack-move, and face the chosen
heading on arrival. Tanks align both hull and turret before the next queued order begins.
J followed by a right-drag creates an attack-move formation; an ordinary right-drag creates Move.
Attack-move excludes unarmed units before slot assignment and leaves their existing orders intact.

Cyan footprints/arrows indicate locally valid slots; amber indicates an adjusted slot; red indicates
no local position was found. These are local placement previews, not promises of complete routes.
Commit checks full routes before replacing a member's current order. Unusable or unreachable slots
do not replace that member's existing order or queue; reachable members still move. One combined
outcome reports the accepted and failed counts. Selected units always show their queued destinations,
numbered order connections and arrival facing as described in `COMBAT_COMMANDS.md`.
No hidden enemy positions are used for
combat acquisition; ordinary collision/pathfinding still validates movement at execution.

## Camera bindings

- Standard camera movement remains WASD; middle-drag pans without also rotating.
- Right-drag rotates the camera when no movable friendly unit is selected. A short right-click still
  issues the normal contextual command, including producer rallies.
- Left/right arrows rotate camera yaw; up/down arrows adjust pitch, with the existing pitch limits.
- Direct-control mouse aim and building rotation are unchanged.
- The grid preset uses numpad 8/2/4/6 for camera movement, freeing arrows for rotation and letters
  for command-panel slots. Middle-drag is available on keyboards without a numpad.
- The optional `camera_orbit` keybind remains available. Right-drag camera rotation and unit
  directional movement use selection context, so the same mouse gesture does not trigger both.
  Existing unrelated custom bindings are retained.

## Implementation

`planUnitFormation` is a read-only deterministic planner shared by preview and command application.
Line places every unit in one centered row. Box fills centered rows as a near-square grid. V places
members in a forward point and mirrored rear ranks (an even unit count starts with a mirrored pair).
Spacing sets both lateral and rank distance using the largest selected ground-unit radius. Members
are assigned in stable front-to-back and left-to-right ranks, preventing unnecessary crossing. The
planner prepares a local obstacle list once, validates terrain clearance and non-overlap, and allows
two bounded local adjustment rings. Up to 256 units are supported per gesture. No navigation query
runs while dragging. Preview replans for meaningful cursor movement, terrain edits or periodically
when units move; full paths are calculated only at commit.

The authoritative group command captures unit IDs, the world-space center and facing, spacing, layout,
queue flag and movement intent. The simulation filters ownership and direct control again, plans all
slots before issuing any member's order, and stores the resulting exact destination and optional facing
in the existing per-unit tactical queue. Ordinary point movement still uses its standard arrival-spacing search;
formation moves do not subsequently scatter slots through that independent search. Dynamic congestion
can still trigger query-local route detours; permanent occupancy caches are unchanged.

Formation commands use variant 32 (wire version 18 carries spacing and layout separately). Save format stays 1; arrival facing is an explicitly
required nullable field in saved tactical requests and participates in authoritative checksums.
No save migrations or terrain generation revision changes are introduced.

## Assets and verification

Seven new transparent bitmap icons are used by Move, Attack, Hold, Stop and the three formations.
Runtime images are `assets/icons/source/order_*_v2.png` and `formation_*.png`; generated originals
and exact prompts are preserved under `assets/icons/source/generated/order-originals/`.
`tools/import_order_icons.ps1` reproducibly normalizes them to 256px runtime assets.

`unit_formations` covers deterministic assignments, spacing, reversal, obstacle adjustment, ownership,
encoding, save/load continuation, six-unit arrival, hull/turret facing and queued Hold. `formation_controls`
checks actual group selection, mode buttons, read-only drag preview, release, Shift queues and Escape,
and captures the rendered preview/icons and arrow-key camera rotation. Keybind tests cover the new
camera conflicts and both presets. Existing placement/rally/direct-control cases cover input precedence.
