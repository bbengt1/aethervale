# Milestone 4 — Player Accounts, Login & Character Creation

## Goal

Replace Milestone 1–3's passwordless name-only login with real **player accounts (email + password)**
and a WoW-style **Character Select & Character Creation** flow supporting **up to 5 characters per
account**, with armor palette customization, clean return-to-character-select switching, Argon2id
password hashing, and non-destructive SQLite migration of existing M2/M3 databases.

Wire details are locked in [protocol/messages.md](../protocol/messages.md) (`v0.3`,
`protocol_version = 3`) and auth/persistence boundaries in
[docs/ADR-0005-accounts-and-character-ownership.md](ADR-0005-accounts-and-character-ownership.md).

## Scope

**In scope**
- **Protocol v0.3 (`protocol_version = 3`):**
  - 4-state session machine: `Connected -> Handshaked -> Authenticated -> InWorld`.
  - Auth messages: `AuthRegister`, `AuthLogin`, `AuthOk`, `AuthReject`, `AuthLogout`, `AuthLoggedOut`.
  - Character lobby messages: `CharacterList`, `CharacterListOk`, `CharacterCreate`, `CharacterCreated`,
    `CharacterDelete`, `CharacterDeleted`, `CharacterEnterWorld`, `CharacterActionReject`,
    `ReturnToCharacterSelect`, `ReturnedToCharacterSelect`.
  - Extended `LoginOk` and player `Spawn` with `character_id` and `appearance` (`primary_color`,
    `accent_color` in `0..=5`).
- **Server Auth & Character Ownership (`server/`):**
  - Pure-Rust Argon2id hashing (`argon2` crate) inside `tokio::task::spawn_blocking`.
  - Email + password validation, non-enumerating login errors (`invalid_credentials`), per-connection
    auth rate limiting (10 attempts / 60 s), single active session per account.
  - SQLite `PRAGMA user_version = 1` migration (`accounts` + `characters` with `account_id NOT NULL`
    foreign key, archiving pre-M4 `characters` to `legacy_characters`).
  - Atomic enforcement of **max 5 characters per account** and global case-insensitive character
    name uniqueness.
- **Godot 4.8 Client UI (`client/`):**
  - **Account Login / Create Account screen:** Host, port, email, password (masked), mode toggle
    between **Log In** and **Create Account** (with confirm-password field), remembering host/port/email
    in `user://login_prefs.cfg` (never saving passwords).
  - **Character Select screen:** Lists the account's characters (`N / 5`), showing name, level,
    zone, and live 3D Knight preview with chosen armor colors; **Enter World**, **Create New
    Character** (disabled at 5/5), **Delete** (with confirmation), and **Log Out**.
  - **Character Creation screen:** Character name input, **Primary Color** and **Accent Color**
    pickers (6 stylized Knight palettes) with live 3D preview, validation feedback, and back/create
    controls.
  - **In-World HUD:** **Characters** button (sends `ReturnToCharacterSelect`) alongside **Disconnect**,
    plus rendering each player's `appearance` colors on local and remote Knights.
- **QA & Automated E2E (`qa/`):**
  - Upgrade `qa/` to `protocol_version = 3` and add live E2E scenarios for registration, login,
    bad credentials, duplicate email, creating up to 5 characters + rejecting the 6th
    (`max_characters_reached`), deleting a character to free a slot, entering world, switching
    characters via `ReturnToCharacterSelect`, and verifying character persistence across reconnect.

**Out of scope (Milestone 5+)**
- TLS/mTLS transport encryption, email verification / password reset emails, OAuth/SSO, character
  classes/races/stat differences, inventory/quests, or PostgreSQL migration.

## Acceptance Criteria

Milestone 4 is done when all of the following are true:

1. Server boots on `protocol_version = 3` and rejects `protocol_version = 2` clients with
   `HelloReject { supported_version: 3 }`.
2. New players can register with email + password (`>= 8` chars); passwords are stored only as
   Argon2id PHC hashes (never plaintext, never logged), and duplicate emails or weak passwords are
   rejected with exact `AuthReject` reasons.
3. Returning players log in with email + password; wrong password or unknown email returns generic
   `invalid_credentials`; duplicate simultaneous login to the same account returns
   `account_already_logged_in`.
4. After login, players land on the Character Select screen, can create up to **5 characters** with
   unique names and chosen armor colors, are blocked on a 6th (`max_characters_reached`), can delete
   a character, and can enter Zone 1 with any owned character.
5. Players can return from Zone 1 to Character Select (`ReturnToCharacterSelect`) without losing
   saved position/XP/level and enter with another character; other players see each Knight's chosen
   `appearance` colors.
6. Existing M2/M3 SQLite databases migrate cleanly on startup without errors or data loss (old
   `characters` archived to `legacy_characters`).
7. `user://login_prefs.cfg` remembers host, port, and email only (never password).
8. All 4 GitHub CI jobs (`Rust server`, `Rust QA harness`, `Godot client`, and live
   `End-to-end server + QA suite` covering M1–M4 scenarios) pass green on `main`.

## Work Breakdown by Role

### Architect
- [x] Lock `protocol/messages.md` v0.3 (`protocol_version = 3`), `docs/ADR-0005-accounts-and-character-ownership.md`, and `docs/MILESTONE-4.md`.
- [ ] Review Server, Client, and QA PRs for auth security, Argon2id off-tick execution, SQLite migration safety, and UX clarity.

### Server Dev
- Bump `server/src/protocol/` to v0.3 (`protocol_version = 3`, auth & character lobby messages, `appearance`).
- Add Argon2id password hashing (`argon2` crate via `spawn_blocking`), `AccountStore` + updated `CharacterStore`, and `PRAGMA user_version = 1` SQLite migration in `server/src/persistence/`.
- Update `server/src/gateway/` and `server/src/session/` for the 4-state machine, single-session-per-account tracking, auth rate limiting, and `ReturnToCharacterSelect`.
- Unit + integration tests for Argon2id, email/password validation, 5-character cap, legacy DB migration, and character switching.

### Client Dev
- Bump `client/scripts/net/protocol.gd` and `network_client.gd` to `protocol_version = 3`.
- Build Account Login / Create Account UI, Character Select screen (with 3D Knight preview + delete confirmation), and Character Creation screen (name + 6-palette primary/accent color pickers).
- Apply `appearance` colors to local & remote Knight models, add `Characters` button in HUD (`ReturnToCharacterSelect`), keep `login_prefs.cfg` password-free, and expand `client/tests/test_protocol.gd`.

### QA
- Coordinate lockstep `protocol_version = 3` bump in `qa/` with Server Dev's PR so `End-to-end server + QA suite` stays green.
- Add live M4 E2E scenarios (`auth_register_login_negative`, `character_crud_and_five_cap`, `character_switch_and_persistence`) and `docs/QA-MILESTONE-4-CHECKLIST.md`.
