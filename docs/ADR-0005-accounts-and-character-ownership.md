# ADR-0005: Player Accounts, Argon2id Auth & Character Ownership

- **Status:** Accepted (Milestone 4)
- **Date:** 2026-12-18
- **Owner:** Aethervale Architect

## Context

Milestones 1–3 allowed passwordless name-only login (`Login { name }`), where anyone could log into
any character name. Milestone 4 introduces real player accounts (email + password registration and
login) and an account-scoped character select & creation flow supporting up to **5 characters per
account**, while preserving our horizontal-scaling boundaries (ADR-0001), non-blocking 20 Hz tick
loop, and clean future PostgreSQL migration seam (ADR-0003).

## Decision

### 1. Protocol v0.3 (`protocol_version = 3`) & 4-State Session Machine
Replace the 3-state `Connected -> Handshaked -> InWorld` handshake with a 4-state machine:

```
Connected --(Hello v3)--> Handshaked --(AuthRegister / AuthLogin)--> Authenticated --(CharacterEnterWorld)--> InWorld
                              ^                                           |   ^                                  |
                              +--------------(AuthLogout)-----------------+   +---(ReturnToCharacterSelect)------+
```

- `Authenticated` is the Character Select & Creation lobby. An account may hold at most **one
  active `Authenticated` or `InWorld` session** at a time (`AuthReject("account_already_logged_in")`).
- `InWorld` gameplay messages (`MoveInput`, `TargetSelect`, `AbilityUse`, `ChatSend`, `Ping`) are
  unchanged from v0.2, except `LoginOk` and `Spawn` (for players) now include `character_id` and
  `appearance` (`primary_color`, `accent_color` in `0..=5`).

### 2. Password Hashing & Auth Security
- **Algorithm:** **Argon2id** (`argon2` crate, pure Rust) with a random 128-bit salt per account,
  stored in standard PHC string format (`$argon2id$...`).
- **CI-friendly test profile:** Defaults to full OWASP production parameters (`prod`), with an
  opt-in CLI/env flag (`--argon2-profile fast` / `AETHERVALE_ARGON2_PROFILE=fast`) for automated
  integration/E2E suites so multi-client auth tests stay fast in CI without weakening production.
- **Off the tick loop & async runtime:** Every Argon2id hash and verify runs inside
  `tokio::task::spawn_blocking` so CPU-bound hashing never stalls the Tokio runtime or the 20 Hz
  zone actor.
- **Validation rules:**
  - `email`: trimmed, `5..=254` chars, single `@` with non-empty local part and dotted domain, no
    whitespace or ASCII control chars; normalized to lowercase (`email_lower`) for uniqueness and
    lookup.
  - `password`: `8..=128` Unicode chars (never trimmed, never logged, never echoed back).
- **Non-enumeration:** `AuthLogin` returns `"invalid_credentials"` for both unknown email and wrong
  password.
- **Rate limiting:** Per-connection/IP rolling window of **10 auth attempts (`AuthRegister` +
  `AuthLogin`) per 60 seconds** (`AuthReject("rate_limited")`).
- **Client credential hygiene:** `client/` `user://login_prefs.cfg` may remember `host`, `port`,
  and `email` ONLY — **never** persist plaintext passwords to disk.
- **Transport security note:** Milestone 4 retains length-prefixed JSON over TCP for local/LAN
  development; adding TLS (`tokio-rustls` + Godot `StreamPeerTLS`) is a required hardening step
  before exposing the server to the public internet.

### 3. Persistence Seams (`AccountStore` + `CharacterStore`)
Extend `server/src/persistence/` with two object-safe async traits backed by `SqliteStore` in M4
(swappable to PostgreSQL in M5+):

- `AccountStore`: `register_account(email, password_hash)` and `find_account_by_email(email_lower)`.
- `CharacterStore`: `list_characters(account_id)`, `create_character(account_id, name, appearance)`,
  `delete_character(account_id, character_id)`, `load_owned_character(account_id, character_id)`,
  and `save(record)`.
- The **5 characters per account** limit (`MAX_CHARACTERS_PER_ACCOUNT = 5`) and global
  case-insensitive `name_lower` uniqueness are enforced atomically inside a SQLite transaction.

### 4. Non-Destructive Migration of Existing M2/M3 SQLite Data (`PRAGMA user_version`)
Existing Milestone 2/3 `aethervale.db` files have a `characters` table keyed by `name_lower` with
no `account_id` (`PRAGMA user_version == 0`). On startup, `SqliteStore::open` runs an idempotent
transaction when `user_version == 0`:

1. Enable `PRAGMA foreign_keys = ON`.
2. If a legacy `characters` table exists without an `account_id` column, rename it to
   `legacy_characters` (preserving all M2/M3 rows untouched with zero data loss, while preventing
   unowned legacy rows from blocking new account character names like `"Brent"`).
3. Create `accounts` and the new `characters` table (`id`, `account_id NOT NULL REFERENCES
   accounts(id) ON DELETE CASCADE`, `name_lower UNIQUE`, `name`, `zone_id`, `pos_x/y/z`, `yaw`,
   `hp`, `max_hp`, `level`, `xp`, `primary_color`, `accent_color`, `created_at`, `updated_at`) plus
   `idx_characters_account_id`.
4. Set `PRAGMA user_version = 1`.

## Consequences

- **Pros:** Real email/password accounts with industry-standard Argon2id hashing, clean `NOT NULL`
  foreign-key ownership, zero lost M2/M3 rows, no legacy name-collision friction, and zero tick-loop
  stalls.
- **Cons:** Bumping `protocol_version` from `2` to `3` requires `server/` and `qa/` to land in
  lockstep (same pattern as M2 PR #13) so the live `End-to-end server + QA suite` CI job stays green.
