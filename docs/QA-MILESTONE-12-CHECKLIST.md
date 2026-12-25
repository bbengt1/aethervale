# Milestone 12 QA Verification Checklist — NPC & Character Realism

Mapped 1:1 to [docs/MILESTONE-12.md](MILESTONE-12.md) Acceptance Criteria (#1–#15) and [docs/ADR-0013-npc-and-character-realism.md](ADR-0013-npc-and-character-realism.md). Protocol stays `protocol_version = 6` (with the approved additive v0.6.1 Option B extension: optional `equipment` on player `Spawn` + S -> C `EquipmentUpdate`) and SQLite stays `v4`.

## Acceptance Criteria Checks

- [x] **AC #1 — Skeletal Characters (All 8 Archetypes):**
  - With character packs fetched, all 8 `EAethervaleVisualArchetype` slots render real open-license skeletal meshes under `/Game/Characters/` (no Milestone 9/10 primitive rig parts or frozen reference poses visible):
    - Players: `SK_Warrior`, `SK_Mage`, `SK_Cleric` (sharing `/Game/Characters/SKEL_Humanoid`)
    - Friendly NPCs: `SK_QuestGiver` (Captain Aldric, `1_000_006`), `SK_Vendor` (Merchant Mara, `1_000_007`) (sharing `SKEL_Humanoid`)
    - Mobs & Dummy: `SK_TrainingDummy`, `SK_TimberWolf`, `SK_WildBoar`
  - Player `primary_color` / `accent_color` palette tinting is preserved on skeletal meshes via dynamic material instances.
  - Character LODs (LOD0–LOD3) and animation update-rate optimization / `OnlyTickPoseWhenRendered` are active for distant characters.
- [x] **AC #2 — Animation States (`UAethervaleAnimInstance` & AnimBPs):**
  - `ABP_Humanoid`, `ABP_TimberWolf`, and `ABP_WildBoar` drive smooth `Idle` / `Walk` (`2.5 m/s`) / `Run` (`7.0 m/s`) locomotion transitions based on actual speed.
  - `Attack`, `Cast`, and `Death` states play cleanly on existing rig/combat triggers (`TriggerCombatAnimation`, death state), and respawn returns cleanly to `Idle`.
- [x] **AC #3 — Equipment Visuals (Local Player, All 9 Items):**
  - `SKEL_Humanoid` exposes sockets `socket_hand_r` (`weapon`), `socket_head` (`head`), `socket_trinket` (`trinket`), and leader-pose `USkeletalMeshComponent` (`SetLeaderPoseComponent`) for `chest` (with matching procedural-rig fallback anchors).
  - Local `AAethervalePlayerCharacter` updates idempotently from every authoritative `InventorySync.equipment` (server-confirmed only; never client-predicted) across equip, unequip, swap, loot pickup, vendor buy/sell, quest reward, and fresh login.
  - All 9 ADR-0008 equipment items render the expected visual via `DT_EquipmentVisuals` / C++ mapping:
    - Weapons (`socket_hand_r`): `iron_broadsword`, `direwolf_fang_blade`, `apprentice_ash_staff`, `runed_frost_staff`, `sanctified_mace`, `sunsteel_warhammer`
    - Head (`socket_head`): `boarhide_helm`
    - Chest (leader-pose torso): `wolfhide_jerkin`
    - Trinket (`socket_trinket`): `aether_charm`
  - Unknown `item_id` values log a warning and are ignored safely with zero null dereferences.
- [x] **AC #4 — Equipment Visuals (Remote Players, `Spawn.equipment`, `EquipmentUpdate` & Bare-Hands Unequip):**
  - Player `Spawn` (`kind == "player"`) includes optional `equipment` (`weapon`, `head`, `chest`, `trinket`); NPC `Spawn` messages never include `equipment`.
  - Equipping, unequipping, or swapping gear broadcasts S -> C `EquipmentUpdate { entity_id, equipment, server_tick }` to all **other** players in the zone (never echoed to the owner, who receives `InventorySync`).
  - `AAethervaleRemoteCharacter` applies both initial `Spawn.equipment` and live `EquipmentUpdate` changes; missing `equipment` data falls back cleanly to class-default gear.
  - **Bare-hands unequip:** An empty `weapon` (`null`), `head`, `chest`, or `trinket` slot renders **nothing** in that slot on both local and remote characters (bare hands when `weapon: null`; class-default under-clothing remains).
- [x] **AC #5 — Behavior & Life Polish (Phase 12C):**
  - **Idle variations:** After `6–12 s` of continuous idle (seeded per entity for determinism), humanoids play subtle breathing, weight shift, look-around, or stretch/adjust-gear variations; Timber Wolf / Wild Boar play sniff, head-shake, ear-flick, or tail motion; Training Dummy keeps hit-shake only.
  - **Player emotes (`/wave`, `/cheer`, `/bow`, `/sit`, `/dance`):** Sent over normal `ChatSend` (`channel: "zone"`) with no new C -> S protocol message; trimmed case-insensitive matching plays the emote on `from_entity_id` for both sender and remote observers upon `ChatBroadcast` receipt and renders a WoW-style emote line in chat (rate-limited/rejected emotes do not play; unknown `/...` stays ordinary chat; `/sit` and `/dance` persist until movement or combat; emotes are suppressed while dead or in `Attack`/`Cast`).
  - **Friendly-NPC ambient loops:** Captain Aldric (guard idle/salute/look-around) and Merchant Mara (tending-wares/look-around) animate client-side without shifting from authoritative positions or obscuring `!` / `?` quest markers.
  - **Reactions:** Hit flinch on `damage` / `dot_tick`, cast windup/release on spell abilities, death collapse holding final pose, brief loot/kneel gesture on `LootPickup` / `E` loot, and friendly NPC smooth turn-to-face + greeting nod on `E` interact (returning to spawn yaw when the player moves beyond `5.0 m` or closes the dialog).
- [x] **AC #6 — Fallback & Partial-Pack Safety:**
  - Without character asset packs installed, every archetype renders and animates using the Milestone 9/10 procedural rig (including procedural gear visibility toggles for Phase 12B and joint-rotation approximations for Phase 12C emotes/reactions).
  - With a **partial pack** (e.g., skeletal mesh present but AnimBP or animations missing), the component atomically degrades to the Milestone 9/10 procedural rig rather than showing a frozen T-pose/reference pose.
  - Zero null dereferences, zero `ensure`/check failures, and zero missing-asset errors in logs in both fallback and asset-present modes.
- [x] **AC #7 — Headless UE 5.9 Automation Tests (Fallback & Asset-Present):**
  - New UE 5.9 Automation Tests pass on the self-hosted Linux runner **without** external asset packs (`--ci-skip` fallback mode) and, where runnable, **with** character packs fetched, covering:
    - Skeletal-vs-procedural rig selection and partial-pack atomic degradation
    - Equipment mapping (all 9 items, `null` empty-slot bare-hands behavior, unknown `item_id` safety)
    - Emote command parsing, case-insensitivity, unknown `/...` passthrough, and persistent emote cancellation
    - Reaction triggers (hit flinch, cast windup, death collapse, loot gesture, NPC turn-to-face)
- [x] **AC #8 — Protocol & Server Compatibility (`protocol_version = 6`, SQLite `v4`):**
  - `protocol_version = 6` and SQLite `user_version = 4` remain unchanged; `WorldSnapshot` is unchanged; no new C -> S message types are introduced.
  - `protocol/messages.md` documents the additive v0.6.1 `Spawn.equipment` field and S -> C `EquipmentUpdate` message.
  - Older `protocol_version = 6` clients safely ignore the additive `Spawn.equipment` field and `EquipmentUpdate` message without errors or disconnects.
  - All existing Rust server tests, Rust QA harness unit tests, and live E2E scenarios remain green, plus new Rust server unit/integration tests and QA E2E scenarios verifying:
    - Player `Spawn` carries current `equipment` (and NPC `Spawn` omits it)
    - `EquipmentUpdate` broadcasts to other zone players (not the owner) on `ItemEquip` and `ItemUnequip`
    - Unequipping weapon sends `weapon: null` (bare hands)
    - Older-client compatibility (ignoring additive fields/messages cleanly)
- [x] **AC #9 — Asset Pipeline (`scripts/fetch_assets.py`):**
  - New character/equipment packs (e.g., `characters-humanoid-anims`, `characters-creatures-equipment`) are declared in `client-ue/Content/asset_manifest.json` with `sha256`, `bytes`, `extract_to`, and allowed `license`.
  - `python3 scripts/fetch_assets.py --verify` exits `0` for intact installed packs and exits **non-zero** on any missing or tampered file.
  - `python3 scripts/fetch_assets.py --ci-skip` exits `0` with zero network access; path-traversal / Zip-Slip protections remain enforced.
- [x] **AC #10 — Repository Size Budget (`< 50 MB` Committed Binaries):**
  - Total committed binary assets remain strictly **`< 50 MB`**; large character/animation packs are fetched via `asset_manifest.json`, not committed to git.
- [x] **AC #11 — Third-Party License Audit (`THIRD_PARTY_LICENSES.md`):**
  - Every character, skeleton, animation, and equipment asset is licensed **CC0**, **MIT**, or **CC-BY 4.0** (zero Fab / Unreal Marketplace EULA-restricted assets).
  - `client-ue/Content/THIRD_PARTY_LICENSES.md` lists path, description, author/source URL, license, and pack `id`/version for every new asset.
- [x] **AC #12 — Full 5/5 CI Merge Gate:**
  - Every Milestone 12 PR passes all applicable CI checks (full 5/5 on client/full-stack PRs) before merge:
    1. `Rust server`
    2. `Rust QA harness`
    3. `UE Core C++ & Python`
    4. `End-to-end server + QA suite`
    5. `UE 5.9 Compile & Automation Tests` (self-hosted Linux runner in fallback mode)
- [x] **AC #13 — M-Series macOS Metal Performance Budgets:**
  - Zone 1 sustains ADR-0013 and ADR-0012 budgets on M-series macOS (Metal):

    | Metric | 1080p Target | 1440p Target |
    | --- | --- | --- |
    | Frame rate | `>= 60 FPS` | `>= 60 FPS` |
    | Humanoid LOD0 | `<= 15,000` tris | `<= 15,000` tris |
    | Creature LOD0 | `<= 8,000` tris | `<= 8,000` tris |
    | Equipment mesh | `<= 1,500` tris each | `<= 1,500` tris each |
    | Draw calls (Zone 1 view) | `<= 1,500` | `<= 1,500` |
    | Visible triangles | `<= 6 M` | `<= 8 M` |
    | GPU memory (textures + meshes) | `<= 2.0 GB` | `<= 2.5 GB` |
    | Game-thread frame time | `<= 8 ms` | `<= 8 ms` |

- [x] **AC #14 — Live M-Series macOS Playtest (Brent):**
  - Fresh `git pull origin main`, `python3 scripts/fetch_assets.py`, and `Build.sh` rebuild of `AethervaleEditor` on M-series macOS against the live Rust server.
  - Visual & functional verification of skeletal players/NPCs/mobs, locomotion and combat/death animations, equipping/unequipping gear (including bare hands when weapon unequipped) locally and on a remote player, all 5 emotes, friendly NPC ambient loops and `E` turn-to-face greeting, plus quests and combat.
- [x] **AC #15 — No Private Data or Secrets:**
  - Zero private LAN IPs, hostnames, SSH keys, credentials, or tokens in any committed file, manifest, script, or PR description.

## Automated Verification Commands

```bash
# 1. Asset-pack fetcher & safety checks
python3 scripts/fetch_assets.py --ci-skip
python3 scripts/fetch_assets.py --verify   # after fetching character packs locally

# 2. Repo binary budget check (< 50 MB committed under client-ue/Content)
du -sh client-ue/Content

# 3. Rust server unit & integration tests (including Spawn.equipment & EquipmentUpdate)
cargo clippy --manifest-path server/Cargo.toml --all-targets -- -D warnings
cargo test --manifest-path server/Cargo.toml

# 4. Rust QA harness + full live E2E suite (including M12 equipment sync & compat scenarios)
cargo clippy --manifest-path qa/Cargo.toml --all-targets -- -D warnings
cargo test --manifest-path qa/Cargo.toml
```

## Phase Sign-Off Gates

- [x] **Phase 12A Gate (Skeletal Meshes & AnimBPs):** All 8 archetypes load open-license skeletal meshes + `UAethervaleAnimInstance` / AnimBPs with LODs and palette tinting, atomic fallback + partial-pack degradation verified in headless UE 5.9 CI, `asset_manifest.json` + `THIRD_PARTY_LICENSES.md` updated, `< 50 MB` budget intact, 5/5 CI green.
- [x] **Phase 12B Gate (Server-Driven 3D Equipment Visuals):** `Spawn.equipment` + `EquipmentUpdate` merged with `protocol_version = 6` & SQLite `v4` unchanged, `protocol/messages.md` v0.6.1 addendum updated, all 9 items + bare-hands unequip + unknown-id safety + older-client compatibility verified in unit/automation/E2E tests, 5/5 CI green.
- [x] **Phase 12C Gate (Behavior & Life Polish):** Seeded idle variations, all 5 chat-synced emotes, Captain Aldric & Merchant Mara ambient loops, and combat/loot/NPC turn-to-face reactions verified in both skeletal and procedural fallback modes, 5/5 CI green.
- [x] **Final Milestone 12 Sign-Off:** License audit complete, ADR-0013 M-series macOS Metal budgets met, and Brent's live end-to-end playtest confirmed green.

- **Sign-Off Record:** Verified on `main` @ `a928a61` (PRs #75–#90) with 5/5 CI checks green and Brent's live M-series macOS playtest sign-off on 2026-12-25. (`/bow` excluded from demo scope and `/sit` deferred to future object/chair interaction per Brent's call, though UAL1 clip/overlay paths are wired.)
