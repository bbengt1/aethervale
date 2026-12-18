//! Password hashing and verification using Argon2id (ADR-0005).
//!
//! All CPU-intensive hashing and verification executes inside
//! `tokio::task::spawn_blocking` so it never blocks the Tokio runtime or the
//! 20 Hz zone simulation loop.

use crate::config::Argon2Profile;
use argon2::password_hash::rand_core::OsRng;
use argon2::password_hash::{PasswordHash, PasswordHasher, PasswordVerifier, SaltString};
use argon2::{Algorithm, Argon2, Params, Version};

/// Errors produced by Argon2id password operations (never contains plaintext).
#[derive(Debug)]
pub enum AuthCryptoError {
    HashFailed(String),
    Join(String),
}

impl std::fmt::Display for AuthCryptoError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::HashFailed(msg) => write!(f, "password hashing error: {msg}"),
            Self::Join(msg) => write!(f, "password task join error: {msg}"),
        }
    }
}

impl std::error::Error for AuthCryptoError {}

/// Builds an Argon2id hasher configured for the requested profile.
fn build_argon2(profile: Argon2Profile) -> Argon2<'static> {
    let params = match profile {
        // OWASP recommended production baseline: 19 MiB memory, 2 iterations, 1 lane.
        Argon2Profile::Prod => Params::new(19_456, 2, 1, None).expect("valid prod Argon2id params"),
        // Opt-in fast profile for automated CI/E2E runs (still real Argon2id PHC format).
        Argon2Profile::Fast => Params::new(1_024, 1, 1, None).expect("valid fast Argon2id params"),
    };
    Argon2::new(Algorithm::Argon2id, Version::V0x13, params)
}

/// Hashes `password` into an Argon2id PHC string (`$argon2id$...`) on a blocking thread.
pub async fn hash_password(
    password: String,
    profile: Argon2Profile,
) -> Result<String, AuthCryptoError> {
    tokio::task::spawn_blocking(move || {
        let salt = SaltString::generate(&mut OsRng);
        let argon2 = build_argon2(profile);
        argon2
            .hash_password(password.as_bytes(), &salt)
            .map(|h| h.to_string())
            .map_err(|e| AuthCryptoError::HashFailed(e.to_string()))
    })
    .await
    .map_err(|e| AuthCryptoError::Join(e.to_string()))?
}

/// Verifies `password` against an Argon2id PHC string on a blocking thread.
pub async fn verify_password(password: String, phc_hash: String) -> Result<bool, AuthCryptoError> {
    tokio::task::spawn_blocking(move || {
        let parsed = match PasswordHash::new(&phc_hash) {
            Ok(h) => h,
            Err(_) => return Ok(false),
        };
        Ok(Argon2::default()
            .verify_password(password.as_bytes(), &parsed)
            .is_ok())
    })
    .await
    .map_err(|e| AuthCryptoError::Join(e.to_string()))?
}

#[cfg(test)]
mod tests {
    use super::*;

    #[tokio::test]
    async fn argon2id_hash_and_verify_roundtrip() {
        let hash = hash_password("correct-horse-battery".to_string(), Argon2Profile::Fast)
            .await
            .unwrap();
        assert!(hash.starts_with("$argon2id$"));
        assert!(
            verify_password("correct-horse-battery".to_string(), hash.clone())
                .await
                .unwrap()
        );
        assert!(!verify_password("wrong-password".to_string(), hash)
            .await
            .unwrap());
    }
}
