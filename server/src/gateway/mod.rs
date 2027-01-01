//! Stateless Gateway / Edge layer (ADR-0001 & ADR-0005).
//!
//! Owns the TCP listener, `TCP_NODELAY`, per-connection framing & JSON codec,
//! v0.3 4-state session machine (`Connected -> Handshaked -> Authenticated -> InWorld`),
//! handshake and idle timeouts, `Ping`/`Pong`, Argon2id account auth with
//! per-IP rate limiting, character CRUD & ownership checks, and per-session
//! chat rate limiting.

use crate::auth;
use crate::config::ServerConfig;
use crate::persistence::{AccountCreateError, AccountStore, CharacterCreateError, CharacterStore};
use crate::protocol::{
    client_vendor_request_id, decode_client_payload, encode_frame, extract_client_zone_epoch,
    is_client_gameplay_command, normalize_and_validate_email, validate_chat, validate_chat_text,
    validate_client_version, validate_display_name, validate_frame_length, validate_move_input,
    validate_password, vendor_request_id_from_payload, AuthRejectReason, CharacterAction,
    CharacterActionRejectReason, CharacterClass, ClientMessage, DespawnReason, ErrorCode,
    FrameError, HelloRejectReason, MoveInputData, ServerMessage, AUTH_RATE_LIMIT_WINDOW_SECS,
    CHAT_RATE_LIMIT_MAX, CHAT_RATE_LIMIT_WINDOW_SECS, MAX_CHARACTERS_PER_ACCOUNT, PROTOCOL_VERSION,
    TICK_RATE_HZ,
};
use crate::session::{
    AccountClaim, SessionConnection, SessionId, SessionStore, WorldSessionRecord,
};
use crate::zone::{ZoneCommand, ZoneHandle};
use std::collections::{HashMap, VecDeque};
use std::net::{IpAddr, SocketAddr};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::tcp::OwnedReadHalf;
use tokio::net::{TcpListener, TcpStream};
use tokio::sync::{mpsc, watch};
use tracing::{debug, info, warn};

/// Maximum time the gateway waits on `CharacterEnterWorld` for a departing
/// session's final save barrier to clear before rejecting (`#208`, `ADR-0023 §3.3`).
const SAVE_BARRIER_WAIT_TIMEOUT: Duration = Duration::from_secs(3);

/// Poll interval while waiting for a character's save barrier to clear.
const SAVE_BARRIER_RETRY_INTERVAL: Duration = Duration::from_millis(50);

/// Suggested client retry delay (ms) returned with `CharacterActionReject(character_saving)`.
const SAVE_BARRIER_RETRY_AFTER_MS: u32 = 1_000;

/// Waits up to `timeout` (polling every `retry_interval`) for `character_id`'s
/// save barrier to clear before loading the character from SQLite.
async fn wait_for_save_barrier(
    zone: &ZoneHandle,
    character_id: i64,
    timeout: Duration,
    retry_interval: Duration,
) -> Result<Duration, (&'static str, Duration)> {
    let started = Instant::now();
    loop {
        match zone.ensure_save_barrier_cleared(character_id).await {
            Ok(()) => return Ok(started.elapsed()),
            Err(reason) => {
                let elapsed = started.elapsed();
                if elapsed >= timeout {
                    return Err((reason, elapsed));
                }
                let remaining = timeout.saturating_sub(elapsed);
                tokio::time::sleep(retry_interval.min(remaining)).await;
            }
        }
    }
}

/// Claims an account, superseding an existing session only if its socket is
/// closed or it is already draining. The previous connection registers any
/// final-save barrier before releasing its account slot.
async fn claim_account<S: SessionStore>(
    sessions: &S,
    session_id: SessionId,
    account_id: i64,
) -> Result<(), AuthRejectReason> {
    loop {
        match sessions.claim_account(session_id, account_id).await {
            AccountClaim::Claimed => return Ok(()),
            AccountClaim::Rejected => return Err(AuthRejectReason::AccountAlreadyLoggedIn),
            AccountClaim::Stale(mut stale) => {
                debug!(
                    session_id,
                    account_id, "superseding disconnected or draining session"
                );
                stale.connection.supersede();
                let _ = stale.released.changed().await;
            }
        }
    }
}

/// Per-connection v0.3 session state machine.
enum ConnectionState {
    Connected,
    Handshaked,
    Authenticated {
        account_id: i64,
        email: String,
    },
    InWorld {
        account_id: i64,
        email: String,
        world: WorldSessionRecord,
    },
}

/// Rolling-window chat rate limiter (5 messages / 5 seconds).
struct ChatRateLimiter {
    window: Duration,
    max_messages: usize,
    timestamps: VecDeque<Instant>,
}

impl ChatRateLimiter {
    fn new() -> Self {
        Self {
            window: Duration::from_secs(CHAT_RATE_LIMIT_WINDOW_SECS),
            max_messages: CHAT_RATE_LIMIT_MAX,
            timestamps: VecDeque::with_capacity(CHAT_RATE_LIMIT_MAX),
        }
    }

    fn check_and_record(&mut self, now: Instant) -> bool {
        while let Some(&front) = self.timestamps.front() {
            if now.duration_since(front) >= self.window {
                self.timestamps.pop_front();
            } else {
                break;
            }
        }
        if self.timestamps.len() >= self.max_messages {
            return false;
        }
        self.timestamps.push_back(now);
        true
    }
}

/// Rolling-window per-IP rate limiter for `AuthRegister` and `AuthLogin`.
struct AuthRateLimiter {
    window: Duration,
    max_attempts: usize,
    entries: Mutex<HashMap<IpAddr, VecDeque<Instant>>>,
}

impl AuthRateLimiter {
    fn new(max_attempts: usize) -> Self {
        Self {
            window: Duration::from_secs(AUTH_RATE_LIMIT_WINDOW_SECS),
            max_attempts,
            entries: Mutex::new(HashMap::new()),
        }
    }

    fn check_and_record(&self, ip: IpAddr, now: Instant) -> bool {
        if self.max_attempts == 0 {
            return true;
        }
        let mut map = self.entries.lock().expect("auth rate limiter poisoned");
        let queue = map.entry(ip).or_default();
        while let Some(&front) = queue.front() {
            if now.duration_since(front) >= self.window {
                queue.pop_front();
            } else {
                break;
            }
        }
        if queue.len() >= self.max_attempts {
            return false;
        }
        queue.push_back(now);
        true
    }
}

/// Reads a single `[u32 BE length][payload]` frame without allocating on invalid lengths.
async fn read_raw_frame(reader: &mut OwnedReadHalf) -> Result<Option<Vec<u8>>, FrameError> {
    let mut header = [0u8; 4];
    match reader.read_exact(&mut header).await {
        Ok(_) => {}
        Err(e) if e.kind() == std::io::ErrorKind::UnexpectedEof => return Ok(None),
        Err(e) => {
            debug!("socket read error while reading header: {e}");
            return Ok(None);
        }
    }
    let len = u32::from_be_bytes(header);
    let payload_len = validate_frame_length(len)?;
    let mut buf = vec![0u8; payload_len];
    match reader.read_exact(&mut buf).await {
        Ok(_) => Ok(Some(buf)),
        Err(e) => {
            debug!("socket read error while reading payload: {e}");
            Ok(None)
        }
    }
}

/// Writes outbound `ServerMessage`s until the channel closes, then shuts down the socket.
/// Voice chunks from `voice` are written only when no other message is pending.
async fn run_writer<W: tokio::io::AsyncWrite + Unpin>(
    mut writer: W,
    mut rx: mpsc::Receiver<ServerMessage>,
    voice: Option<Arc<crate::ai_npc::voice::VoiceLane>>,
) {
    let mut voice_due = false;
    loop {
        let msg = if voice_due {
            match rx.try_recv() {
                Ok(m) => m,
                Err(mpsc::error::TryRecvError::Disconnected) => break,
                Err(mpsc::error::TryRecvError::Empty) => {
                    voice_due = false;
                    match voice.as_ref().and_then(|v| v.take_for_tick()) {
                        Some(m) => m,
                        None => continue,
                    }
                }
            }
        } else if let Some(v) = &voice {
            tokio::select! {
                biased;
                m = rx.recv() => match m {
                    Some(m) => m,
                    None => break,
                },
                _ = v.woken() => {
                    voice_due = true;
                    continue;
                }
            }
        } else {
            match rx.recv().await {
                Some(m) => m,
                None => break,
            }
        };
        match encode_frame(&msg) {
            Ok(frame) => {
                if writer.write_all(&frame).await.is_err() {
                    break;
                }
            }
            Err(e) => {
                warn!("failed to encode outbound ServerMessage: {e}");
            }
        }
    }
    if let Some(v) = voice {
        v.clear("left");
    }
    let _ = writer.shutdown().await;
}

/// Runs the Gateway TCP accept loop until `shutdown` fires.
pub async fn run_gateway<S: SessionStore + 'static>(
    listener: TcpListener,
    config: Arc<ServerConfig>,
    accounts: Arc<dyn AccountStore>,
    characters: Arc<dyn CharacterStore>,
    sessions: Arc<S>,
    zone: ZoneHandle,
    mut shutdown: watch::Receiver<bool>,
) {
    let local_addr = listener.local_addr().ok();
    info!(?local_addr, "gateway listening for TCP connections");
    let auth_limiter = Arc::new(AuthRateLimiter::new(config.auth_rate_limit));

    loop {
        tokio::select! {
            biased;

            _ = shutdown.changed() => {
                if *shutdown.borrow() {
                    info!("gateway stopping accept loop");
                    break;
                }
            }

            accept_res = listener.accept() => {
                match accept_res {
                    Ok((stream, peer_addr)) => {
                        let cfg = Arc::clone(&config);
                        let acc = Arc::clone(&accounts);
                        let ch = Arc::clone(&characters);
                        let sess = Arc::clone(&sessions);
                        let z = zone.clone();
                        let rl = Arc::clone(&auth_limiter);
                        let sd = shutdown.clone();
                        tokio::spawn(async move {
                            handle_connection(stream, peer_addr, cfg, acc, ch, sess, z, rl, sd).await;
                        });
                    }
                    Err(e) => {
                        warn!("TCP accept error: {e}");
                    }
                }
            }
        }
    }
}

#[allow(clippy::too_many_arguments)]
async fn handle_connection<S: SessionStore>(
    stream: TcpStream,
    peer_addr: SocketAddr,
    config: Arc<ServerConfig>,
    accounts: Arc<dyn AccountStore>,
    characters: Arc<dyn CharacterStore>,
    sessions: Arc<S>,
    zone: ZoneHandle,
    auth_limiter: Arc<AuthRateLimiter>,
    mut shutdown: watch::Receiver<bool>,
) {
    if let Err(e) = stream.set_nodelay(true) {
        warn!(%peer_addr, "failed to set TCP_NODELAY: {e}");
    }

    let session_id = sessions.next_session_id();
    info!(session_id, %peer_addr, "client connected");

    let connection = Arc::new(SessionConnection::from_stream(&stream));
    sessions
        .attach_connection(session_id, Arc::clone(&connection))
        .await;

    let (mut reader, writer) = stream.into_split();
    let (outbound_tx, outbound_rx) = mpsc::channel::<ServerMessage>(128);
    // Dropping the guard unregisters the lane when this connection ends.
    let voice = zone.voice_lane(&outbound_tx);
    let lane = voice.as_ref().map(|g| Arc::clone(&g.lane));
    let writer_handle = tokio::spawn(run_writer(writer, outbound_rx, lane));

    let mut state = ConnectionState::Connected;
    let mut chat_limiter = ChatRateLimiter::new();
    let mut last_valid_frame = Instant::now();
    let mut despawn_reason = DespawnReason::Disconnected;

    loop {
        if connection.is_superseded() {
            break;
        }
        let timeout_dur = match state {
            ConnectionState::Connected => config
                .handshake_timeout()
                .saturating_sub(last_valid_frame.elapsed()),
            ConnectionState::Handshaked
            | ConnectionState::Authenticated { .. }
            | ConnectionState::InWorld { .. } => config
                .idle_timeout()
                .saturating_sub(last_valid_frame.elapsed()),
        };

        let read_result = tokio::select! {
            biased;

            _ = shutdown.changed() => {
                if *shutdown.borrow() {
                    break;
                }
                continue;
            }

            _ = connection.wait_superseded() => {
                break;
            }

            res = tokio::time::timeout(timeout_dur, read_raw_frame(&mut reader)) => res,
        };

        let payload = match read_result {
            Err(_) => {
                match state {
                    ConnectionState::Connected => {
                        debug!(session_id, %peer_addr, "handshake timeout; closing");
                    }
                    ConnectionState::Handshaked
                    | ConnectionState::Authenticated { .. }
                    | ConnectionState::InWorld { .. } => {
                        debug!(session_id, %peer_addr, "idle timeout; closing");
                        despawn_reason = DespawnReason::Timeout;
                    }
                }
                break;
            }
            Ok(Ok(None)) => {
                break;
            }
            Ok(Ok(Some(bytes))) => bytes,
            Ok(Err(FrameError::InvalidLength(len))) => {
                warn!(session_id, %peer_addr, len, "invalid frame length; closing");
                break;
            }
            Ok(Err(e)) => {
                warn!(session_id, %peer_addr, "frame read error: {e}");
                break;
            }
        };

        let client_zone_epoch = extract_client_zone_epoch(&payload);
        let client_zone_epoch_invalid =
            client_zone_epoch.is_none() && crate::protocol::client_has_zone_epoch(&payload);
        let msg = match decode_client_payload(&payload) {
            Ok(m) => {
                last_valid_frame = Instant::now();
                m
            }
            Err(FrameError::MalformedJson(err)) => {
                warn!(session_id, %peer_addr, %err, "malformed UTF-8/JSON frame; closing");
                let _ = outbound_tx
                    .send(ServerMessage::error(
                        ErrorCode::BadMessage,
                        "malformed JSON or invalid UTF-8",
                    ))
                    .await;
                break;
            }
            Err(FrameError::InvalidMessage(err)) => match state {
                ConnectionState::Connected => {
                    let _ = outbound_tx
                        .send(ServerMessage::error(
                            ErrorCode::NotLoggedIn,
                            "must send Hello first",
                        ))
                        .await;
                    break;
                }
                ConnectionState::Handshaked
                | ConnectionState::Authenticated { .. }
                | ConnectionState::InWorld { .. } => {
                    last_valid_frame = Instant::now();
                    debug!(session_id, %peer_addr, %err, "invalid message payload");
                    let _ = outbound_tx
                        .send(
                            ServerMessage::error(
                                ErrorCode::BadMessage,
                                format!("invalid message: {err}"),
                            )
                            .with_request_id(vendor_request_id_from_payload(&payload)),
                        )
                        .await;
                    continue;
                }
            },
            Err(FrameError::InvalidLength(_)) => break,
        };

        // Ping is valid in any post-handshake state.
        if let ClientMessage::Ping {
            nonce,
            client_time_ms,
        } = &msg
        {
            if !matches!(state, ConnectionState::Connected) {
                let _ = outbound_tx
                    .send(ServerMessage::Pong {
                        nonce: *nonce,
                        client_time_ms: *client_time_ms,
                        server_tick: zone.current_tick(),
                    })
                    .await;
                continue;
            }
        }

        match &state {
            ConnectionState::Connected => match msg {
                ClientMessage::Hello {
                    protocol_version,
                    client_version,
                } => {
                    if protocol_version != PROTOCOL_VERSION {
                        let _ = outbound_tx
                            .send(ServerMessage::HelloReject {
                                reason: HelloRejectReason::UnsupportedProtocolVersion,
                                supported_version: PROTOCOL_VERSION,
                            })
                            .await;
                        break;
                    }
                    if !validate_client_version(&client_version) {
                        let _ = outbound_tx
                            .send(ServerMessage::error(
                                ErrorCode::BadMessage,
                                "invalid client_version",
                            ))
                            .await;
                        break;
                    }
                    let _ = outbound_tx
                        .send(ServerMessage::HelloAck {
                            protocol_version: PROTOCOL_VERSION,
                            server_tick_rate: TICK_RATE_HZ,
                        })
                        .await;
                    state = ConnectionState::Handshaked;
                }
                _ => {
                    let _ = outbound_tx
                        .send(ServerMessage::error(
                            ErrorCode::NotLoggedIn,
                            "must send Hello before any other message",
                        ))
                        .await;
                    break;
                }
            },

            ConnectionState::Handshaked => match msg {
                ClientMessage::AuthRegister { email, password } => {
                    if !auth_limiter.check_and_record(peer_addr.ip(), Instant::now()) {
                        let _ = outbound_tx
                            .send(ServerMessage::AuthReject {
                                reason: AuthRejectReason::RateLimited,
                            })
                            .await;
                        continue;
                    }

                    let Some((trimmed_email, email_lower)) = normalize_and_validate_email(&email)
                    else {
                        let _ = outbound_tx
                            .send(ServerMessage::AuthReject {
                                reason: AuthRejectReason::InvalidEmail,
                            })
                            .await;
                        continue;
                    };

                    if !validate_password(&password) {
                        let _ = outbound_tx
                            .send(ServerMessage::AuthReject {
                                reason: AuthRejectReason::WeakPassword,
                            })
                            .await;
                        continue;
                    }

                    let password_hash =
                        match auth::hash_password(password, config.argon2_profile).await {
                            Ok(hash) => hash,
                            Err(err) => {
                                warn!(session_id, %err, "failed to hash password");
                                let _ = outbound_tx
                                    .send(ServerMessage::error(
                                        ErrorCode::BadMessage,
                                        "internal authentication error",
                                    ))
                                    .await;
                                continue;
                            }
                        };

                    let account = match accounts
                        .register_account(trimmed_email, email_lower, password_hash)
                        .await
                    {
                        Ok(acc) => acc,
                        Err(AccountCreateError::EmailTaken) => {
                            let _ = outbound_tx
                                .send(ServerMessage::AuthReject {
                                    reason: AuthRejectReason::EmailTaken,
                                })
                                .await;
                            continue;
                        }
                        Err(AccountCreateError::Persistence(err)) => {
                            warn!(session_id, %err, "failed to register account");
                            let _ = outbound_tx
                                .send(ServerMessage::error(
                                    ErrorCode::BadMessage,
                                    "failed to create account",
                                ))
                                .await;
                            continue;
                        }
                    };

                    if let Err(reason) =
                        claim_account(sessions.as_ref(), session_id, account.id).await
                    {
                        let _ = outbound_tx.send(ServerMessage::AuthReject { reason }).await;
                        continue;
                    }

                    info!(session_id, account_id = account.id, "account registered");
                    let _ = outbound_tx
                        .send(ServerMessage::AuthOk {
                            account_id: account.id,
                            email: account.email.clone(),
                            characters: Vec::new(),
                            max_characters: MAX_CHARACTERS_PER_ACCOUNT,
                        })
                        .await;
                    state = ConnectionState::Authenticated {
                        account_id: account.id,
                        email: account.email,
                    };
                }

                ClientMessage::AuthLogin { email, password } => {
                    if !auth_limiter.check_and_record(peer_addr.ip(), Instant::now()) {
                        let _ = outbound_tx
                            .send(ServerMessage::AuthReject {
                                reason: AuthRejectReason::RateLimited,
                            })
                            .await;
                        continue;
                    }

                    let email_lower = email.trim().to_ascii_lowercase();
                    let account = match accounts.find_account_by_email(email_lower).await {
                        Ok(Some(acc)) => acc,
                        Ok(None) => {
                            let _ = outbound_tx
                                .send(ServerMessage::AuthReject {
                                    reason: AuthRejectReason::InvalidCredentials,
                                })
                                .await;
                            continue;
                        }
                        Err(err) => {
                            warn!(session_id, %err, "account lookup failed");
                            let _ = outbound_tx
                                .send(ServerMessage::error(
                                    ErrorCode::BadMessage,
                                    "internal authentication error",
                                ))
                                .await;
                            continue;
                        }
                    };

                    let valid = match auth::verify_password(password, account.password_hash.clone())
                        .await
                    {
                        Ok(v) => v,
                        Err(err) => {
                            warn!(session_id, %err, "password verify task failed");
                            false
                        }
                    };

                    if !valid {
                        let _ = outbound_tx
                            .send(ServerMessage::AuthReject {
                                reason: AuthRejectReason::InvalidCredentials,
                            })
                            .await;
                        continue;
                    }

                    if let Err(reason) =
                        claim_account(sessions.as_ref(), session_id, account.id).await
                    {
                        let _ = outbound_tx.send(ServerMessage::AuthReject { reason }).await;
                        continue;
                    }

                    let roster = match characters.list_characters(account.id).await {
                        Ok(list) => list,
                        Err(err) => {
                            warn!(session_id, account_id = account.id, %err, "failed to list characters");
                            sessions.remove_session(session_id).await;
                            let _ = outbound_tx
                                .send(ServerMessage::error(
                                    ErrorCode::BadMessage,
                                    "failed to load character list",
                                ))
                                .await;
                            continue;
                        }
                    };

                    info!(
                        session_id,
                        account_id = account.id,
                        character_count = roster.len(),
                        "account authenticated"
                    );
                    let _ = outbound_tx
                        .send(ServerMessage::AuthOk {
                            account_id: account.id,
                            email: account.email.clone(),
                            characters: roster,
                            max_characters: MAX_CHARACTERS_PER_ACCOUNT,
                        })
                        .await;
                    state = ConnectionState::Authenticated {
                        account_id: account.id,
                        email: account.email,
                    };
                }

                ClientMessage::Hello { .. } => {
                    let _ = outbound_tx
                        .send(ServerMessage::error(
                            ErrorCode::BadMessage,
                            "duplicate Hello",
                        ))
                        .await;
                }

                _ => {
                    let _ = outbound_tx
                        .send(ServerMessage::error(
                            ErrorCode::NotLoggedIn,
                            "must authenticate with AuthRegister or AuthLogin first",
                        ))
                        .await;
                }
            },

            ConnectionState::Authenticated { account_id, email } => {
                let account_id = *account_id;
                let email_owned = email.clone();
                match msg {
                    ClientMessage::CharacterList => {
                        match characters.list_characters(account_id).await {
                            Ok(roster) => {
                                let _ = outbound_tx
                                    .send(ServerMessage::CharacterListOk {
                                        characters: roster,
                                        max_characters: MAX_CHARACTERS_PER_ACCOUNT,
                                    })
                                    .await;
                            }
                            Err(err) => {
                                warn!(session_id, account_id, %err, "failed to list characters");
                                let _ = outbound_tx
                                    .send(ServerMessage::error(
                                        ErrorCode::BadMessage,
                                        "failed to load character list",
                                    ))
                                    .await;
                            }
                        }
                    }

                    ClientMessage::CharacterCreate {
                        name,
                        class_id,
                        appearance,
                    } => {
                        let trimmed = name.trim();
                        if !validate_display_name(trimmed) {
                            let _ = outbound_tx
                                .send(ServerMessage::CharacterActionReject {
                                    action: CharacterAction::Create,
                                    reason: CharacterActionRejectReason::NameInvalid,
                                    retry_after_ms: None,
                                })
                                .await;
                            continue;
                        }
                        let Some(parsed_class) = CharacterClass::parse(&class_id) else {
                            let _ = outbound_tx
                                .send(ServerMessage::CharacterActionReject {
                                    action: CharacterAction::Create,
                                    reason: CharacterActionRejectReason::InvalidClass,
                                    retry_after_ms: None,
                                })
                                .await;
                            continue;
                        };
                        if !appearance.is_valid() {
                            let _ = outbound_tx
                                .send(ServerMessage::CharacterActionReject {
                                    action: CharacterAction::Create,
                                    reason: CharacterActionRejectReason::InvalidAppearance,
                                    retry_after_ms: None,
                                })
                                .await;
                            continue;
                        }

                        match characters
                            .create_character(
                                account_id,
                                trimmed.to_string(),
                                parsed_class,
                                appearance,
                            )
                            .await
                        {
                            Ok(summary) => {
                                info!(
                                    session_id,
                                    account_id,
                                    character_id = summary.character_id,
                                    name = %summary.name,
                                    "character created"
                                );
                                let _ = outbound_tx
                                    .send(ServerMessage::CharacterCreated { character: summary })
                                    .await;
                            }
                            Err(CharacterCreateError::MaxCharactersReached) => {
                                let _ = outbound_tx
                                    .send(ServerMessage::CharacterActionReject {
                                        action: CharacterAction::Create,
                                        reason: CharacterActionRejectReason::MaxCharactersReached,
                                        retry_after_ms: None,
                                    })
                                    .await;
                            }
                            Err(CharacterCreateError::NameTaken) => {
                                let _ = outbound_tx
                                    .send(ServerMessage::CharacterActionReject {
                                        action: CharacterAction::Create,
                                        reason: CharacterActionRejectReason::NameTaken,
                                        retry_after_ms: None,
                                    })
                                    .await;
                            }
                            Err(CharacterCreateError::Persistence(err)) => {
                                warn!(session_id, account_id, %err, "failed to create character");
                                let _ = outbound_tx
                                    .send(ServerMessage::error(
                                        ErrorCode::BadMessage,
                                        "failed to create character",
                                    ))
                                    .await;
                            }
                        }
                    }

                    ClientMessage::CharacterDelete { character_id } => {
                        let barrier = tokio::select! {
                            biased;
                            _ = connection.wait_superseded() => break,
                            result = wait_for_save_barrier(
                                &zone,
                                character_id,
                                SAVE_BARRIER_WAIT_TIMEOUT,
                                SAVE_BARRIER_RETRY_INTERVAL,
                            ) => result,
                        };
                        if let Err((reason, waited)) = barrier {
                            warn!(
                                session_id,
                                account_id,
                                character_id,
                                reason,
                                waited_ms = waited.as_millis() as u64,
                                "CharacterDelete timed out waiting for final save barrier"
                            );
                            let _ = outbound_tx
                                .send(ServerMessage::CharacterActionReject {
                                    action: CharacterAction::Delete,
                                    reason: CharacterActionRejectReason::CharacterSaving,
                                    retry_after_ms: Some(SAVE_BARRIER_RETRY_AFTER_MS),
                                })
                                .await;
                            continue;
                        }
                        match zone.delete_character(account_id, character_id).await {
                            Ok(crate::persistence::CharacterDeleteResult::Deleted) => {
                                info!(session_id, account_id, character_id, "character deleted");
                                let _ = outbound_tx
                                    .send(ServerMessage::CharacterDeleted { character_id })
                                    .await;
                            }
                            Ok(crate::persistence::CharacterDeleteResult::NotFound) => {
                                let _ = outbound_tx
                                    .send(ServerMessage::CharacterActionReject {
                                        action: CharacterAction::Delete,
                                        reason: CharacterActionRejectReason::NotFound,
                                        retry_after_ms: None,
                                    })
                                    .await;
                            }
                            Ok(crate::persistence::CharacterDeleteResult::HasEconomyAssets) => {
                                let _ = outbound_tx
                                    .send(ServerMessage::CharacterActionReject {
                                        action: CharacterAction::Delete,
                                        reason: CharacterActionRejectReason::CharacterHasEconomy,
                                        retry_after_ms: None,
                                    })
                                    .await;
                            }
                            Err(err) => {
                                warn!(session_id, account_id, character_id, %err, "failed to delete character");
                                let _ = outbound_tx
                                    .send(ServerMessage::error(
                                        ErrorCode::PersistenceFailed,
                                        "failed to delete character",
                                    ))
                                    .await;
                            }
                        }
                    }

                    ClientMessage::CharacterEnterWorld { character_id } => {
                        let barrier = tokio::select! {
                            biased;
                            _ = connection.wait_superseded() => break,
                            result = wait_for_save_barrier(
                                &zone,
                                character_id,
                                SAVE_BARRIER_WAIT_TIMEOUT,
                                SAVE_BARRIER_RETRY_INTERVAL,
                            ) => result,
                        };
                        match barrier {
                            Ok(waited) => {
                                if !waited.is_zero() {
                                    debug!(
                                        session_id,
                                        account_id,
                                        character_id,
                                        waited_ms = waited.as_millis() as u64,
                                        "save barrier cleared before CharacterEnterWorld"
                                    );
                                }
                            }
                            Err((reason, waited)) => {
                                warn!(
                                    session_id,
                                    account_id,
                                    character_id,
                                    reason,
                                    waited_ms = waited.as_millis() as u64,
                                    "CharacterEnterWorld timed out waiting for final save barrier"
                                );
                                let _ = outbound_tx
                                    .send(ServerMessage::CharacterActionReject {
                                        action: CharacterAction::EnterWorld,
                                        reason: CharacterActionRejectReason::CharacterSaving,
                                        retry_after_ms: Some(SAVE_BARRIER_RETRY_AFTER_MS),
                                    })
                                    .await;
                                continue;
                            }
                        }

                        let char_record = match characters
                            .load_owned_character(account_id, character_id)
                            .await
                        {
                            Ok(Some(rec)) => rec,
                            Ok(None) => {
                                let _ = outbound_tx
                                    .send(ServerMessage::CharacterActionReject {
                                        action: CharacterAction::EnterWorld,
                                        reason: CharacterActionRejectReason::NotFound,
                                        retry_after_ms: None,
                                    })
                                    .await;
                                continue;
                            }
                            Err(err) => {
                                tracing::error!(session_id, account_id, character_id, %err, "failed to load character");
                                let _ = outbound_tx
                                    .send(ServerMessage::CharacterActionReject {
                                        action: CharacterAction::EnterWorld,
                                        reason: CharacterActionRejectReason::CharacterLoadFailed,
                                        retry_after_ms: None,
                                    })
                                    .await;
                                continue;
                            }
                        };

                        let world = match sessions
                            .enter_world(
                                session_id,
                                account_id,
                                char_record.id,
                                char_record.zone_id,
                                char_record.name.clone(),
                                char_record.class_id,
                                char_record.appearance,
                            )
                            .await
                        {
                            Ok(w) => w,
                            Err(reason) => {
                                let _ = outbound_tx
                                    .send(ServerMessage::CharacterActionReject {
                                        action: CharacterAction::EnterWorld,
                                        reason,
                                        retry_after_ms: None,
                                    })
                                    .await;
                                continue;
                            }
                        };

                        let is_new = char_record.pos_x == 0.0
                            && char_record.pos_z == 0.0
                            && char_record.level == 1
                            && char_record.xp == 0;

                        zone.register_connection(world.entity_id, Arc::clone(&connection))
                            .await;
                        if let Err(err) = zone
                            .join(
                                world.entity_id,
                                world.name.clone(),
                                char_record,
                                is_new,
                                outbound_tx.clone(),
                            )
                            .await
                        {
                            // Release only the world slot; keep the authenticated
                            // account session at character select.
                            sessions.leave_world(session_id).await;
                            tracing::error!(
                                session_id,
                                account_id,
                                character_id,
                                entity_id = world.entity_id,
                                zone_id = world.zone_id,
                                error = err,
                                "CharacterEnterWorld failed to join zone"
                            );
                            if outbound_tx
                                .send(ServerMessage::CharacterActionReject {
                                    action: CharacterAction::EnterWorld,
                                    reason: CharacterActionRejectReason::ZoneJoinFailed,
                                    retry_after_ms: None,
                                })
                                .await
                                .is_err()
                            {
                                break;
                            }
                            continue;
                        }

                        info!(
                            session_id,
                            account_id,
                            character_id = world.character_id,
                            entity_id = world.entity_id,
                            name = %world.name,
                            zone_id = world.zone_id,
                            is_new,
                            "character entered world"
                        );
                        state = ConnectionState::InWorld {
                            account_id,
                            email: email_owned,
                            world,
                        };
                    }

                    ClientMessage::AuthLogout => {
                        sessions.logout_account(session_id).await;
                        info!(session_id, account_id, "account logged out");
                        let _ = outbound_tx.send(ServerMessage::AuthLoggedOut).await;
                        state = ConnectionState::Handshaked;
                    }

                    ClientMessage::MoveInput { .. }
                    | ClientMessage::TargetSelect { .. }
                    | ClientMessage::AbilityUse { .. }
                    | ClientMessage::LootPickup { .. }
                    | ClientMessage::ItemEquip { .. }
                    | ClientMessage::ItemUnequip { .. }
                    | ClientMessage::ItemUse { .. }
                    | ClientMessage::ItemDrop { .. }
                    | ClientMessage::QuestAccept { .. }
                    | ClientMessage::QuestAbandon { .. }
                    | ClientMessage::QuestTurnIn { .. }
                    | ClientMessage::VendorCatalogRequest { .. }
                    | ClientMessage::VendorBuy { .. }
                    | ClientMessage::VendorSell { .. }
                    | ClientMessage::TradeRequest { .. }
                    | ClientMessage::TradeRespond { .. }
                    | ClientMessage::TradeSetOffer { .. }
                    | ClientMessage::TradeConfirm { .. }
                    | ClientMessage::TradeCancel { .. }
                    | ClientMessage::MailList { .. }
                    | ClientMessage::MailRead { .. }
                    | ClientMessage::MailSend { .. }
                    | ClientMessage::MailClaim { .. }
                    | ClientMessage::MailReturn { .. }
                    | ClientMessage::MailDelete { .. }
                    | ClientMessage::MailBlock { .. }
                    | ClientMessage::MailUnblock { .. }
                    | ClientMessage::PortalUse { .. }
                    | ClientMessage::ZoneTransferReady { .. }
                    | ClientMessage::WorldObjectInteract { .. }
                    | ClientMessage::EmoteSit
                    | ClientMessage::PartyInvite { .. }
                    | ClientMessage::PartyInviteResponse { .. }
                    | ClientMessage::PartyLeave
                    | ClientMessage::PartyKick { .. }
                    | ClientMessage::WhisperSend { .. }
                    | ClientMessage::FriendAdd { .. }
                    | ClientMessage::FriendRemove { .. }
                    | ClientMessage::FriendListRequest
                    | ClientMessage::GuildCreate { .. }
                    | ClientMessage::GuildInvite { .. }
                    | ClientMessage::GuildInviteResponse { .. }
                    | ClientMessage::GuildLeave
                    | ClientMessage::GuildKick { .. }
                    | ClientMessage::GuildPromote { .. }
                    | ClientMessage::GuildSetMotd { .. }
                    | ClientMessage::GuildDisband
                    | ClientMessage::CraftRequest { .. }
                    | ClientMessage::ChatSend { .. }
                    | ClientMessage::ReturnToCharacterSelect => {
                        let _ = outbound_tx
                            .send(ServerMessage::error(
                                ErrorCode::NotLoggedIn,
                                "must enter world with CharacterEnterWorld first",
                            ))
                            .await;
                    }

                    _ => {
                        let _ = outbound_tx
                            .send(ServerMessage::error(
                                ErrorCode::BadMessage,
                                "message not valid in Authenticated state",
                            ))
                            .await;
                    }
                }
            }

            ConnectionState::InWorld {
                account_id,
                email,
                world,
            } => {
                let account_id = *account_id;
                let email_owned = email.clone();
                let entity_id = world.entity_id;
                let scoped_zone;
                let zone = if is_client_gameplay_command(&msg) {
                    if client_zone_epoch_invalid {
                        let _ = outbound_tx
                            .send(
                                ServerMessage::error(
                                    ErrorCode::BadMessage,
                                    "zone_epoch must be a non-negative 64-bit integer",
                                )
                                .with_request_id(client_vendor_request_id(&msg)),
                            )
                            .await;
                        continue;
                    }
                    if let Some(ep) = client_zone_epoch {
                        scoped_zone = zone
                            .with_client_epoch(entity_id, ep)
                            .with_inventory_request_id(crate::protocol::inventory_request_id(&msg));
                        &scoped_zone
                    } else {
                        if !matches!(msg, ClientMessage::MoveInput { .. }) {
                            let _ = outbound_tx
                                .send(
                                    ServerMessage::error(
                                        ErrorCode::BadMessage,
                                        "gameplay command requires zone_epoch",
                                    )
                                    .with_request_id(client_vendor_request_id(&msg)),
                                )
                                .await;
                        }
                        continue;
                    }
                } else {
                    &zone
                };
                // The check above rejects every gameplay command that lacks an epoch.
                let ep = client_zone_epoch.unwrap_or_default();
                match msg {
                    ClientMessage::MoveInput {
                        seq,
                        forward,
                        strafe,
                        turn,
                        yaw,
                        run,
                    } => {
                        let raw = MoveInputData {
                            seq,
                            forward,
                            strafe,
                            turn,
                            yaw,
                            run,
                        };
                        match validate_move_input(raw) {
                            Ok(valid) => {
                                zone.send_move_input(entity_id, valid).await;
                            }
                            Err(reason) => {
                                let _ = outbound_tx
                                    .send(ServerMessage::error(ErrorCode::BadMessage, reason))
                                    .await;
                            }
                        }
                    }
                    ClientMessage::TargetSelect { target_id } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::TargetSelect {
                                entity_id,
                                target_id,
                            },
                        )
                        .await;
                    }
                    ClientMessage::AbilityUse {
                        ability_id,
                        target_id,
                    } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::AbilityUse {
                                entity_id,
                                ability_id,
                                target_id,
                            },
                        )
                        .await;
                    }
                    ClientMessage::LootPickup { loot_id, .. } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::LootPickup { entity_id, loot_id },
                        )
                        .await;
                    }
                    ClientMessage::ItemEquip { bag_slot, .. } => {
                        zone.send_item_equip(entity_id, bag_slot).await;
                    }
                    ClientMessage::ItemUnequip { equip_slot, .. } => {
                        zone.send_item_unequip(entity_id, equip_slot).await;
                    }
                    ClientMessage::ItemUse { bag_slot, .. } => {
                        zone.send_item_use(entity_id, bag_slot).await;
                    }
                    ClientMessage::ItemDrop { bag_slot, .. } => {
                        zone.send_item_drop(entity_id, bag_slot).await;
                    }
                    ClientMessage::QuestAccept {
                        npc_entity_id,
                        quest_id,
                    } => {
                        zone.send_quest_accept(entity_id, npc_entity_id, quest_id)
                            .await;
                    }
                    ClientMessage::QuestAbandon { quest_id } => {
                        zone.send_quest_abandon(entity_id, quest_id).await;
                    }
                    ClientMessage::QuestTurnIn {
                        npc_entity_id,
                        quest_id,
                        ..
                    } => {
                        zone.send_quest_turn_in(entity_id, npc_entity_id, quest_id)
                            .await;
                    }
                    ClientMessage::VendorCatalogRequest { npc_entity_id } => {
                        zone.send_vendor_catalog_request(entity_id, npc_entity_id)
                            .await;
                    }
                    ClientMessage::VendorBuy {
                        npc_entity_id,
                        item_id,
                        quantity,
                        request_id,
                    } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::VendorBuy {
                                entity_id,
                                npc_entity_id,
                                item_id,
                                quantity,
                                request_id,
                            },
                        )
                        .await;
                    }
                    ClientMessage::VendorSell {
                        npc_entity_id,
                        bag_slot,
                        quantity,
                        request_id,
                    } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::VendorSell {
                                entity_id,
                                npc_entity_id,
                                bag_slot,
                                quantity,
                                request_id,
                            },
                        )
                        .await;
                    }
                    ClientMessage::TradeRequest { target_entity_id } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::TradeRequest {
                                entity_id,
                                target_entity_id,
                            },
                        )
                        .await;
                    }
                    ClientMessage::TradeRespond { trade_id, accept } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::TradeRespond {
                                entity_id,
                                trade_id,
                                accept,
                            },
                        )
                        .await;
                    }
                    ClientMessage::TradeSetOffer {
                        trade_id,
                        items,
                        gold,
                    } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::TradeSetOffer {
                                entity_id,
                                trade_id,
                                items,
                                gold,
                            },
                        )
                        .await;
                    }
                    ClientMessage::TradeConfirm {
                        trade_id,
                        revision,
                        request_id,
                    } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::TradeConfirm {
                                entity_id,
                                trade_id,
                                revision,
                                request_id,
                            },
                        )
                        .await;
                    }
                    ClientMessage::TradeCancel { trade_id } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::TradeCancel {
                                entity_id,
                                trade_id,
                            },
                        )
                        .await;
                    }
                    ClientMessage::MailList { page } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::MailList { entity_id, page },
                        )
                        .await;
                    }
                    ClientMessage::MailRead { mail_id } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::MailRead { entity_id, mail_id },
                        )
                        .await;
                    }
                    ClientMessage::MailSend {
                        recipient_name,
                        subject,
                        body,
                        items,
                        gold,
                        request_id,
                    } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::MailSend {
                                entity_id,
                                recipient_name,
                                subject,
                                body,
                                items,
                                gold,
                                request_id,
                            },
                        )
                        .await;
                    }
                    ClientMessage::MailClaim {
                        mail_id,
                        request_id,
                    } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::MailClaim {
                                entity_id,
                                mail_id,
                                request_id,
                            },
                        )
                        .await;
                    }
                    ClientMessage::MailReturn {
                        mail_id,
                        request_id,
                    } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::MailReturn {
                                entity_id,
                                mail_id,
                                request_id,
                            },
                        )
                        .await;
                    }
                    ClientMessage::MailDelete {
                        mail_id,
                        request_id,
                    } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::MailDelete {
                                entity_id,
                                mail_id,
                                request_id,
                            },
                        )
                        .await;
                    }
                    ClientMessage::MailBlock {
                        character_name,
                        request_id,
                    } => {
                        zone.send_mail_block(entity_id, character_name, true, request_id)
                            .await;
                    }
                    ClientMessage::MailUnblock {
                        character_name,
                        request_id,
                    } => {
                        zone.send_mail_block(entity_id, character_name, false, request_id)
                            .await;
                    }
                    ClientMessage::PortalUse { portal_id } => {
                        zone.send_with_epoch(
                            entity_id,
                            ep,
                            ZoneCommand::PortalUse {
                                entity_id,
                                portal_id,
                            },
                        )
                        .await;
                    }
                    ClientMessage::ZoneTransferReady { transfer_epoch } => {
                        zone.send_zone_transfer_ready(entity_id, transfer_epoch)
                            .await;
                    }
                    ClientMessage::WorldObjectInteract { object_id, .. } => {
                        zone.send_world_object_interact(entity_id, object_id).await;
                    }
                    ClientMessage::EmoteSit => {
                        zone.send_emote_sit(entity_id).await;
                    }
                    ClientMessage::PartyInvite { target_name } => {
                        zone.send_party_invite(entity_id, target_name).await;
                    }
                    ClientMessage::PartyInviteResponse { invite_id, accept } => {
                        zone.send_party_invite_response(entity_id, invite_id, accept)
                            .await;
                    }
                    ClientMessage::PartyLeave => {
                        zone.send_party_leave(entity_id).await;
                    }
                    ClientMessage::PartyKick {
                        target_character_id,
                    } => {
                        zone.send_party_kick(entity_id, target_character_id).await;
                    }
                    ClientMessage::WhisperSend {
                        target_name,
                        message,
                    } => match validate_chat_text(&message) {
                        Ok(cleaned) => {
                            if !chat_limiter.check_and_record(Instant::now()) {
                                let _ = outbound_tx
                                    .send(ServerMessage::error(
                                        ErrorCode::RateLimited,
                                        "chat rate limit exceeded (max 5 messages per 5 seconds)",
                                    ))
                                    .await;
                            } else {
                                zone.send_whisper(entity_id, target_name, cleaned).await;
                            }
                        }
                        Err(err) => {
                            let _ = outbound_tx
                                .send(ServerMessage::error(err.error_code(), err.message()))
                                .await;
                        }
                    },
                    ClientMessage::FriendAdd { target_name } => {
                        zone.send_friend_add(entity_id, target_name).await;
                    }
                    ClientMessage::FriendRemove { target_name } => {
                        zone.send_friend_remove(entity_id, target_name).await;
                    }
                    ClientMessage::FriendListRequest => {
                        zone.send_friend_list_request(entity_id).await;
                    }
                    ClientMessage::GuildCreate { name } => {
                        zone.send_guild_create(entity_id, name).await;
                    }
                    ClientMessage::GuildInvite { target_name } => {
                        zone.send_guild_invite(entity_id, target_name).await;
                    }
                    ClientMessage::GuildInviteResponse { guild_id, accept } => {
                        zone.send_guild_invite_response(entity_id, guild_id, accept)
                            .await;
                    }
                    ClientMessage::GuildLeave => {
                        zone.send_guild_leave(entity_id).await;
                    }
                    ClientMessage::GuildKick { target_name } => {
                        zone.send_guild_kick(entity_id, target_name).await;
                    }
                    ClientMessage::GuildPromote { target_name, rank } => {
                        zone.send_guild_promote(entity_id, target_name, rank).await;
                    }
                    ClientMessage::GuildSetMotd { motd } => {
                        zone.send_guild_set_motd(entity_id, motd).await;
                    }
                    ClientMessage::GuildDisband => {
                        zone.send_guild_disband(entity_id).await;
                    }
                    ClientMessage::CraftRequest {
                        station_object_id,
                        recipe_id,
                        ..
                    } => {
                        zone.send_craft_request(entity_id, station_object_id, recipe_id)
                            .await;
                    }
                    ClientMessage::ChatSend { channel, text } => {
                        let validated = match validate_chat(&channel, &text) {
                            // An over-long `/talk` gets a scripted line, never an error.
                            Err(crate::protocol::ChatValidationError::TooLong)
                                if channel == "zone" =>
                            {
                                crate::ai_npc::clamp_overlong_talk(&text)
                                    .ok_or(crate::protocol::ChatValidationError::TooLong)
                            }
                            other => other,
                        };
                        match validated {
                            Ok(cleaned) => {
                                if !chat_limiter.check_and_record(Instant::now()) {
                                    let _ = outbound_tx
                                        .send(ServerMessage::error(
                                            ErrorCode::RateLimited,
                                            "chat rate limit exceeded (max 5 messages per 5 seconds)",
                                        ))
                                        .await;
                                } else {
                                    zone.send_chat(entity_id, channel, cleaned).await;
                                }
                            }
                            Err(err) => {
                                let _ = outbound_tx
                                    .send(ServerMessage::error(err.error_code(), err.message()))
                                    .await;
                            }
                        }
                    }
                    ClientMessage::ReturnToCharacterSelect => {
                        if let Err(reason) = zone
                            .leave_and_save_in_background(
                                entity_id,
                                DespawnReason::ReturnedToCharacterSelect,
                            )
                            .await
                        {
                            warn!(
                                session_id,
                                account_id,
                                entity_id,
                                reason,
                                "could not register final save on ReturnToCharacterSelect"
                            );
                        }
                        sessions.leave_world(session_id).await;
                        let roster = match characters.list_characters(account_id).await {
                            Ok(list) => list,
                            Err(err) => {
                                warn!(session_id, account_id, %err, "failed to reload character list");
                                Vec::new()
                            }
                        };
                        info!(
                            session_id,
                            account_id, entity_id, "returned to character select"
                        );
                        let _ = outbound_tx
                            .send(ServerMessage::ReturnedToCharacterSelect {
                                characters: roster,
                                max_characters: MAX_CHARACTERS_PER_ACCOUNT,
                            })
                            .await;
                        state = ConnectionState::Authenticated {
                            account_id,
                            email: email_owned,
                        };
                    }
                    _ => {
                        let _ = outbound_tx
                            .send(ServerMessage::error(
                                ErrorCode::BadMessage,
                                "message not valid in InWorld state",
                            ))
                            .await;
                    }
                }
            }
        }
    }

    // Cleanup on disconnect. From here on this session must not reject a new login.
    connection.mark_draining();
    match state {
        ConnectionState::InWorld {
            account_id, world, ..
        } => {
            if let Err(reason) = zone
                .leave_and_save_in_background(world.entity_id, despawn_reason)
                .await
            {
                warn!(
                    session_id,
                    account_id,
                    character_id = world.character_id,
                    entity_id = world.entity_id,
                    reason,
                    "could not register final save on disconnect"
                );
            }
            sessions.remove_session(session_id).await;
            info!(
                session_id,
                account_id,
                character_id = world.character_id,
                entity_id = world.entity_id,
                name = %world.name,
                ?despawn_reason,
                "player disconnected"
            );
        }
        ConnectionState::Authenticated { account_id, .. } => {
            sessions.remove_session(session_id).await;
            info!(session_id, account_id, %peer_addr, "authenticated client disconnected");
        }
        ConnectionState::Connected | ConnectionState::Handshaked => {
            info!(session_id, %peer_addr, "connection closed");
        }
    }

    sessions.detach_connection(session_id).await;
    connection.close_probe();
    drop(voice);
    drop(outbound_tx);
    let _ = writer_handle.await;
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn chat_rate_limiter_allows_five_per_five_seconds() {
        let mut limiter = ChatRateLimiter::new();
        let t0 = Instant::now();
        for i in 0..5 {
            assert!(limiter.check_and_record(t0 + Duration::from_millis(i * 100)));
        }
        assert!(!limiter.check_and_record(t0 + Duration::from_secs(4)));
        assert!(limiter.check_and_record(t0 + Duration::from_secs(5)));
    }

    #[test]
    fn auth_rate_limiter_enforces_per_ip_window() {
        let limiter = AuthRateLimiter::new(2);
        let ip1: IpAddr = "127.0.0.1".parse().unwrap();
        let ip2: IpAddr = "10.0.0.2".parse().unwrap();
        let t0 = Instant::now();

        assert!(limiter.check_and_record(ip1, t0));
        assert!(limiter.check_and_record(ip1, t0 + Duration::from_secs(1)));
        assert!(!limiter.check_and_record(ip1, t0 + Duration::from_secs(2)));
        // Independent IP is unaffected.
        assert!(limiter.check_and_record(ip2, t0 + Duration::from_secs(2)));
        // Window expires after 60s.
        assert!(limiter.check_and_record(ip1, t0 + Duration::from_secs(61)));
    }

    #[tokio::test]
    async fn writer_puts_world_first_and_one_voice_chunk_per_tick() {
        let (tx, rx) = mpsc::channel(8);
        let lane = Arc::new(crate::ai_npc::voice::VoiceLane::default());
        lane.fill_for_test(3);
        let snap = |t| ServerMessage::WorldSnapshot {
            zone_epoch: 0,
            server_tick: t,
            last_processed_seq: 0,
            entities: Vec::new(),
        };
        // The credit is granted before the writer starts; queued world
        // messages must still go first.
        lane.grant_tick();
        tx.send(snap(1)).await.unwrap();
        tx.send(ServerMessage::AuthLoggedOut).await.unwrap();
        let (w, mut r) = tokio::io::duplex(4096);
        let task = tokio::spawn(run_writer(w, rx, Some(Arc::clone(&lane))));
        async fn read(r: &mut tokio::io::DuplexStream) -> ServerMessage {
            let n = r.read_u32().await.unwrap();
            let mut b = vec![0; n as usize];
            r.read_exact(&mut b).await.unwrap();
            crate::protocol::decode_server_payload(&b).unwrap()
        }
        assert_eq!(read(&mut r).await, snap(1));
        assert_eq!(read(&mut r).await, ServerMessage::AuthLoggedOut);
        assert!(matches!(
            read(&mut r).await,
            ServerMessage::NpcVoice { chunk_index: 0, .. }
        ));
        assert!(tokio::time::timeout(Duration::from_millis(50), r.read_u8())
            .await
            .is_err());
        tx.send(snap(2)).await.unwrap();
        lane.grant_tick();
        assert_eq!(read(&mut r).await, snap(2));
        assert!(matches!(
            read(&mut r).await,
            ServerMessage::NpcVoice { chunk_index: 1, .. }
        ));
        drop(tx);
        task.await.unwrap();
        assert_eq!(lane.current(), None);
    }

    struct SaveGate {
        blocked: Mutex<Option<i64>>,
        release: watch::Sender<bool>,
        started: std::sync::atomic::AtomicUsize,
        completed: std::sync::atomic::AtomicUsize,
    }

    impl Default for SaveGate {
        fn default() -> Self {
            Self {
                blocked: Mutex::new(None),
                release: watch::channel(false).0,
                started: std::sync::atomic::AtomicUsize::new(0),
                completed: std::sync::atomic::AtomicUsize::new(0),
            }
        }
    }

    impl SaveGate {
        fn block(&self, character_id: i64) {
            *self.blocked.lock().unwrap() = Some(character_id);
            self.release.send_replace(false);
        }

        fn open(&self) {
            *self.blocked.lock().unwrap() = None;
            self.release.send_replace(true);
        }
    }

    struct FailingSaveStore {
        inner: Arc<crate::persistence::SqliteStore>,
        fail_saves: Arc<std::sync::atomic::AtomicBool>,
        gate: Option<Arc<SaveGate>>,
    }

    impl crate::persistence::CharacterStore for FailingSaveStore {
        fn list_characters<'a>(
            &'a self,
            account_id: i64,
        ) -> crate::persistence::BoxFuture<
            'a,
            Result<Vec<crate::protocol::CharacterSummary>, crate::persistence::PersistenceError>,
        > {
            self.inner.list_characters(account_id)
        }

        fn create_character<'a>(
            &'a self,
            account_id: i64,
            name: String,
            class_id: CharacterClass,
            appearance: crate::protocol::CharacterAppearance,
        ) -> crate::persistence::BoxFuture<
            'a,
            Result<crate::protocol::CharacterSummary, crate::persistence::CharacterCreateError>,
        > {
            self.inner
                .create_character(account_id, name, class_id, appearance)
        }

        fn delete_character_checked<'a>(
            &'a self,
            account_id: i64,
            character_id: i64,
        ) -> crate::persistence::BoxFuture<
            'a,
            Result<crate::persistence::CharacterDeleteResult, crate::persistence::PersistenceError>,
        > {
            self.inner
                .delete_character_checked(account_id, character_id)
        }

        fn load_owned_character<'a>(
            &'a self,
            account_id: i64,
            character_id: i64,
        ) -> crate::persistence::BoxFuture<
            'a,
            Result<
                Option<crate::persistence::CharacterRecord>,
                crate::persistence::PersistenceError,
            >,
        > {
            self.inner.load_owned_character(account_id, character_id)
        }

        fn next_save_seq(&self, character_id: i64) -> i64 {
            self.inner.next_save_seq(character_id)
        }

        fn queue_background_save(&self, record: crate::persistence::CharacterRecord) -> i64 {
            self.inner.queue_background_save(record)
        }

        fn abort_save(&self, character_id: i64, seq: i64) {
            self.inner.abort_save(character_id, seq);
        }

        fn retain_failed_save(&self, record: crate::persistence::CharacterRecord, seq: i64) {
            self.inner.retain_failed_save(record, seq);
        }

        fn reset_save_chain(
            &self,
            character_id: i64,
        ) -> Result<(), crate::persistence::PersistenceError> {
            self.inner.reset_save_chain(character_id)
        }

        fn allocated_save_base(&self, character_id: i64, seq: i64) -> Option<i64> {
            self.inner.allocated_save_base(character_id, seq)
        }

        fn allocate_tracked_save(&self, character_id: i64) -> crate::persistence::SaveTicket {
            self.inner.allocate_tracked_save(character_id)
        }

        fn queue_tracked_save(
            &self,
            record: crate::persistence::CharacterRecord,
        ) -> crate::persistence::SaveTicket {
            self.inner.queue_tracked_save(record)
        }

        fn finish_recovered_save<'a>(
            &'a self,
            ticket: crate::persistence::SaveTicket,
        ) -> crate::persistence::BoxFuture<'a, Result<(), crate::persistence::PersistenceError>>
        {
            self.inner.finish_recovered_save(ticket)
        }

        fn peek_restored_memory(
            &self,
            character_id: i64,
        ) -> Option<crate::persistence::RestoreMemory> {
            self.inner.peek_restored_memory(character_id)
        }

        fn economy_in_flight(&self, character_id: i64) -> bool {
            self.inner.economy_in_flight(character_id)
        }

        fn begin_economy_in_flight(
            &self,
            character_ids: &[i64],
        ) -> Option<crate::persistence::EconomyInFlight> {
            self.inner.begin_economy_in_flight(character_ids)
        }

        fn take_restored_memory(
            &self,
            character_id: i64,
        ) -> Option<crate::persistence::RestoreMemory> {
            self.inner.take_restored_memory(character_id)
        }

        fn save_tracked<'a>(
            &'a self,
            record: crate::persistence::CharacterRecord,
            ticket: crate::persistence::SaveTicket,
        ) -> crate::persistence::BoxFuture<'a, Result<(), crate::persistence::PersistenceError>>
        {
            if let Some(gate) = self.gate.as_ref() {
                if *gate.blocked.lock().unwrap() == Some(record.id) {
                    use std::sync::atomic::Ordering;
                    let gate = Arc::clone(gate);
                    let inner = Arc::clone(&self.inner);
                    let fail = Arc::clone(&self.fail_saves);
                    return Box::pin(async move {
                        let mut released = gate.release.subscribe();
                        gate.started.fetch_add(1, Ordering::SeqCst);
                        released
                            .wait_for(|open| *open)
                            .await
                            .expect("save gate sender remains alive");
                        let result = if fail.load(Ordering::SeqCst) {
                            if ticket.replacement().is_none() {
                                inner.retain_failed_save(record, ticket.seq());
                            }
                            Err(crate::persistence::PersistenceError::Join(
                                "injected save_seq failure".into(),
                            ))
                        } else {
                            let mut record = record;
                            record.gold = 777;
                            inner.save_tracked(record, ticket).await
                        };
                        gate.completed.fetch_add(1, Ordering::SeqCst);
                        result
                    });
                }
            }
            if self.fail_saves.load(std::sync::atomic::Ordering::SeqCst) {
                if ticket.replacement().is_none() {
                    self.inner.retain_failed_save(record, ticket.seq());
                }
                return Box::pin(async {
                    Err(crate::persistence::PersistenceError::Join(
                        "injected save_seq failure".into(),
                    ))
                });
            }
            self.inner.save_tracked(record, ticket)
        }

        fn save_seq<'a>(
            &'a self,
            record: crate::persistence::CharacterRecord,
            seq: i64,
        ) -> crate::persistence::BoxFuture<'a, Result<(), crate::persistence::PersistenceError>>
        {
            if let Some(gate) = self.gate.as_ref() {
                if *gate.blocked.lock().unwrap() == Some(record.id) {
                    use std::sync::atomic::Ordering;
                    let gate = Arc::clone(gate);
                    let inner = Arc::clone(&self.inner);
                    let fail = Arc::clone(&self.fail_saves);
                    return Box::pin(async move {
                        let mut released = gate.release.subscribe();
                        gate.started.fetch_add(1, Ordering::SeqCst);
                        released
                            .wait_for(|open| *open)
                            .await
                            .expect("save gate sender remains alive");
                        let result = if fail.load(Ordering::SeqCst) {
                            inner.retain_failed_save(record, seq);
                            Err(crate::persistence::PersistenceError::Join(
                                "injected save_seq failure".into(),
                            ))
                        } else {
                            let mut record = record;
                            record.gold = 777;
                            inner.save_seq(record, seq).await
                        };
                        gate.completed.fetch_add(1, Ordering::SeqCst);
                        result
                    });
                }
            }
            if self.fail_saves.load(std::sync::atomic::Ordering::SeqCst) {
                self.inner.retain_failed_save(record, seq);
                return Box::pin(async {
                    Err(crate::persistence::PersistenceError::Join(
                        "injected save_seq failure".into(),
                    ))
                });
            }
            self.inner.save_seq(record, seq)
        }

        fn commit_characters(
            &self,
            records: &[(crate::persistence::CharacterRecord, i64)],
        ) -> Result<bool, crate::persistence::PersistenceError> {
            self.inner.commit_characters(records)
        }

        fn commit_vendor_trade(
            &self,
            record: &crate::persistence::CharacterRecord,
            seq: i64,
            stock: Option<&crate::persistence::VendorStockWrite>,
        ) -> Result<bool, crate::persistence::PersistenceError> {
            self.inner.commit_vendor_trade(record, seq, stock)
        }

        fn lookup_economy_request(
            &self,
            actor_character_id: i64,
            request_id: &str,
            payload: &str,
        ) -> Result<
            Option<crate::persistence::EconomyCommitOutcome>,
            crate::persistence::PersistenceError,
        > {
            self.inner
                .lookup_economy_request(actor_character_id, request_id, payload)
        }

        fn commit_economy(
            &self,
            commit: &crate::persistence::EconomyCommit,
        ) -> Result<crate::persistence::EconomyCommitOutcome, crate::persistence::PersistenceError>
        {
            self.inner.commit_economy(commit)
        }

        fn load_vendor_stock(
            &self,
            character_id: i64,
            npc_entity_id: u64,
            item_id: &str,
        ) -> Result<
            Option<crate::persistence::VendorStockState>,
            crate::persistence::PersistenceError,
        > {
            self.inner
                .load_vendor_stock(character_id, npc_entity_id, item_id)
        }

        fn find_character_by_name<'a>(
            &'a self,
            name: String,
        ) -> crate::persistence::BoxFuture<
            'a,
            Result<
                Option<crate::persistence::CharacterSocialProfile>,
                crate::persistence::PersistenceError,
            >,
        > {
            self.inner.find_character_by_name(name)
        }

        fn list_friends<'a>(
            &'a self,
            character_id: i64,
        ) -> crate::persistence::BoxFuture<
            'a,
            Result<
                Vec<crate::persistence::CharacterSocialProfile>,
                crate::persistence::PersistenceError,
            >,
        > {
            self.inner.list_friends(character_id)
        }

        fn list_reverse_friend_ids<'a>(
            &'a self,
            target_character_id: i64,
        ) -> crate::persistence::BoxFuture<'a, Result<Vec<i64>, crate::persistence::PersistenceError>>
        {
            self.inner.list_reverse_friend_ids(target_character_id)
        }

        fn add_friend<'a>(
            &'a self,
            character_id: i64,
            friend_character_id: i64,
        ) -> crate::persistence::BoxFuture<'a, Result<bool, crate::persistence::PersistenceError>>
        {
            self.inner.add_friend(character_id, friend_character_id)
        }

        fn remove_friend<'a>(
            &'a self,
            character_id: i64,
            friend_character_id: i64,
        ) -> crate::persistence::BoxFuture<'a, Result<bool, crate::persistence::PersistenceError>>
        {
            self.inner.remove_friend(character_id, friend_character_id)
        }

        fn create_guild<'a>(
            &'a self,
            name: String,
            leader_character_id: i64,
        ) -> crate::persistence::BoxFuture<
            'a,
            Result<crate::persistence::PersistedGuildRow, crate::persistence::GuildCreateError>,
        > {
            self.inner.create_guild(name, leader_character_id)
        }

        fn commit_guild_create<'a>(
            &'a self,
            name: String,
            leader_record: crate::persistence::CharacterRecord,
            seq: i64,
        ) -> crate::persistence::BoxFuture<
            'a,
            Result<crate::persistence::PersistedGuildRow, crate::persistence::GuildCreateError>,
        > {
            self.inner.commit_guild_create(name, leader_record, seq)
        }

        fn load_guild_for_character<'a>(
            &'a self,
            character_id: i64,
        ) -> crate::persistence::BoxFuture<
            'a,
            Result<
                Option<crate::persistence::PersistedGuildRow>,
                crate::persistence::PersistenceError,
            >,
        > {
            self.inner.load_guild_for_character(character_id)
        }

        fn load_guild_by_id<'a>(
            &'a self,
            guild_id: i64,
        ) -> crate::persistence::BoxFuture<
            'a,
            Result<
                Option<crate::persistence::PersistedGuildRow>,
                crate::persistence::PersistenceError,
            >,
        > {
            self.inner.load_guild_by_id(guild_id)
        }

        fn add_guild_member<'a>(
            &'a self,
            guild_id: i64,
            character_id: i64,
            rank: crate::protocol::GuildRank,
        ) -> crate::persistence::BoxFuture<'a, Result<bool, crate::persistence::PersistenceError>>
        {
            self.inner.add_guild_member(guild_id, character_id, rank)
        }

        fn remove_guild_member<'a>(
            &'a self,
            guild_id: i64,
            character_id: i64,
        ) -> crate::persistence::BoxFuture<'a, Result<bool, crate::persistence::PersistenceError>>
        {
            self.inner.remove_guild_member(guild_id, character_id)
        }

        fn update_guild_member_rank<'a>(
            &'a self,
            guild_id: i64,
            character_id: i64,
            rank: crate::protocol::GuildRank,
        ) -> crate::persistence::BoxFuture<'a, Result<bool, crate::persistence::PersistenceError>>
        {
            self.inner
                .update_guild_member_rank(guild_id, character_id, rank)
        }

        fn transfer_guild_leader<'a>(
            &'a self,
            guild_id: i64,
            old_leader_id: i64,
            new_leader_id: i64,
            remove_old_leader: bool,
        ) -> crate::persistence::BoxFuture<'a, Result<(), crate::persistence::PersistenceError>>
        {
            self.inner.transfer_guild_leader(
                guild_id,
                old_leader_id,
                new_leader_id,
                remove_old_leader,
            )
        }

        fn update_guild_motd<'a>(
            &'a self,
            guild_id: i64,
            motd: String,
        ) -> crate::persistence::BoxFuture<'a, Result<bool, crate::persistence::PersistenceError>>
        {
            self.inner.update_guild_motd(guild_id, motd)
        }

        fn delete_guild<'a>(
            &'a self,
            guild_id: i64,
        ) -> crate::persistence::BoxFuture<'a, Result<bool, crate::persistence::PersistenceError>>
        {
            self.inner.delete_guild(guild_id)
        }
    }

    async fn send_frame(stream: &mut TcpStream, msg: &ClientMessage) {
        let payload = serde_json::to_vec(msg).unwrap();
        stream.write_u32(payload.len() as u32).await.unwrap();
        stream.write_all(&payload).await.unwrap();
    }

    async fn recv_frame(stream: &mut TcpStream) -> ServerMessage {
        let len = stream.read_u32().await.unwrap() as usize;
        let mut buf = vec![0u8; len];
        stream.read_exact(&mut buf).await.unwrap();
        crate::protocol::decode_server_payload(&buf).unwrap()
    }

    async fn setup_barrier_gateway() -> (
        SocketAddr,
        i64,
        Arc<std::sync::atomic::AtomicBool>,
        watch::Sender<bool>,
        tokio::task::JoinHandle<()>,
        tokio::task::JoinHandle<()>,
    ) {
        use crate::config::WorldClockConfig;
        use crate::persistence::{AccountStore, CharacterStore, SqliteStore};
        use crate::session::InMemorySessionStore;
        use crate::zone::spawn_zone_manager;

        let sqlite = Arc::new(SqliteStore::open(":memory:").unwrap());
        let pw = crate::auth::hash_password(
            "Password123!".to_string(),
            crate::config::Argon2Profile::Fast,
        )
        .await
        .unwrap();
        let acc = sqlite
            .register_account(
                "gwbarrier@test.invalid".into(),
                "gwbarrier@test.invalid".into(),
                pw,
            )
            .await
            .unwrap();
        let ch = sqlite
            .create_character(
                acc.id,
                "GwBarrier".into(),
                CharacterClass::Warrior,
                crate::protocol::CharacterAppearance::default(),
            )
            .await
            .unwrap();

        let fail_saves = Arc::new(std::sync::atomic::AtomicBool::new(false));
        let failing_store: Arc<dyn CharacterStore> = Arc::new(FailingSaveStore {
            inner: Arc::clone(&sqlite),
            fail_saves: Arc::clone(&fail_saves),
            gate: None,
        });
        let (shutdown_tx, shutdown_rx) = watch::channel(false);
        let (zone, zone_task) = spawn_zone_manager(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 12.0,
            },
            Arc::clone(&failing_store),
            shutdown_rx.clone(),
        );

        // Join the character and immediately leave while fail_saves = true so a
        // save barrier is held in ZoneManager.
        let rec = sqlite
            .load_owned_character(acc.id, ch.character_id)
            .await
            .unwrap()
            .unwrap();
        let (tx, _rx) = mpsc::channel(32);
        zone.join(1, "GwBarrier".into(), rec, false, tx)
            .await
            .unwrap();
        fail_saves.store(true, std::sync::atomic::Ordering::SeqCst);
        assert!(zone
            .leave_and_commit(1, DespawnReason::Disconnected)
            .await
            .is_err());

        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = listener.local_addr().unwrap();
        let cfg = ServerConfig {
            argon2_profile: crate::config::Argon2Profile::Fast,
            auth_rate_limit: 0,
            ..Default::default()
        };
        let sessions = Arc::new(InMemorySessionStore::new(16));
        let gw_task = tokio::spawn(run_gateway(
            listener,
            Arc::new(cfg),
            sqlite,
            failing_store,
            sessions,
            zone,
            shutdown_rx,
        ));
        (
            addr,
            ch.character_id,
            fail_saves,
            shutdown_tx,
            gw_task,
            zone_task,
        )
    }

    #[tokio::test]
    async fn character_enter_world_waits_for_save_barrier_clearing_at_200ms() {
        let (addr, char_id, fail_saves, shutdown_tx, gw_task, zone_task) =
            setup_barrier_gateway().await;

        let mut stream = TcpStream::connect(addr).await.unwrap();
        send_frame(
            &mut stream,
            &ClientMessage::Hello {
                protocol_version: crate::protocol::PROTOCOL_VERSION,
                client_version: "test".into(),
            },
        )
        .await;
        assert!(matches!(
            recv_frame(&mut stream).await,
            ServerMessage::HelloAck { .. }
        ));
        send_frame(
            &mut stream,
            &ClientMessage::AuthLogin {
                email: "gwbarrier@test.invalid".into(),
                password: "Password123!".into(),
            },
        )
        .await;
        assert!(matches!(
            recv_frame(&mut stream).await,
            ServerMessage::AuthOk { .. }
        ));

        // Clear the barrier after ~200 ms while CharacterEnterWorld is waiting.
        let clear_flag = Arc::clone(&fail_saves);
        tokio::spawn(async move {
            tokio::time::sleep(Duration::from_millis(200)).await;
            clear_flag.store(false, std::sync::atomic::Ordering::SeqCst);
        });

        let started = Instant::now();
        send_frame(
            &mut stream,
            &ClientMessage::CharacterEnterWorld {
                character_id: char_id,
            },
        )
        .await;
        let reply = recv_frame(&mut stream).await;
        let elapsed = started.elapsed();

        assert!(
            matches!(reply, ServerMessage::LoginOk { character_id, .. } if character_id == char_id),
            "expected LoginOk after barrier cleared, got {reply:?}"
        );
        assert!(
            elapsed >= Duration::from_millis(180) && elapsed < Duration::from_secs(2),
            "expected wait ~200ms, got {elapsed:?}"
        );

        drop(stream);
        let _ = shutdown_tx.send(true);
        let _ = gw_task.await;
        let _ = zone_task.await;
    }

    #[tokio::test]
    async fn character_enter_world_rejects_with_character_saving_after_3s_timeout() {
        let (addr, char_id, _fail_saves, shutdown_tx, gw_task, zone_task) =
            setup_barrier_gateway().await;

        let mut stream = TcpStream::connect(addr).await.unwrap();
        send_frame(
            &mut stream,
            &ClientMessage::Hello {
                protocol_version: crate::protocol::PROTOCOL_VERSION,
                client_version: "test".into(),
            },
        )
        .await;
        assert!(matches!(
            recv_frame(&mut stream).await,
            ServerMessage::HelloAck { .. }
        ));
        send_frame(
            &mut stream,
            &ClientMessage::AuthLogin {
                email: "gwbarrier@test.invalid".into(),
                password: "Password123!".into(),
            },
        )
        .await;
        assert!(matches!(
            recv_frame(&mut stream).await,
            ServerMessage::AuthOk { .. }
        ));

        // Barrier never clears -> after ~3 s gateway replies with CharacterActionReject(character_saving, 1000).
        let started = Instant::now();
        send_frame(
            &mut stream,
            &ClientMessage::CharacterEnterWorld {
                character_id: char_id,
            },
        )
        .await;
        let reply = recv_frame(&mut stream).await;
        let elapsed = started.elapsed();

        assert_eq!(
            reply,
            ServerMessage::CharacterActionReject {
                action: CharacterAction::EnterWorld,
                reason: CharacterActionRejectReason::CharacterSaving,
                retry_after_ms: Some(1_000),
            }
        );
        assert!(
            elapsed >= Duration::from_millis(2_900),
            "expected ~3s wait before reject, got {elapsed:?}"
        );

        // Wire check: retry_after_ms is present when Some and omitted when None.
        let wire = serde_json::to_string(&reply).unwrap();
        assert!(wire.contains(r#""reason":"character_saving""#));
        assert!(wire.contains(r#""retry_after_ms":1000"#));
        let plain_wire = serde_json::to_string(&ServerMessage::CharacterActionReject {
            action: CharacterAction::EnterWorld,
            reason: CharacterActionRejectReason::NotFound,
            retry_after_ms: None,
        })
        .unwrap();
        assert!(!plain_wire.contains("retry_after_ms"));

        drop(stream);
        let _ = shutdown_tx.send(true);
        let _ = gw_task.await;
        let _ = zone_task.await;
    }
    #[path = "reconnect_tests.rs"]
    mod reconnect_tests;
}
