# Milestone 4 QA Verification Checklist

Mapped 1:1 to `docs/MILESTONE-4.md` Acceptance Criteria (#1–#8) and `docs/ADR-0005-accounts-and-character-ownership.md` (`protocol_version = 3`).

## Automated Coverage (`qa/`)

| AC # | Milestone 4 Acceptance Criterion | Automated Verification |
| --- | --- | --- |
| 1 | Account registration & Argon2id persistence (`invalid_email`, `weak_password`, `email_taken`, lowercase canonicalization) | `auth_register_login_negative` (`--suite auth`) + `protocol::tests::client_v03_messages_roundtrip` |
| 2 | Account login, non-enumerating `invalid_credentials`, single active session (`account_already_logged_in`), `AuthLogout` | `auth_register_login_negative` (`--suite auth`) |
| 3 | Character CRUD, `appearance` palette (`0..=5`), global case-insensitive name uniqueness, 5-character cap (`max_characters_reached`), slot freeing on delete | `login_validation` (`--suite chat`) + `character_crud_and_five_cap` (`--suite characters`) |
| 4 | Cross-account IDOR isolation (`CharacterDelete` / `CharacterEnterWorld` on another account's `character_id` returns `not_found`) | `character_crud_and_five_cap` (`--suite characters`) |
| 5 | 4-state session machine enforcement (`Connected` -> `Handshaked` -> `Authenticated` -> `InWorld`), legacy `protocol_version = 1` & `2` rejected with `HelloReject { supported_version: 3 }` | `negative_protocol_and_framing` (`--suite negative`) + `auth_register_login_negative` (`--suite auth`) |
| 6 | In-world character switching (`ReturnToCharacterSelect`), `Despawn("returned_to_character_select")` to observers, `appearance` replication on `LoginOk` & `Spawn`, per-character position persistence | `character_switch_and_persistence` (`--suite character_switch`) |
| 7 | Backward compatibility of M1–M3 gameplay (movement, chat, combat, XP/leveling, SQLite reconnect persistence, Zone 1 terrain elevation parity, idle timeout) on v0.3 | All 11 upgraded M1–M3 scenarios in `--suite all` |
| 8 | All 4 CI checks green (`Rust server`, `Rust QA harness`, `Godot client`, `End-to-end server + QA suite`) | GitHub Actions `.github/workflows/ci.yml` |

## Manual / Client Smoke Checks (Godot 4.8 Client PR)

- [ ] **Login / Create Account screen:** Email + masked password input, clean error display for `invalid_email`, `weak_password`, `email_taken`, `invalid_credentials`, `account_already_logged_in`.
- [ ] **Character Select screen:** Displays up to 5 character slots (`N / 5`), live 3D Knight turntable updates `primary_color` / `accent_color` as slots are selected, **Create Character** disables at 5/5, **Delete** requires confirmation, **Log Out** returns to Login.
- [ ] **Character Creation screen:** Live 3D Knight preview updates immediately when clicking any of the 6 primary / 6 accent color swatches, name validation errors render clearly, and created character appears in Character Select.
- [ ] **In-world & Return to Character Select:** Local & remote players render with their chosen `appearance` colors, ESC menu **Return to Character Select** cleanly returns to the lobby without restarting the client, and switching to a second character updates the world seamlessly.
