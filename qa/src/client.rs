//! Async headless TCP client for black-box testing against `aethervale-server`.

use crate::protocol::{
    encode_client_message, encode_frame, ClientMessage, ServerMessage, Vec3, MAX_FRAME_LEN,
    MIN_FRAME_LEN, PROTOCOL_VERSION, SERVER_TICK_RATE,
};
use std::time::Duration;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::TcpStream;
use tokio::time::{timeout, Instant};

#[derive(Debug, Clone)]
pub struct SessionInfo {
    pub entity_id: u64,
    pub zone_id: u32,
    pub server_tick: u64,
    pub position: Vec3,
    pub yaw: f32,
}

pub struct HeadlessClient {
    stream: TcpStream,
    next_seq: u32,
}

impl HeadlessClient {
    pub async fn connect(addr: &str) -> Result<Self, String> {
        let stream = timeout(Duration::from_secs(5), TcpStream::connect(addr))
            .await
            .map_err(|_| format!("timed out connecting to {addr}"))?
            .map_err(|e| format!("failed to connect to {addr}: {e}"))?;
        stream
            .set_nodelay(true)
            .map_err(|e| format!("failed to set TCP_NODELAY: {e}"))?;
        Ok(Self {
            stream,
            next_seq: 1,
        })
    }

    /// Send arbitrary raw bytes on the TCP stream (for negative framing tests).
    pub async fn send_raw_bytes(&mut self, bytes: &[u8]) -> Result<(), String> {
        self.stream
            .write_all(bytes)
            .await
            .map_err(|e| format!("write_all failed: {e}"))
    }

    /// Send a length-prefixed frame with an arbitrary payload (for malformed UTF-8 / JSON tests).
    pub async fn send_raw_payload(&mut self, payload: &[u8]) -> Result<(), String> {
        let frame = encode_frame(payload)?;
        self.send_raw_bytes(&frame).await
    }

    /// Send a typed `ClientMessage`.
    pub async fn send(&mut self, msg: &ClientMessage) -> Result<(), String> {
        let frame = encode_client_message(msg)?;
        self.send_raw_bytes(&frame).await
    }

    /// Send a `MoveInput` with an automatically incremented sequence number, returning the `seq` used.
    pub async fn send_move(
        &mut self,
        forward: i8,
        strafe: i8,
        turn: i8,
        yaw: f32,
        run: bool,
    ) -> Result<u32, String> {
        let seq = self.next_seq;
        self.next_seq += 1;
        self.send(&ClientMessage::MoveInput {
            seq,
            forward,
            strafe,
            turn,
            yaw,
            run,
        })
        .await?;
        Ok(seq)
    }

    /// Read one `ServerMessage` within `wait`, returning `Ok(None)` on clean EOF/reset.
    pub async fn recv(&mut self, wait: Duration) -> Result<Option<ServerMessage>, String> {
        let mut header = [0u8; 4];
        let read_res = timeout(wait, self.stream.read_exact(&mut header)).await;
        match read_res {
            Err(_) => Err(format!("timed out waiting for server frame after {wait:?}")),
            Ok(Err(e))
                if matches!(
                    e.kind(),
                    std::io::ErrorKind::UnexpectedEof
                        | std::io::ErrorKind::ConnectionReset
                        | std::io::ErrorKind::BrokenPipe
                ) =>
            {
                Ok(None)
            }
            Ok(Err(e)) => Err(format!("socket read error: {e}")),
            Ok(Ok(_)) => {
                let len = u32::from_be_bytes(header) as usize;
                if !(MIN_FRAME_LEN..=MAX_FRAME_LEN).contains(&len) {
                    return Err(format!("server sent out-of-range frame length {len}"));
                }
                let mut payload = vec![0u8; len];
                timeout(wait, self.stream.read_exact(&mut payload))
                    .await
                    .map_err(|_| "timed out reading frame payload".to_string())?
                    .map_err(|e| format!("failed reading frame payload: {e}"))?;
                let msg: ServerMessage = serde_json::from_slice(&payload).map_err(|e| {
                    format!(
                        "invalid server JSON ({e}): {}",
                        String::from_utf8_lossy(&payload)
                    )
                })?;
                Ok(Some(msg))
            }
        }
    }

    /// Read messages until `pred` returns `Some(T)` or `wait` expires.
    pub async fn recv_until<T, F>(&mut self, wait: Duration, mut pred: F) -> Result<T, String>
    where
        F: FnMut(ServerMessage) -> Option<T>,
    {
        let deadline = Instant::now() + wait;
        loop {
            let remaining = deadline.saturating_duration_since(Instant::now());
            if remaining.is_zero() {
                return Err(format!(
                    "timed out after {wait:?} waiting for matching message"
                ));
            }
            match self.recv(remaining).await? {
                None => return Err("connection closed before matching message arrived".into()),
                Some(msg) => {
                    if let Some(found) = pred(msg) {
                        return Ok(found);
                    }
                }
            }
        }
    }

    /// Assert that the server closes the connection within `wait` (ignoring an optional final `Error` frame).
    pub async fn expect_closed(&mut self, wait: Duration) -> Result<Vec<ServerMessage>, String> {
        let deadline = Instant::now() + wait;
        let mut seen = Vec::new();
        loop {
            let remaining = deadline.saturating_duration_since(Instant::now());
            if remaining.is_zero() {
                return Err(format!(
                    "expected server to close connection within {wait:?}, still open (seen: {seen:?})"
                ));
            }
            match self.recv(remaining).await {
                Ok(None) => return Ok(seen),
                Ok(Some(msg)) => seen.push(msg),
                Err(e) => return Err(e),
            }
        }
    }

    /// Perform the standard v0.1 `Hello` -> `HelloAck` handshake.
    pub async fn handshake(&mut self) -> Result<(), String> {
        self.send(&ClientMessage::Hello {
            protocol_version: PROTOCOL_VERSION,
            client_version: "0.1.0-qa".into(),
        })
        .await?;
        let msg = self
            .recv(Duration::from_secs(3))
            .await?
            .ok_or_else(|| "server closed connection during handshake".to_string())?;
        match msg {
            ServerMessage::HelloAck {
                protocol_version,
                server_tick_rate,
            } => {
                if protocol_version != PROTOCOL_VERSION {
                    return Err(format!(
                        "expected protocol_version {PROTOCOL_VERSION}, got {protocol_version}"
                    ));
                }
                if server_tick_rate != SERVER_TICK_RATE {
                    return Err(format!(
                        "expected server_tick_rate {SERVER_TICK_RATE}, got {server_tick_rate}"
                    ));
                }
                Ok(())
            }
            other => Err(format!("expected HelloAck, got {other:?}")),
        }
    }

    /// Perform `Login` -> `LoginOk`.
    pub async fn login(&mut self, name: &str) -> Result<SessionInfo, String> {
        self.send(&ClientMessage::Login {
            name: name.to_string(),
        })
        .await?;
        let msg = self
            .recv(Duration::from_secs(3))
            .await?
            .ok_or_else(|| "server closed connection during login".to_string())?;
        match msg {
            ServerMessage::LoginOk {
                entity_id,
                zone_id,
                server_tick,
                position,
                yaw,
            } => Ok(SessionInfo {
                entity_id,
                zone_id,
                server_tick,
                position,
                yaw,
            }),
            other => Err(format!("expected LoginOk for '{name}', got {other:?}")),
        }
    }

    /// Convenience: connect, handshake, and login.
    pub async fn connect_and_login(addr: &str, name: &str) -> Result<(Self, SessionInfo), String> {
        let mut client = Self::connect(addr).await?;
        client.handshake().await?;
        let info = client.login(name).await?;
        Ok((client, info))
    }

    /// Send a `Ping` and verify the matching `Pong` arrives.
    pub async fn ping(&mut self, nonce: u64, client_time_ms: u64) -> Result<u64, String> {
        self.send(&ClientMessage::Ping {
            nonce,
            client_time_ms,
        })
        .await?;
        self.recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::Pong {
                nonce: n,
                client_time_ms: ts,
                server_tick,
            } if n == nonce && ts == client_time_ms => Some(server_tick),
            _ => None,
        })
        .await
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tokio::net::TcpListener;

    #[tokio::test]
    async fn headless_client_handles_split_tcp_frames_and_eof() {
        let listener = TcpListener::bind("127.0.0.1:0").await.expect("bind");
        let addr = listener.local_addr().expect("addr").to_string();

        let server_task = tokio::spawn(async move {
            let (mut sock, _) = listener.accept().await.expect("accept");
            // Read Hello frame
            let mut hdr = [0u8; 4];
            sock.read_exact(&mut hdr).await.expect("hdr");
            let len = u32::from_be_bytes(hdr) as usize;
            let mut body = vec![0u8; len];
            sock.read_exact(&mut body).await.expect("body");
            let hello: ClientMessage = serde_json::from_slice(&body).expect("parse Hello");
            assert!(matches!(
                hello,
                ClientMessage::Hello {
                    protocol_version: 1,
                    ..
                }
            ));

            // Send HelloAck split across two writes to test reassembly
            let ack = serde_json::to_vec(&ServerMessage::HelloAck {
                protocol_version: PROTOCOL_VERSION,
                server_tick_rate: SERVER_TICK_RATE,
            })
            .expect("serialize HelloAck");
            let frame = encode_frame(&ack).expect("frame");
            sock.write_all(&frame[..6]).await.expect("part1");
            tokio::time::sleep(Duration::from_millis(10)).await;
            sock.write_all(&frame[6..]).await.expect("part2");
            // Then close cleanly
            sock.shutdown().await.expect("shutdown");
        });

        let mut client = HeadlessClient::connect(&addr).await.expect("connect");
        client.handshake().await.expect("handshake");
        let seen = client
            .expect_closed(Duration::from_secs(2))
            .await
            .expect("expect closed");
        assert!(seen.is_empty());
        server_task.await.expect("server join");
    }
}
