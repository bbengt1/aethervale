//! Liveness and takeover signaling for gateway connections.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use tokio::sync::watch;

pub struct SessionConnection {
    draining: AtomicBool,
    superseded: watch::Sender<bool>,
    released: watch::Sender<u64>,
    #[cfg(unix)]
    socket: Mutex<Option<std::net::TcpStream>>,
}

impl Default for SessionConnection {
    fn default() -> Self {
        Self::new()
    }
}

impl SessionConnection {
    pub fn new() -> Self {
        Self {
            draining: AtomicBool::new(false),
            superseded: watch::channel(false).0,
            released: watch::channel(0).0,
            #[cfg(unix)]
            socket: Mutex::new(None),
        }
    }

    pub fn from_stream(stream: &tokio::net::TcpStream) -> Self {
        let connection = Self::new();
        #[cfg(unix)]
        {
            use std::os::fd::AsFd;
            match stream.as_fd().try_clone_to_owned() {
                Ok(fd) => {
                    *connection
                        .socket
                        .lock()
                        .expect("connection socket mutex poisoned") =
                        Some(std::net::TcpStream::from(fd));
                }
                Err(err) => {
                    tracing::warn!(error = %err, "could not duplicate socket for liveness checks");
                }
            }
        }
        #[cfg(not(unix))]
        let _ = stream;
        connection
    }

    pub fn mark_draining(&self) {
        self.draining.store(true, Ordering::SeqCst);
    }

    pub fn supersede(&self) {
        self.mark_draining();
        self.superseded.send_replace(true);
    }

    pub async fn wait_superseded(&self) {
        let mut rx = self.superseded.subscribe();
        let _ = rx.wait_for(|superseded| *superseded).await;
    }

    pub fn is_superseded(&self) -> bool {
        *self.superseded.borrow()
    }

    /// A live session has a connected peer socket and has not started draining.
    pub fn is_live(&self) -> bool {
        !self.draining.load(Ordering::SeqCst) && !self.peer_closed()
    }

    #[cfg(unix)]
    fn peer_closed(&self) -> bool {
        let guard = self
            .socket
            .lock()
            .expect("connection socket mutex poisoned");
        let Some(socket) = guard.as_ref() else {
            return false;
        };
        #[cfg(target_os = "linux")]
        {
            use std::os::fd::AsRawFd;

            #[repr(C)]
            struct PollFd {
                fd: std::ffi::c_int,
                events: std::ffi::c_short,
                revents: std::ffi::c_short,
            }
            extern "C" {
                fn poll(
                    fds: *mut PollFd,
                    nfds: std::ffi::c_ulong,
                    timeout: std::ffi::c_int,
                ) -> std::ffi::c_int;
            }
            const POLLERR: i16 = 0x0008;
            const POLLHUP: i16 = 0x0010;
            const POLLNVAL: i16 = 0x0020;
            const POLLRDHUP: i16 = 0x2000;

            let mut pfd = PollFd {
                fd: socket.as_raw_fd(),
                events: POLLRDHUP,
                revents: 0,
            };
            // SAFETY: pfd is one initialized pollfd, valid for this nonblocking
            // call, and socket keeps the descriptor open.
            let result = unsafe { poll(&mut pfd, 1, 0) };
            result > 0 && (pfd.revents & (POLLRDHUP | POLLERR | POLLHUP | POLLNVAL)) != 0
        }
        #[cfg(not(target_os = "linux"))]
        {
            let mut byte = [0u8; 1];
            match socket.peek(&mut byte) {
                Ok(0) => true,
                Ok(_) => false,
                Err(err) => !matches!(
                    err.kind(),
                    std::io::ErrorKind::WouldBlock | std::io::ErrorKind::Interrupted
                ),
            }
        }
    }

    #[cfg(not(unix))]
    fn peer_closed(&self) -> bool {
        false
    }

    pub(super) fn notify_released(&self) {
        self.released
            .send_modify(|generation| *generation = generation.wrapping_add(1));
    }

    pub(super) fn subscribe_released(&self) -> watch::Receiver<u64> {
        self.released.subscribe()
    }

    /// Drops the duplicate descriptor so the original connection can close fully.
    pub fn close_probe(&self) {
        #[cfg(unix)]
        {
            self.socket
                .lock()
                .expect("connection socket mutex poisoned")
                .take();
        }
    }
}

pub struct StaleSession {
    pub connection: Arc<SessionConnection>,
    pub released: watch::Receiver<u64>,
}
