//! Reusable accounts for the post-deploy smoke run.
//! Accounts cannot be deleted through the protocol, and deleting a character leaves a tombstone,
//! so this mode keeps three stable accounts and characters.

use crate::client::{AuthInfo, HeadlessClient, SessionInfo};
use crate::protocol::{CharacterAppearance, CharacterSummary, ClientMessage, ServerMessage};
use std::sync::OnceLock;
use std::time::Duration;

static FIXED_PASSWORD: OnceLock<String> = OnceLock::new();
const PASSWORD_ENV: &str = "AETHERVALE_SMOKE_PASSWORD";

pub(super) const PING: &str = "QaSmoke_Ping";
pub(super) const A: &str = "QaSmoke_A";
pub(super) const B: &str = "QaSmoke_B";
fn smoke_password() -> Result<String, String> {
    match std::env::var(PASSWORD_ENV) {
        Ok(password) if !password.is_empty() => Ok(password),
        Ok(_) | Err(std::env::VarError::NotPresent) => Err(format!(
            "--smoke-fixed-accounts requires {PASSWORD_ENV} to be set to a non-empty password"
        )),
        Err(std::env::VarError::NotUnicode(_)) => {
            Err(format!("{PASSWORD_ENV} must contain valid Unicode"))
        }
    }
}

pub fn enable() -> Result<(), String> {
    let password = smoke_password()?;
    FIXED_PASSWORD
        .set(password)
        .map_err(|_| "fixed smoke accounts already enabled".to_string())
}

pub(super) fn enabled() -> bool {
    FIXED_PASSWORD.get().is_some()
}

// Used only by the two smoke scenarios.
pub(super) fn scenario_name(fixed: &'static str, prefix: &str, suffix: u64) -> String {
    if enabled() {
        fixed.to_string()
    } else {
        format!("{prefix}{suffix}")
    }
}

fn email_for(name: &str) -> String {
    format!("{}@qa.aethervale.test", name.to_ascii_lowercase())
}

fn auth_info(msg: Option<ServerMessage>, action: &str) -> Result<AuthInfo, String> {
    match msg {
        Some(ServerMessage::AuthOk {
            account_id,
            email,
            max_characters,
            characters,
        }) => Ok(AuthInfo {
            account_id,
            email,
            max_characters,
            characters,
        }),
        None => Err(format!("server closed connection during {action}")),
        Some(other) => Err(format!("expected AuthOk for {action}, got {other:?}")),
    }
}

#[derive(Debug, PartialEq, Eq)]
enum AuthDecision {
    Retry,
    Register,
    Fail,
}

fn login_decision(reason: &str) -> AuthDecision {
    match reason {
        // The server deliberately returns the same reason for an unknown email and a wrong password.
        // AuthRegister distinguishes the two: it succeeds only if the account is missing.
        "invalid_credentials" => AuthDecision::Register,
        "account_already_logged_in" => AuthDecision::Retry,
        _ => AuthDecision::Fail,
    }
}

fn existing_character(characters: &[CharacterSummary], name: &str) -> Option<u64> {
    characters
        .iter()
        .find(|c| c.name.eq_ignore_ascii_case(name))
        .map(|c| c.character_id)
}

pub(super) async fn connect_and_login(
    addr: &str,
    name: &str,
) -> Result<(HeadlessClient, SessionInfo), String> {
    if !enabled() {
        return HeadlessClient::connect_and_login(addr, name).await;
    }
    let password = FIXED_PASSWORD
        .get()
        .map(String::as_str)
        .ok_or_else(|| format!("{PASSWORD_ENV} is required for fixed smoke accounts"))?;
    let mut client = HeadlessClient::connect(addr).await?;
    client.handshake().await?;
    let email = email_for(name);
    let mut retries = 0;
    let auth = loop {
        client
            .send(&ClientMessage::AuthLogin {
                email: email.clone(),
                password: password.to_string(),
            })
            .await?;
        let msg = client.recv(Duration::from_secs(10)).await?;
        match msg {
            Some(ServerMessage::AuthReject { reason }) => match login_decision(&reason) {
                AuthDecision::Retry if retries < 10 => {
                    retries += 1;
                    tokio::time::sleep(Duration::from_millis(300)).await;
                }
                AuthDecision::Register => {
                    client
                        .send(&ClientMessage::AuthRegister {
                            email: email.clone(),
                            password: password.to_string(),
                        })
                        .await?;
                    let registered = client.recv(Duration::from_secs(10)).await?;
                    match registered {
                        Some(ServerMessage::AuthReject { reason }) if reason == "email_taken" => {
                            // A wrong password, or another run created the account concurrently.
                            // Log in once more; never create a different account.
                            break client.login_account(&email, password).await?;
                        }
                        other => {
                            break auth_info(other, "fixed smoke account registration")?;
                        }
                    }
                }
                _ => {
                    return Err(format!(
                        "fixed smoke account '{email}' login rejected: {reason}"
                    ));
                }
            },
            other => {
                break auth_info(other, "fixed smoke account login")?;
            }
        }
    };

    let character_id = match existing_character(&auth.characters, name) {
        Some(id) => id,
        None => {
            client
                .create_character(name, "warrior", CharacterAppearance::default())
                .await?
                .character_id
        }
    };
    let info = client.enter_world(character_id).await?;
    Ok((client, info))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn with_password_env<T>(value: Option<&str>, f: impl FnOnce() -> T) -> T {
        static LOCK: std::sync::Mutex<()> = std::sync::Mutex::new(());
        let _guard = LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let previous = std::env::var_os(PASSWORD_ENV);
        match value {
            Some(v) => std::env::set_var(PASSWORD_ENV, v),
            None => std::env::remove_var(PASSWORD_ENV),
        }
        let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(f));
        match previous {
            Some(v) => std::env::set_var(PASSWORD_ENV, v),
            None => std::env::remove_var(PASSWORD_ENV),
        }
        match result {
            Ok(v) => v,
            Err(e) => std::panic::resume_unwind(e),
        }
    }

    #[test]
    fn missing_smoke_password_is_rejected() {
        let error = with_password_env(None, smoke_password).unwrap_err();
        assert!(error.contains("AETHERVALE_SMOKE_PASSWORD"));
        assert!(error.contains("--smoke-fixed-accounts"));
    }

    #[test]
    fn empty_smoke_password_is_rejected() {
        let error = with_password_env(Some(""), smoke_password).unwrap_err();
        assert!(error.contains("AETHERVALE_SMOKE_PASSWORD"));
        assert!(error.contains("non-empty"));
    }

    #[test]
    fn smoke_password_is_read_without_trimming() {
        let password = with_password_env(Some(" local-test-value "), smoke_password).unwrap();
        assert!(password == " local-test-value ");
    }

    fn character(id: u64, name: &str) -> CharacterSummary {
        CharacterSummary {
            character_id: id,
            name: name.to_string(),
            class_id: "warrior".to_string(),
            level: 1,
            zone_id: 1,
            appearance: CharacterAppearance::default(),
        }
    }

    #[test]
    fn fixed_smoke_names_are_valid_and_distinct() {
        let names = [PING, A, B];
        for (i, name) in names.iter().enumerate() {
            assert!((3..=20).contains(&name.len()));
            assert!(name
                .chars()
                .all(|c| c.is_ascii_alphanumeric() || c == '_' || c == '-'));
            for other in &names[i + 1..] {
                assert!(!name.eq_ignore_ascii_case(other));
            }
        }
    }

    #[test]
    fn only_recoverable_login_rejections_register_or_retry() {
        assert_eq!(
            login_decision("invalid_credentials"),
            AuthDecision::Register
        );
        assert_eq!(
            login_decision("account_already_logged_in"),
            AuthDecision::Retry
        );
        assert_eq!(login_decision("rate_limited"), AuthDecision::Fail);
        assert_eq!(login_decision("unexpected"), AuthDecision::Fail);
    }

    #[test]
    fn reuses_matching_character_and_recreates_when_missing() {
        assert_eq!(existing_character(&[], PING), None);
        let chars = [character(1, "QaSmoke_Other"), character(2, "qasmoke_ping")];
        assert_eq!(existing_character(&chars, PING), Some(2));
        assert_eq!(existing_character(&chars, A), None);
    }
}
