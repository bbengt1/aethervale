# ADR-0003: Character Persistence Boundary (`CharacterStore`)

- **Status:** Accepted (Milestone 2)
- **Date:** 2026-12-18
- **Owner:** Aethervale Architect

## Context

Milestone 2 introduces character progression (level, XP, HP) and persistent world position so
players keep their progress across disconnects and server restarts on Brent's Ubuntu server.
Consistent with [ADR-0001](ADR-0001-horizontal-scaling.md), Milestone 2 must remain **zero external
database infrastructure** (no standalone Postgres container required yet) while preserving a clean
seam to migrate to PostgreSQL when Aethervale scales to multiple Zone nodes in Milestone 3+.

## Decision

Introduce a pluggable async `CharacterStore` trait under `server/src/persistence/`:

```rust
pub struct CharacterRecord {
    pub name: String,        // Canonical display name
    pub zone_id: u32,
    pub pos_x: f32,
    pub pos_y: f32,
    pub pos_z: f32,
    pub yaw: f32,
    pub hp: u32,
    pub max_hp: u32,
    pub level: u32,
    pub xp: u32,
}

pub trait CharacterStore: Send + Sync {
    fn load_or_create<'a>(&'a self, name: String) -> BoxFuture<'a, Result<CharacterRecord, PersistenceError>>;
    fn save<'a>(&'a self, record: CharacterRecord) -> BoxFuture<'a, Result<(), PersistenceError>>;
}
```

### Milestone 2 Implementation: Embedded SQLite
- Backed by SQLite (`rusqlite` with `bundled` feature so Ubuntu/Docker/CI builds require zero
  system `libsqlite3-dev` packages), configured via `--db-path` / `AETHERVALE_DB_PATH`
  (default `./data/aethervale.db`, or `:memory:` for automated tests).
- Primary key: `name_lower TEXT PRIMARY KEY` (matching case-insensitive display name rules).
- WAL journal mode enabled for crash safety and fast concurrent reads/writes.
- All SQLite calls run off the Tokio async worker threads (via `spawn_blocking` or a dedicated
  writer channel) so disk I/O **never** stalls the 20 Hz zone tick loop.

### Save Policy
Characters are persisted on:
1. **Disconnect / idle timeout** (`ZoneCommand::Leave`)
2. **Level-up** (immediate durability for progression milestones)
3. **Periodic autosave** every **30 seconds** for dirty characters
4. **Graceful server shutdown** (`SIGTERM` / `SIGINT`)

### Scaling Path (Milestone 3+)
- Implement `PostgresCharacterStore` against the identical `CharacterStore` trait when adding
  multiple Zone nodes or account authentication. Neither `gateway/` nor `zone/` changes.

## Consequences

- **Positive:** Survives server restarts out of the box on Brent's Ubuntu VM with a single file
  (`/var/lib/aethervale/aethervale.db` or mounted Docker volume), zero DB ops overhead, and zero
  impact on the 20 Hz tick cadence.
- **Trade-off:** Single-node SQLite cannot be shared directly across multiple Zone hosts — which
  is why the `CharacterStore` trait boundary is enforced from day one.
