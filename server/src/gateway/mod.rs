//! Stateless Gateway / Edge layer (ADR-0001).
//!
//! Owns the TCP listener, `TCP_NODELAY`, per-connection framing & JSON codec,
//! session state machine (`Connected -> Handshaked -> InWorld`), handshake and
//! idle timeouts, `Ping`/`Pong`, character record hydration via `CharacterStore`,
//! and per-session chat rate limiting.

use crate::config::ServerConfig;
use crate::persistence::CharacterStore;
use crate::protocol::{
    decode_client_payload, encode_frame, validate_chat, validate_client_version,
    validate_frame_length, validate_move_input, ClientMessage, DespawnReason, ErrorCode,
    FrameError, HelloRejectReason, MoveInputData, ServerMessage, CHAT_RATE_LIMIT_MAX,
    CHAT_RATE_LIMIT_WINDOW_SECS, PROTOCOL_VERSION, TICK_RATE_HZ,
};
use crate::session::{SessionRecord, SessionStore};
use crate::zone::ZoneHandle;
use std::collections::VecDeque;
use std::net::SocketAddr;
use std::sync::Arc;
use std::time::{Duration, Instant};
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::tcp::{OwnedReadHalf, OwnedWriteHalf};
use tokio::net::{TcpListener, TcpStream};
use tokio::sync::{mpsc, watch};
use tracing::{debug, info, warn};

/// Per-connection session state machine.
enum ConnectionState {
    Connected,
    Handshaked,
    InWorld(SessionRecord),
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
async fn run_writer(mut writer: OwnedWriteHalf, mut rx: mpsc::Receiver<ServerMessage>) {
    while let Some(msg) = rx.recv().await {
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
    let _ = writer.shutdown().await;
}

/// Runs the Gateway TCP accept loop until `shutdown` fires.
pub async fn run_gateway<S: SessionStore + 'static>(
    listener: TcpListener,
    config: Arc<ServerConfig>,
    sessions: Arc<S>,
    store: Arc<dyn CharacterStore>,
    zone: ZoneHandle,
    mut shutdown: watch::Receiver<bool>,
) {
    let local_addr = listener.local_addr().ok();
    info!(?local_addr, "gateway listening for TCP connections");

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
                        let sess = Arc::clone(&sessions);
                        let st = Arc::clone(&store);
                        let z = zone.clone();
                        let sd = shutdown.clone();
                        tokio::spawn(async move {
                            handle_connection(stream, peer_addr, cfg, sess, st, z, sd).await;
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

async fn handle_connection<S: SessionStore>(
    stream: TcpStream,
    peer_addr: SocketAddr,
    config: Arc<ServerConfig>,
    sessions: Arc<S>,
    store: Arc<dyn CharacterStore>,
    zone: ZoneHandle,
    mut shutdown: watch::Receiver<bool>,
) {
    if let Err(e) = stream.set_nodelay(true) {
        warn!(%peer_addr, "failed to set TCP_NODELAY: {e}");
    }

    let session_id = sessions.next_session_id();
    info!(session_id, %peer_addr, "client connected");

    let (mut reader, writer) = stream.into_split();
    let (outbound_tx, outbound_rx) = mpsc::channel::<ServerMessage>(128);
    let writer_handle = tokio::spawn(run_writer(writer, outbound_rx));

    let mut state = ConnectionState::Connected;
    let mut chat_limiter = ChatRateLimiter::new();
    let mut last_valid_frame = Instant::now();
    let mut despawn_reason = DespawnReason::Disconnected;

    loop {
        let timeout_dur = match state {
            ConnectionState::Connected => config
                .handshake_timeout()
                .saturating_sub(last_valid_frame.elapsed()),
            ConnectionState::Handshaked | ConnectionState::InWorld(_) => config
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

            res = tokio::time::timeout(timeout_dur, read_raw_frame(&mut reader)) => res,
        };

        let payload = match read_result {
            Err(_) => {
                match state {
                    ConnectionState::Connected => {
                        debug!(session_id, %peer_addr, "handshake timeout; closing");
                    }
                    ConnectionState::Handshaked | ConnectionState::InWorld(_) => {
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
                ConnectionState::Handshaked | ConnectionState::InWorld(_) => {
                    last_valid_frame = Instant::now();
                    debug!(session_id, %peer_addr, %err, "invalid message payload");
                    let _ = outbound_tx
                        .send(ServerMessage::error(
                            ErrorCode::BadMessage,
                            format!("invalid message: {err}"),
                        ))
                        .await;
                    continue;
                }
            },
            Err(FrameError::InvalidLength(_)) => break,
        };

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
                ClientMessage::Login { name } => {
                    match sessions.create_session(session_id, name).await {
                        Ok(record) => {
                            let char_record = match store.load_or_create(record.name.clone()).await
                            {
                                Ok(existing) => existing,
                                Err(err) => {
                                    warn!(
                                        session_id,
                                        name = %record.name,
                                        "failed to load character record: {err}"
                                    );
                                    sessions.remove_session(session_id).await;
                                    let _ = outbound_tx
                                        .send(ServerMessage::error(
                                            ErrorCode::BadMessage,
                                            "failed to load character persistence",
                                        ))
                                        .await;
                                    break;
                                }
                            };
                            let is_new = char_record.pos_x == 0.0
                                && char_record.pos_z == 0.0
                                && char_record.level == 1
                                && char_record.xp == 0;

                            if zone
                                .join(
                                    record.entity_id,
                                    record.name.clone(),
                                    char_record,
                                    is_new,
                                    outbound_tx.clone(),
                                )
                                .await
                                .is_err()
                            {
                                sessions.remove_session(session_id).await;
                                break;
                            }
                            info!(
                                session_id,
                                entity_id = record.entity_id,
                                name = %record.name,
                                zone_id = record.zone_id,
                                is_new,
                                "player logged in"
                            );
                            state = ConnectionState::InWorld(record);
                        }
                        Err(reason) => {
                            let _ = outbound_tx
                                .send(ServerMessage::LoginReject { reason })
                                .await;
                        }
                    }
                }
                ClientMessage::Ping {
                    nonce,
                    client_time_ms,
                } => {
                    let _ = outbound_tx
                        .send(ServerMessage::Pong {
                            nonce,
                            client_time_ms,
                            server_tick: zone.current_tick(),
                        })
                        .await;
                }
                ClientMessage::Hello { .. } => {
                    let _ = outbound_tx
                        .send(ServerMessage::error(
                            ErrorCode::BadMessage,
                            "duplicate Hello",
                        ))
                        .await;
                }
                ClientMessage::MoveInput { .. }
                | ClientMessage::TargetSelect { .. }
                | ClientMessage::AbilityUse { .. }
                | ClientMessage::ChatSend { .. } => {
                    let _ = outbound_tx
                        .send(ServerMessage::error(
                            ErrorCode::NotLoggedIn,
                            "must Login before sending gameplay or chat messages",
                        ))
                        .await;
                }
            },

            ConnectionState::InWorld(record) => match msg {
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
                            zone.send_move_input(record.entity_id, valid).await;
                        }
                        Err(reason) => {
                            let _ = outbound_tx
                                .send(ServerMessage::error(ErrorCode::BadMessage, reason))
                                .await;
                        }
                    }
                }
                ClientMessage::TargetSelect { target_id } => {
                    zone.send_target_select(record.entity_id, target_id).await;
                }
                ClientMessage::AbilityUse {
                    ability_id,
                    target_id,
                } => {
                    zone.send_ability_use(record.entity_id, ability_id, target_id)
                        .await;
                }
                ClientMessage::ChatSend { channel, text } => match validate_chat(&channel, &text) {
                    Ok(cleaned) => {
                        if !chat_limiter.check_and_record(Instant::now()) {
                            let _ = outbound_tx
                                .send(ServerMessage::error(
                                    ErrorCode::RateLimited,
                                    "chat rate limit exceeded (max 5 messages per 5 seconds)",
                                ))
                                .await;
                        } else {
                            zone.send_chat(record.entity_id, cleaned).await;
                        }
                    }
                    Err(err) => {
                        let _ = outbound_tx
                            .send(ServerMessage::error(err.error_code(), err.message()))
                            .await;
                    }
                },
                ClientMessage::Ping {
                    nonce,
                    client_time_ms,
                } => {
                    let _ = outbound_tx
                        .send(ServerMessage::Pong {
                            nonce,
                            client_time_ms,
                            server_tick: zone.current_tick(),
                        })
                        .await;
                }
                ClientMessage::Hello { .. } | ClientMessage::Login { .. } => {
                    let _ = outbound_tx
                        .send(ServerMessage::error(
                            ErrorCode::BadMessage,
                            "duplicate Hello or Login in InWorld state",
                        ))
                        .await;
                }
            },
        }
    }

    // Cleanup on disconnect.
    if let ConnectionState::InWorld(record) = state {
        zone.leave(record.entity_id, despawn_reason).await;
        sessions.remove_session(session_id).await;
        info!(
            session_id,
            entity_id = record.entity_id,
            name = %record.name,
            ?despawn_reason,
            "player disconnected"
        );
    } else {
        info!(session_id, %peer_addr, "connection closed");
    }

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
}
