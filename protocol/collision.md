# Prop Collision (ADR-0022, Milestone 19.1)

Data-only. No wire messages change and `protocol_version` stays 10. The server, the client and CI lint load the same JSON from the same commit. The reference implementation is `server/src/collision/mod.rs`.

## Constants

| Constant | Value |
| --- | --- |
| `PLAYER_COLLISION_RADIUS` | 0.4 m |
| `PLAYER_COLLISION_HEIGHT` | 1.8 m, feet at `position.y` |
| `NPC_COLLISION_RADIUS` | 0.4 m (NPCs use the same body) |
| `MAX_SUBSTEP` | 0.25 m |
| `MAX_SLIDE_ITERATIONS` | 3 |
| `CONTACT_EPS` | 0.0001 m |
| `PUSH_OUT_EPS` | 0.001 m |

## Data

`protocol/terrain/zone_1.json` and `zone_2.json` carry `colliders_version: 1` and a `colliders` array. Both keys are absent in a zone without collision. Loaders reject an unknown version, unknown fields, duplicate ids and invalid sizes. Note that Zone 1's colliders are in `zone_1.json`, not `zone_1_heightmap.json`.

```json
{"id": "z1_campfire_stool", "type": "circle", "x": 3.0, "z": -7.5, "r": 0.28,
 "y_min": -0.5, "y_max": 0.4, "world_object_id": 3000002, "source": "campfire_stool"}
{"id": "z1_station_alchemy", "type": "obb", "x": -7.5, "z": -7.0, "half_w": 0.775, "half_d": 0.41,
 "yaw_deg": 22.9183, "y_min": -0.5, "y_max": 0.805, "world_object_id": 3000008, "source": "station_alchemy"}
```

- Coordinates are wire meters, Y-up. Sizes are the prop's own footprint.
- `half_w` is along local X and `half_d` along local Z.
- `yaw_deg` uses the same convention as movement and world-object yaw. With `c = cos(yaw)`, `s = sin(yaw)`:
  local to world is `(lx*c + lz*s, -lx*s + lz*c)`; world to local is `(x*c - z*s, x*s + z*c)`.
- `world_object_id` and `source` (the template id) are optional.
- **Doors:** a collider linked to a world object of kind `door` is active only while that door is `"closed"`. Links to other kinds never switch. Only the gate leaf is linked; posts and fences always block.
- **A gate never closes on anyone.** If any player or living NPC overlaps a door's colliders (grown by 0.4 m, `gap < -PUSH_OUT_EPS`) when the door should close, the door stays `"open"` and closes on the first tick after the doorway is clear. Clients just follow the door state the server sends.
- Scenery (trees, boulders, tents, crates, campfires, signposts, portal pillars, ruin pillars) has `source` starting with `scenery:` and no `world_object_id`. Trees and boulders are baked from the client's biome scatter by `bake_biome_scatter.py`.

`protocol/terrain/generate_zone_colliders.py` writes the arrays from mesh footprints and world-object placements. CI runs it with `--check`.

## Geometry

- For each sub-step (at most 0.25 m), a collider blocks if `(y0 < y_max && y0 + 1.8 > y_min) || (y1 < y_max && y1 + 1.8 > y_min)`. `y0` is the starting feet height and `y1` is the destination ground height for that sub-step. The first sub-step starts at the height passed to `resolve`; each later sub-step starts at the terrain height where the previous one ended. The destination is the intended end of the sub-step before sliding. Initial push-out and static overlap checks use the starting height.
- Shapes grow by the radius `R`: a circle becomes `r + R`, a box becomes a rounded rectangle with corner radius `R`.
- `gap(p)` is the distance from `p` to the footprint minus `R`, with the outward normal. At a circle's exact center the normal is `(0, -1)`. Inside a box it is the nearest face; on ties (within 1e-9) the order is local `-Z`, `+Z`, `-X`, `+X`, so a player stands up in front of a seat.

## Resolution

`resolve(p, y, d)` returns the new `(x, z)`.

1. If `d` is zero, or no applicable collider is near the swept box, return `p + d`.
2. **Push out.** Up to 4 passes over nearby colliders in file order: if `gap < -PUSH_OUT_EPS`, move `p` along the normal by `-gap`.
3. **Substeps.** `n = ceil(|d| / 0.25 - 1e-6)` (at least 1, at most 4096). Each substep resolves `d / n` independently.
4. **Slide.** Per substep, up to 3 times:
   - Find the earliest hit. Ties go to the earlier collider in the file.
   - No hit: apply the remaining motion and finish the substep.
   - Hit: advance to the hit point, and if `gap < 0` there, move back onto the surface.
   - Scale the remaining motion by `1 - t` and remove its component into the normal.
   - Stop if the result points into the previous normal of this substep (a crease) or is shorter than 1e-9.
   - Motion left after the third hit is dropped.
5. If nothing was touched, return `p + d` exactly.

**Sweep.** If `gap <= CONTACT_EPS` at the start, it is a hit at `t = 0` only when `dot(d, normal) < -1e-9`. Otherwise intersect the ray with the grown circle, or with the four offset faces and four corner circles of the box. Only `t < 1` hits, so a move that ends exactly on a surface is unchanged.

## Movement step

For each fixed 50 ms input with nonzero `forward` or `strafe`: compute the usual displacement, resolve it with `y = start.y`, clamp to the zone bounds, then snap `y` to the terrain. Inputs with no movement never push out, so a seated player stays on the seat.

## Server behavior

- The server pushes a player out of colliders when they stand up from a seat, and when a saved position is loaded. A client that predicts the first move off a seat gets the same push-out from `resolve`.
- Patrol, chase and leash movement use the same `resolve`. A leashing NPC held back by a prop for 3 s is returned home.
- The server refuses to start if a patrol segment crosses a collider, a spawn, portal or NPC home is inside one, or colliders have drifted from the world objects.

## Golden cases

`protocol/terrain/collision_golden.json` has `constants` (the table above, plus `player_radius` and `player_height` aliases for lint tools), `tolerance` (0.001 m) and `cases`. Each case has:

- `zone` (use that zone's file and heightmap) or `colliders` (inline list, resolved on flat ground);
- optional `open_doors`: world object ids whose colliders are inactive;
- optional `close_request` `{door, occupants, expected_closed}`: the door starts open and is asked to close. It closes only if no occupant overlaps it. When it stays open, `open_doors` also lists it, so a runner that ignores `close_request` still resolves the same move;
- optional `client_predicted` `{open_doors, position}`: what a client one tick late on a gate close predicts. `expected` is the server's result and wins on reconciliation;
- `start` `[x, y, z]` and `move` `[dx, dz]`, passed to one `resolve` call;
- `dt` and `run`, informational: `|move| = speed * dt`;
- `expected` `[x, y, z]`. The planar distance must be within `tolerance`; `y` is unchanged.
