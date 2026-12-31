//! Reusable accounts for the post-deploy smoke run.
//! Accounts cannot be deleted through the protocol, and deleting a character leaves a tombstone,
//! so this mode keeps three stable accounts and characters.

use crate::client::{AuthInfo, HeadlessClient, SessionInfo};
use crate::protocol::{CharacterAppearance, CharacterSummary, ClientMessage, ServerMessage};
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Duration;

static FIXED: AtomicBool = AtomicBool::new(false);

pub(super) const PING: &str = "QaSmoke_Ping";
pub(super) const A: &str = "QaSmoke_A";
pub(super) const B: &str = "QaSmoke_B";
const PASSWORD: &str = "QaPassword123!";

pub fn enable() {
    FIXED.store(true, Ordering::Relaxed);
}

pub(super) fn enabled() -> bool {
    FIXED.load(Ordering::Relaxed)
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
    let mut client = HeadlessClient::connect(addr).await?;
    client.handshake().await?;
    let email = email_for(name);
    let mut retries = 0;
    let auth = loop {
        client
            .send(&ClientMessage::AuthLogin {
                email: email.clone(),
                password: PASSWORD.to_string(),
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
                            password: PASSWORD.to_string(),
                        })
                        .await?;
                    let registered = client.recv(Duration::from_secs(10)).await?;
                    match registered {
                        Some(ServerMessage::AuthReject { reason }) if reason == "email_taken" => {
                            // A wrong password, or another run created the account concurrently.
                            // Log in once more; never create a different account.
                            break client.login_account(&email, PASSWORD).await?;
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
