use super::super::*;
use super::{recv_frame, send_frame, FailingSaveStore, SaveGate};
use crate::persistence::{AccountStore, SqliteStore};
use crate::session::InMemorySessionStore;
use std::sync::atomic::{AtomicBool, Ordering};

const QUICK: Duration = Duration::from_secs(1);

struct Fixture {
    addr: SocketAddr,
    account_id: i64,
    first: i64,
    second: i64,
    sqlite: Arc<SqliteStore>,
    fail: Arc<AtomicBool>,
    gate: Arc<SaveGate>,
    zone: ZoneHandle,
    sessions: Arc<InMemorySessionStore>,
    shutdown: watch::Sender<bool>,
    gateway_task: tokio::task::JoinHandle<()>,
    zone_task: tokio::task::JoinHandle<()>,
}

impl Fixture {
    async fn new() -> Self {
        Self::with_proxy(None).await
    }

    async fn with_proxy(fail_next_join: Option<Arc<AtomicBool>>) -> Self {
        let sqlite = Arc::new(SqliteStore::open(":memory:").unwrap());
        let password = crate::auth::hash_password(
            "Password123!".to_string(),
            crate::config::Argon2Profile::Fast,
        )
        .await
        .unwrap();
        let account = sqlite
            .register_account(
                "reconnect@test.invalid".into(),
                "reconnect@test.invalid".into(),
                password,
            )
            .await
            .unwrap();
        let mut ids = Vec::new();
        for name in ["ReconnectOne", "ReconnectTwo"] {
            let ch = sqlite
                .create_character(
                    account.id,
                    name.into(),
                    CharacterClass::Warrior,
                    crate::protocol::CharacterAppearance::default(),
                )
                .await
                .unwrap();
            ids.push(ch.character_id);
        }
        let fail = Arc::new(AtomicBool::new(false));
        let gate = Arc::new(SaveGate::default());
        let store: Arc<dyn CharacterStore> = Arc::new(FailingSaveStore {
            inner: Arc::clone(&sqlite),
            fail_saves: Arc::clone(&fail),
            gate: Some(Arc::clone(&gate)),
        });
        let (shutdown, rx) = watch::channel(false);
        let (zone, zone_task) = crate::zone::spawn_zone_manager(
            1.0,
            crate::config::WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 12.0,
            },
            Arc::clone(&store),
            rx.clone(),
        );
        let zone = match fail_next_join {
            Some(flag) => zone.with_join_failure_proxy(flag),
            None => zone,
        };
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = listener.local_addr().unwrap();
        let sessions = Arc::new(InMemorySessionStore::new(16));
        let gateway_task = tokio::spawn(run_gateway(
            listener,
            Arc::new(ServerConfig {
                argon2_profile: crate::config::Argon2Profile::Fast,
                auth_rate_limit: 0,
                ..Default::default()
            }),
            Arc::clone(&sqlite) as Arc<dyn AccountStore>,
            store,
            Arc::clone(&sessions),
            zone.clone(),
            rx,
        ));
        Self {
            addr,
            account_id: account.id,
            first: ids[0],
            second: ids[1],
            sqlite,
            fail,
            gate,
            zone,
            sessions,
            shutdown,
            gateway_task,
            zone_task,
        }
    }

    async fn login(&self) -> (TcpStream, ServerMessage) {
        let mut stream = TcpStream::connect(self.addr).await.unwrap();
        send_frame(
            &mut stream,
            &ClientMessage::Hello {
                protocol_version: PROTOCOL_VERSION,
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
                email: "reconnect@test.invalid".into(),
                password: "Password123!".into(),
            },
        )
        .await;
        let reply = tokio::time::timeout(QUICK, recv_frame(&mut stream))
            .await
            .expect("login must respond without waiting for the final save");
        (stream, reply)
    }

    async fn logged_in(&self) -> TcpStream {
        let (stream, reply) = self.login().await;
        assert!(
            matches!(reply, ServerMessage::AuthOk { .. }),
            "expected successful first login attempt, got {reply:?}"
        );
        stream
    }

    async fn playing(&self) -> TcpStream {
        let mut stream = self.logged_in().await;
        enter(&mut stream, self.first).await;
        stream
    }

    async fn wait_until(&self, predicate: impl Fn(&SaveGate) -> bool) {
        tokio::time::timeout(QUICK, async {
            while !predicate(&self.gate) {
                tokio::time::sleep(Duration::from_millis(5)).await;
            }
        })
        .await
        .expect("timed out waiting for save state");
    }

    async fn finish(self) {
        self.gate.open();
        self.fail.store(false, Ordering::SeqCst);
        let _ = self.shutdown.send(true);
        let _ = self.gateway_task.await;
        let _ = tokio::time::timeout(Duration::from_secs(2), self.zone_task).await;
    }
}

fn reset(stream: TcpStream) {
    stream.set_zero_linger().unwrap();
    drop(stream);
}

async fn wait_enter(stream: &mut TcpStream) -> ServerMessage {
    loop {
        let msg = tokio::time::timeout(Duration::from_secs(5), recv_frame(stream))
            .await
            .expect("enter world response timed out");
        if matches!(
            msg,
            ServerMessage::LoginOk { .. } | ServerMessage::CharacterActionReject { .. }
        ) {
            return msg;
        }
    }
}

async fn assert_entered(stream: &mut TcpStream, expected: i64) {
    match wait_enter(stream).await {
        ServerMessage::LoginOk { character_id, .. } if character_id == expected => {}
        other => panic!("expected character {expected} to enter world, got {other:?}"),
    }
}

async fn enter(stream: &mut TcpStream, character_id: i64) {
    send_frame(stream, &ClientMessage::CharacterEnterWorld { character_id }).await;
    assert_entered(stream, character_id).await;
}

async fn assert_no_message(stream: &mut TcpStream, duration: Duration) {
    // Read the length first; cancellation is harmless here because the test
    // expects no bytes at all.
    assert!(
        tokio::time::timeout(duration, recv_frame(stream))
            .await
            .is_err(),
        "the same character must not enter while its final save is pending"
    );
}

async fn return_to_select(stream: &mut TcpStream) {
    send_frame(stream, &ClientMessage::ReturnToCharacterSelect).await;
    tokio::time::timeout(QUICK, async {
        loop {
            if matches!(
                recv_frame(stream).await,
                ServerMessage::ReturnedToCharacterSelect { .. }
            ) {
                break;
            }
        }
    })
    .await
    .expect("return to character select must not wait for the final save");
}

#[tokio::test]
async fn login_after_reset_succeeds_immediately_and_enter_waits_for_commit() {
    let f = Fixture::new().await;
    let old = f.playing().await;
    f.gate.block(f.first);
    reset(old);

    let mut new = f.logged_in().await;
    f.wait_until(|g| g.started.load(Ordering::SeqCst) == 1)
        .await;
    assert_eq!(
        f.zone.ensure_save_barrier_cleared(f.first).await,
        Err("character final save in flight")
    );

    send_frame(
        &mut new,
        &ClientMessage::CharacterEnterWorld {
            character_id: f.first,
        },
    )
    .await;
    assert_no_message(&mut new, Duration::from_millis(200)).await;
    let before = f
        .sqlite
        .load_owned_character(f.account_id, f.first)
        .await
        .unwrap()
        .unwrap();
    assert_ne!(before.gold, 777);

    f.gate.open();
    assert_entered(&mut new, f.first).await;
    let saved = f
        .sqlite
        .load_owned_character(f.account_id, f.first)
        .await
        .unwrap()
        .unwrap();
    assert_eq!(saved.gold, 777);
    assert_eq!(f.gate.completed.load(Ordering::SeqCst), 1);
    return_to_select(&mut new).await;
    assert!(
        wait_for_save_barrier(&f.zone, f.first, QUICK, Duration::from_millis(5),)
            .await
            .is_ok()
    );
    f.finish().await;
}

#[tokio::test]
async fn login_while_final_save_is_stuck_gets_character_saving_after_3s() {
    let f = Fixture::new().await;
    let old = f.playing().await;
    f.gate.block(f.first);
    reset(old);
    let mut new = f.logged_in().await;

    let started = Instant::now();
    send_frame(
        &mut new,
        &ClientMessage::CharacterEnterWorld {
            character_id: f.first,
        },
    )
    .await;
    let reply = wait_enter(&mut new).await;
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
        elapsed >= Duration::from_millis(2_900) && elapsed < Duration::from_secs(5),
        "unexpected wait {elapsed:?}"
    );
    assert_eq!(f.gate.started.load(Ordering::SeqCst), 1);
    assert_eq!(f.gate.completed.load(Ordering::SeqCst), 0);

    f.gate.open();
    enter(&mut new, f.first).await;
    f.finish().await;
}

#[tokio::test]
async fn duplicate_login_rejected_only_for_live_session_not_draining_save() {
    let f = Fixture::new().await;
    let mut live = f.playing().await;

    let (second, reply) = f.login().await;
    assert_eq!(
        reply,
        ServerMessage::AuthReject {
            reason: AuthRejectReason::AccountAlreadyLoggedIn,
        }
    );
    drop(second);

    // The rejected login must leave the live connection usable.
    send_frame(
        &mut live,
        &ClientMessage::Ping {
            nonce: 1,
            client_time_ms: 1,
        },
    )
    .await;
    loop {
        let msg = tokio::time::timeout(QUICK, recv_frame(&mut live))
            .await
            .unwrap();
        if matches!(msg, ServerMessage::Pong { .. }) {
            break;
        }
    }

    f.gate.block(f.first);
    reset(live);
    let mut replacement = f.logged_in().await;
    f.wait_until(|g| g.started.load(Ordering::SeqCst) == 1)
        .await;
    assert_eq!(f.gate.completed.load(Ordering::SeqCst), 0);

    // Another character on the same account can enter without waiting.
    let started = Instant::now();
    enter(&mut replacement, f.second).await;
    assert!(started.elapsed() < QUICK);

    // The replacement is now live, so it still rejects a further duplicate.
    let (_third, reply) = f.login().await;
    assert_eq!(
        reply,
        ServerMessage::AuthReject {
            reason: AuthRejectReason::AccountAlreadyLoggedIn,
        }
    );
    f.finish().await;
}

#[tokio::test]
async fn login_supersedes_closed_connection_still_waiting_for_save_barrier() {
    let f = Fixture::new().await;
    let mut old = f.playing().await;
    f.gate.block(f.first);
    return_to_select(&mut old).await;

    // Return to select leaves the account connected and live.
    let (_duplicate, reply) = f.login().await;
    assert_eq!(
        reply,
        ServerMessage::AuthReject {
            reason: AuthRejectReason::AccountAlreadyLoggedIn,
        }
    );

    send_frame(
        &mut old,
        &ClientMessage::CharacterEnterWorld {
            character_id: f.first,
        },
    )
    .await;
    assert_no_message(&mut old, Duration::from_millis(100)).await;
    reset(old);

    let mut new = f.logged_in().await;
    enter(&mut new, f.second).await;
    // Late cleanup of the superseded connection must not release the new session.
    tokio::time::sleep(Duration::from_millis(50)).await;
    assert_eq!(
        f.sessions
            .authenticate_account(f.sessions.next_session_id(), f.account_id)
            .await,
        Err(AuthRejectReason::AccountAlreadyLoggedIn)
    );
    f.finish().await;
}

#[tokio::test]
async fn relog_after_stale_final_save_enters_with_newer_stored_state() {
    let f = Fixture::new().await;
    let mut stream = f.playing().await;

    // Simulate another committed writer advancing the stored character.
    f.sqlite.test_sql(&format!(
        "UPDATE characters SET gold = 250, save_seq = save_seq + 1 WHERE id = {};",
        f.first
    ));

    // Return to character select saves the old in-memory session, which loses
    // the compare-and-swap against the newer stored character.
    return_to_select(&mut stream).await;
    send_frame(
        &mut stream,
        &ClientMessage::CharacterEnterWorld {
            character_id: f.first,
        },
    )
    .await;

    let mut entered = false;
    let mut gold = None;
    tokio::time::timeout(QUICK, async {
        while !(entered && gold.is_some()) {
            match recv_frame(&mut stream).await {
                ServerMessage::CharacterActionReject { .. } => {
                    panic!("relog after discarded stale save must not be rejected")
                }
                ServerMessage::LoginOk { character_id, .. } => {
                    assert_eq!(character_id, f.first);
                    entered = true;
                }
                ServerMessage::InventorySync { gold: g, .. } => gold = Some(g),
                _ => {}
            }
        }
    })
    .await
    .expect("character must enter immediately after stale final save");
    assert_eq!(gold, Some(250));
    assert_eq!(
        f.zone.ensure_save_barrier_cleared(f.first).await,
        Err("character still active in zone")
    );

    // Saving the new session must continue from the stored version.
    return_to_select(&mut stream).await;
    wait_for_save_barrier(&f.zone, f.first, QUICK, Duration::from_millis(5))
        .await
        .unwrap();
    assert_eq!(
        f.sqlite
            .load_owned_character(f.account_id, f.first)
            .await
            .unwrap()
            .unwrap()
            .gold,
        250
    );
    f.finish().await;
}

#[tokio::test]
async fn failed_background_save_keeps_barrier_until_retry_commits() {
    let f = Fixture::new().await;
    let old = f.playing().await;
    f.gate.block(f.first);
    f.fail.store(true, Ordering::SeqCst);
    reset(old);
    let mut new = f.logged_in().await;
    f.gate.open();
    f.wait_until(|g| g.completed.load(Ordering::SeqCst) == 1)
        .await;
    tokio::time::sleep(Duration::from_millis(20)).await;
    assert!(f.zone.ensure_save_barrier_cleared(f.first).await.is_err());

    f.fail.store(false, Ordering::SeqCst);
    enter(&mut new, f.first).await;
    f.finish().await;
}

#[cfg(unix)]
#[tokio::test]
async fn account_claim_distinguishes_live_draining_and_closed_connections() {
    let sessions = InMemorySessionStore::new(16);
    let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
    let client = TcpStream::connect(listener.local_addr().unwrap())
        .await
        .unwrap();
    let (server, _) = listener.accept().await.unwrap();
    let connection = Arc::new(SessionConnection::from_stream(&server));
    sessions.attach_connection(1, Arc::clone(&connection)).await;
    assert!(matches!(
        sessions.claim_account(1, 10).await,
        AccountClaim::Claimed
    ));
    assert!(matches!(
        sessions.claim_account(2, 10).await,
        AccountClaim::Rejected
    ));

    connection.mark_draining();
    let AccountClaim::Stale(mut stale) = sessions.claim_account(2, 10).await else {
        panic!("a draining session must not reject a new login");
    };
    sessions.remove_session(1).await;
    stale.released.changed().await.unwrap();
    assert!(matches!(
        sessions.claim_account(2, 10).await,
        AccountClaim::Claimed
    ));
    // Repeated cleanup by the old session cannot remove its successor.
    sessions.remove_session(1).await;
    assert!(matches!(
        sessions.claim_account(3, 10).await,
        AccountClaim::Rejected
    ));

    let probe = SessionConnection::from_stream(&server);
    assert!(probe.is_live());
    reset(client);
    tokio::time::timeout(QUICK, async {
        while probe.is_live() {
            tokio::time::sleep(Duration::from_millis(5)).await;
        }
    })
    .await
    .expect("reset socket must be detected as disconnected");

    sessions.remove_session(2).await;
    sessions.attach_connection(4, Arc::new(probe)).await;
    sessions.authenticate_account(4, 10).await.unwrap();
    assert!(matches!(
        sessions.claim_account(5, 10).await,
        AccountClaim::Stale(_)
    ));
}

#[tokio::test]
async fn zone_join_failure_after_save_wait_rejects_and_keeps_character_select_session() {
    let fail_join = Arc::new(AtomicBool::new(false));
    let f = Fixture::with_proxy(Some(Arc::clone(&fail_join))).await;
    let mut stream = f.playing().await;

    f.gate.block(f.first);
    return_to_select(&mut stream).await;
    f.wait_until(|g| g.started.load(Ordering::SeqCst) == 1)
        .await;

    fail_join.store(true, Ordering::SeqCst);
    send_frame(
        &mut stream,
        &ClientMessage::CharacterEnterWorld {
            character_id: f.first,
        },
    )
    .await;
    assert_no_message(&mut stream, Duration::from_millis(150)).await;
    f.gate.open();

    let rejected = wait_enter(&mut stream).await;
    assert_eq!(
        rejected,
        ServerMessage::CharacterActionReject {
            action: CharacterAction::EnterWorld,
            reason: CharacterActionRejectReason::ZoneJoinFailed,
            retry_after_ms: None,
        }
    );
    assert_eq!(
        serde_json::to_value(&rejected).unwrap(),
        serde_json::json!({
            "type": "CharacterActionReject",
            "action": "enter_world",
            "reason": "zone_join_failed"
        })
    );
    assert!(!fail_join.load(Ordering::SeqCst));

    // No automatic retry enters the world.
    assert_no_message(&mut stream, Duration::from_millis(150)).await;
    assert_eq!(
        f.zone.ensure_save_barrier_cleared(f.first).await,
        Ok(()),
        "failed join must not leave a live entity"
    );

    // The same authenticated connection remains at character select.
    send_frame(&mut stream, &ClientMessage::CharacterList).await;
    let list = tokio::time::timeout(QUICK, recv_frame(&mut stream))
        .await
        .expect("character list response");
    assert!(
        matches!(list, ServerMessage::CharacterListOk { .. }),
        "expected character select session, got {list:?}"
    );
    send_frame(
        &mut stream,
        &ClientMessage::MoveInput {
            seq: 1,
            forward: 1,
            strafe: 0,
            turn: 0,
            yaw: 0.0,
            run: false,
        },
    )
    .await;
    let movement = tokio::time::timeout(QUICK, recv_frame(&mut stream))
        .await
        .expect("movement response");
    assert!(
        matches!(
            movement,
            ServerMessage::Error {
                code: crate::protocol::ErrorCode::NotLoggedIn,
                ..
            }
        ),
        "expected NotLoggedIn at character select, got {movement:?}"
    );

    // A manual retry on the same connection succeeds because the world slot
    // was released.
    enter(&mut stream, f.first).await;
    f.finish().await;
}

#[tokio::test]
async fn character_load_failure_rejects_and_keeps_character_select_session() {
    let f = Fixture::new().await;
    let mut stream = f.logged_in().await;

    f.sqlite
        .test_sql("ALTER TABLE character_inventory RENAME TO unavailable_character_inventory;");
    send_frame(
        &mut stream,
        &ClientMessage::CharacterEnterWorld {
            character_id: f.first,
        },
    )
    .await;

    let rejected = wait_enter(&mut stream).await;
    assert_eq!(
        rejected,
        ServerMessage::CharacterActionReject {
            action: CharacterAction::EnterWorld,
            reason: CharacterActionRejectReason::CharacterLoadFailed,
            retry_after_ms: None,
        }
    );
    assert_eq!(
        serde_json::to_value(&rejected).unwrap(),
        serde_json::json!({
            "type": "CharacterActionReject",
            "action": "enter_world",
            "reason": "character_load_failed"
        })
    );
    assert_no_message(&mut stream, Duration::from_millis(150)).await;
    f.sqlite
        .test_sql("ALTER TABLE unavailable_character_inventory RENAME TO character_inventory;");

    send_frame(&mut stream, &ClientMessage::CharacterList).await;
    let list = tokio::time::timeout(QUICK, recv_frame(&mut stream))
        .await
        .expect("character list response");
    assert!(
        matches!(list, ServerMessage::CharacterListOk { .. }),
        "expected character select session, got {list:?}"
    );

    // The player can manually enter with the same authenticated connection.
    enter(&mut stream, f.first).await;
    f.finish().await;
}
