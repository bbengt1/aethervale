//! Streaming client for the TTS sidecar (ADR-0021 §10) and validation of the
//! audio it returns. The sidecar encodes Opus; the server only checks framing
//! and forwards bytes. The contract is documented in `docs/AI-NPC-RUNBOOK.md`.

use crate::config::{AiNpcConfig, ApiKey, TtsCodec};
use crate::persistence::BoxFuture;
use crate::protocol::{
    NPC_VOICE_MAX_CHUNK_BYTES, NPC_VOICE_MAX_UTTERANCE_SECS, NPC_VOICE_OPUS_FRAME_MS,
    NPC_VOICE_SAMPLE_RATE,
};
use serde_json::{json, Value};
use tokio::sync::mpsc;

pub const TTS_CONTENT_TYPE: &str = "application/vnd.aethervale.tts-stream";
pub const TTS_CODEC_HEADER: &str = "x-aethervale-codec";
pub const TTS_SAMPLE_RATE_HEADER: &str = "x-aethervale-sample-rate";
/// Frame header: one flags byte and a u16 little-endian payload length.
pub const TTS_FRAME_HEADER_LEN: usize = 3;
pub const TTS_FLAG_FINAL: u8 = 1;

/// Samples (at 24 kHz) in one 20 ms Opus packet.
pub const OPUS_PACKET_SAMPLES: u32 = NPC_VOICE_SAMPLE_RATE / 1000 * NPC_VOICE_OPUS_FRAME_MS;
/// Samples allowed in one utterance.
pub const MAX_UTTERANCE_SAMPLES: u32 =
    (NPC_VOICE_MAX_UTTERANCE_SECS as u32) * NPC_VOICE_SAMPLE_RATE;
/// Bounds per-chunk overhead from a sidecar that sends tiny chunks.
pub const MAX_UTTERANCE_CHUNKS: u32 = 1000;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum TtsError {
    Unavailable(String),
    Failed(String),
}

fn failed(msg: &str) -> TtsError {
    TtsError::Failed(msg.to_string())
}

/// One chunk as delivered by the sidecar.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TtsChunk {
    pub audio: Vec<u8>,
    pub is_final: bool,
}

/// A speech backend. Dropping the returned future cancels the request.
pub trait TtsBackend: Send + Sync + 'static {
    /// Synthesizes `text` in the configured codec, sending chunks to `out`.
    fn synthesize(
        &self,
        text: String,
        out: mpsc::Sender<TtsChunk>,
    ) -> BoxFuture<'_, Result<(), TtsError>>;
}

/// Checks that an Opus packet is mono and 20 ms long (RFC 6716 §3.1).
fn check_opus_packet(p: &[u8]) -> Result<(), TtsError> {
    let toc = p[0];
    if toc & 0x04 != 0 {
        return Err(failed("stereo opus packet"));
    }
    let config = toc >> 3;
    // Frame duration in units of 2.5 ms.
    let frame: u32 = match config {
        0..=11 => [4, 8, 16, 24][usize::from(config & 3)],
        12..=15 => [4, 8][usize::from(config & 1)],
        _ => [1, 2, 4, 8][usize::from(config & 3)],
    };
    let frames = match toc & 3 {
        0 => 1,
        1 | 2 => 2,
        _ => u32::from(*p.get(1).ok_or_else(|| failed("short opus packet"))? & 0x3f),
    };
    if frame * frames != 8 {
        return Err(failed("opus packet is not 20 ms"));
    }
    Ok(())
}

/// Validates a chunk and cuts it so that at most `budget` samples remain.
/// Returns the number of samples kept. A chunk within budget is untouched.
pub fn validate_and_cap(
    codec: TtsCodec,
    audio: &mut Vec<u8>,
    budget: u32,
) -> Result<u32, TtsError> {
    if audio.is_empty() || audio.len() > NPC_VOICE_MAX_CHUNK_BYTES {
        return Err(failed("bad chunk length"));
    }
    match codec {
        TtsCodec::Pcm16 => {
            if audio.len() % 2 != 0 {
                return Err(failed("odd pcm16 length"));
            }
            let n = ((audio.len() / 2) as u32).min(budget);
            audio.truncate(n as usize * 2);
            Ok(n)
        }
        TtsCodec::Opus => {
            let (mut pos, mut kept, mut keep_len) = (0usize, 0u32, 0usize);
            while pos < audio.len() {
                let head = audio
                    .get(pos..pos + 2)
                    .ok_or_else(|| failed("truncated opus record"))?;
                let n = usize::from(u16::from_le_bytes([head[0], head[1]]));
                if n == 0 {
                    return Err(failed("empty opus record"));
                }
                let packet = audio
                    .get(pos + 2..pos + 2 + n)
                    .ok_or_else(|| failed("truncated opus record"))?;
                check_opus_packet(packet)?;
                pos += 2 + n;
                if kept + OPUS_PACKET_SAMPLES <= budget {
                    kept += OPUS_PACKET_SAMPLES;
                    keep_len = pos;
                }
            }
            audio.truncate(keep_len);
            Ok(kept)
        }
    }
}

/// Most bytes [`FrameParser`] ever buffers: one maximal frame.
pub const MAX_PARSER_BUFFER: usize = TTS_FRAME_HEADER_LEN + NPC_VOICE_MAX_CHUNK_BYTES;

/// Incremental parser for the sidecar's framed response body.
#[derive(Default)]
pub struct FrameParser {
    buf: Vec<u8>,
    pub done: bool,
    broken: Option<TtsError>,
}

impl FrameParser {
    /// Bytes currently held for an incomplete frame.
    pub fn buffered(&self) -> usize {
        self.buf.len()
    }

    /// Consumes input one frame at a time, so the buffer never exceeds
    /// [`MAX_PARSER_BUFFER`]. After an error the parser stays failed.
    pub fn feed(&mut self, bytes: &[u8]) -> Result<Vec<TtsChunk>, TtsError> {
        let mut out = Vec::new();
        self.feed_into(bytes, &mut out)?;
        Ok(out)
    }

    /// Like [`Self::feed`], but frames completed before an error stay in `out`.
    fn feed_into(&mut self, mut bytes: &[u8], out: &mut Vec<TtsChunk>) -> Result<(), TtsError> {
        if let Some(e) = &self.broken {
            return Err(e.clone());
        }
        while !self.done && !bytes.is_empty() {
            let mut want = TTS_FRAME_HEADER_LEN;
            if self.buf.len() >= TTS_FRAME_HEADER_LEN {
                want += self.declared_len()?;
            }
            let take = (want - self.buf.len()).min(bytes.len());
            if self.buf.len() + take > MAX_PARSER_BUFFER {
                return Err(self.fail("frame buffer overflow"));
            }
            self.buf.extend_from_slice(&bytes[..take]);
            bytes = &bytes[take..];
            if self.buf.len() < TTS_FRAME_HEADER_LEN {
                break;
            }
            // Reject a bad header before buffering any of its payload.
            let len = self.declared_len()?;
            if self.buf.len() == TTS_FRAME_HEADER_LEN + len {
                self.done = self.buf[0] & TTS_FLAG_FINAL != 0;
                out.push(TtsChunk {
                    audio: self.buf.split_off(TTS_FRAME_HEADER_LEN),
                    is_final: self.done,
                });
                self.buf.clear();
            }
        }
        Ok(())
    }

    fn declared_len(&mut self) -> Result<usize, TtsError> {
        let flags = self.buf[0];
        let len = usize::from(u16::from_le_bytes([self.buf[1], self.buf[2]]));
        if flags & !TTS_FLAG_FINAL != 0 {
            return Err(self.fail("unknown frame flags"));
        }
        if len == 0 || len > NPC_VOICE_MAX_CHUNK_BYTES {
            return Err(self.fail("bad frame length"));
        }
        Ok(len)
    }

    fn fail(&mut self, msg: &str) -> TtsError {
        self.buf = Vec::new();
        let e = failed(msg);
        self.broken = Some(e.clone());
        e
    }
}

/// Encodes one sidecar frame. Used by tests and stubs.
pub fn encode_tts_frame(audio: &[u8], is_final: bool) -> Vec<u8> {
    let mut f = Vec::with_capacity(TTS_FRAME_HEADER_LEN + audio.len());
    f.push(if is_final { TTS_FLAG_FINAL } else { 0 });
    f.extend_from_slice(&(audio.len() as u16).to_le_bytes());
    f.extend_from_slice(audio);
    f
}

/// Accepts a base URL, a `/v1` base, or the full `/v1/tts` URL.
pub fn tts_endpoint(url: &str) -> Result<String, String> {
    let parsed = reqwest::Url::parse(url).map_err(|e| format!("invalid TTS URL: {e}"))?;
    if parsed.scheme() != "http" && parsed.scheme() != "https" {
        return Err("TTS URL must use http or https".into());
    }
    let base = url.trim_end_matches('/');
    Ok(if base.ends_with("/v1/tts") {
        base.to_string()
    } else if base.ends_with("/v1") {
        format!("{base}/tts")
    } else {
        format!("{base}/v1/tts")
    })
}

pub fn request_body(text: &str, voice: &str, codec: TtsCodec) -> Value {
    json!({
        "text": text,
        "voice": voice,
        "codec": codec.as_str(),
        "sample_rate": NPC_VOICE_SAMPLE_RATE,
    })
}

pub struct HttpTtsClient {
    client: reqwest::Client,
    endpoint: String,
    voice: String,
    codec: TtsCodec,
    api_key: Option<ApiKey>,
}

impl HttpTtsClient {
    pub fn new(cfg: &AiNpcConfig) -> Result<Self, String> {
        let url = cfg
            .tts_url
            .as_deref()
            .ok_or("AETHERVALE_AI_NPC_TTS_URL is not set")?;
        let endpoint = tts_endpoint(url)?;
        let client = reqwest::Client::builder()
            .no_proxy()
            .redirect(reqwest::redirect::Policy::none())
            .connect_timeout(std::time::Duration::from_millis(cfg.tts_budget_ms))
            .build()
            .map_err(|e| format!("failed to build HTTP client: {e}"))?;
        Ok(Self {
            client,
            endpoint,
            voice: cfg.tts_voice.clone(),
            codec: cfg.tts_codec,
            api_key: cfg.api_key.clone().filter(|k| !k.0.is_empty()),
        })
    }

    async fn stream(&self, text: String, out: mpsc::Sender<TtsChunk>) -> Result<(), TtsError> {
        let mut req = self
            .client
            .post(&self.endpoint)
            .header("content-type", "application/json")
            .header("accept", TTS_CONTENT_TYPE)
            .body(request_body(&text, &self.voice, self.codec).to_string());
        if let Some(key) = &self.api_key {
            req = req.bearer_auth(&key.0);
        }
        let mut resp = req.send().await.map_err(|e| {
            if e.is_connect() {
                TtsError::Unavailable(e.without_url().to_string())
            } else {
                TtsError::Failed(e.without_url().to_string())
            }
        })?;
        if !resp.status().is_success() {
            return Err(TtsError::Failed(format!("HTTP {}", resp.status())));
        }
        let header = |name: &str| {
            resp.headers()
                .get(name)
                .and_then(|v| v.to_str().ok())
                .unwrap_or("")
                .trim()
                .to_ascii_lowercase()
        };
        if header("content-type").split(';').next().map(str::trim) != Some(TTS_CONTENT_TYPE) {
            return Err(failed("unexpected content type"));
        }
        if header(TTS_CODEC_HEADER) != self.codec.as_str() {
            return Err(failed("unexpected codec"));
        }
        if header(TTS_SAMPLE_RATE_HEADER).parse() != Ok(NPC_VOICE_SAMPLE_RATE) {
            return Err(failed("unexpected sample rate"));
        }
        let mut parser = FrameParser::default();
        while let Some(bytes) = resp
            .chunk()
            .await
            .map_err(|e| TtsError::Failed(e.without_url().to_string()))?
        {
            // Bounded slices keep the number of parsed frames per call small.
            for slice in bytes.chunks(MAX_PARSER_BUFFER) {
                let mut chunks = Vec::new();
                let parsed = parser.feed_into(slice, &mut chunks);
                for chunk in chunks {
                    if out.send(chunk).await.is_err() {
                        return Ok(());
                    }
                }
                parsed?;
            }
            if parser.done {
                return Ok(());
            }
        }
        Err(failed("stream ended before the final frame"))
    }
}

impl TtsBackend for HttpTtsClient {
    fn synthesize(
        &self,
        text: String,
        out: mpsc::Sender<TtsChunk>,
    ) -> BoxFuture<'_, Result<(), TtsError>> {
        Box::pin(self.stream(text, out))
    }
}

#[cfg(test)]
pub(crate) fn opus_records(count: usize, len: usize) -> Vec<u8> {
    let mut v = Vec::new();
    for i in 0..count {
        v.extend_from_slice(&(len as u16).to_le_bytes());
        v.push(0x78); // hybrid, 20 ms, mono, one frame
        v.extend(std::iter::repeat_n(i as u8, len - 1));
    }
    v
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn endpoint_and_body() {
        let want = "http://tts.example:8880/v1/tts";
        for u in [
            "http://tts.example:8880/",
            "http://tts.example:8880/v1",
            want,
        ] {
            assert_eq!(tts_endpoint(u).unwrap(), want);
        }
        assert!(tts_endpoint("ftp://tts.example").is_err());
        let b = request_body("hi", "af_heart", TtsCodec::Opus);
        assert_eq!(
            b,
            json!({"text":"hi","voice":"af_heart","codec":"opus","sample_rate":24000})
        );
    }

    #[test]
    fn parser_reassembles_and_rejects() {
        let mut s = encode_tts_frame(&[1, 2, 3, 4], false);
        s.extend(encode_tts_frame(&[5, 6], true));
        let mut p = FrameParser::default();
        let mut got = Vec::new();
        for b in s.chunks(1) {
            got.extend(p.feed(b).unwrap());
        }
        assert!(p.done);
        assert_eq!(got.len(), 2);
        assert_eq!(
            got[1],
            TtsChunk {
                audio: vec![5, 6],
                is_final: true
            }
        );
        for bad in [&[2u8, 2, 0][..], &[0, 0, 0], &[0, 0x01, 0x20]] {
            assert!(FrameParser::default().feed(bad).is_err());
        }
    }

    #[test]
    fn parser_buffer_is_bounded() {
        let frame = encode_tts_frame(&vec![7u8; NPC_VOICE_MAX_CHUNK_BYTES], false);
        assert_eq!(frame.len(), MAX_PARSER_BUFFER);
        let mut p = FrameParser::default();
        assert!(p.feed(&frame[..frame.len() - 1]).unwrap().is_empty());
        assert_eq!(p.buffered(), MAX_PARSER_BUFFER - 1);
        let mut rest = frame[frame.len() - 1..].to_vec();
        rest.extend(frame.repeat(8));
        rest.extend_from_slice(&frame[..10]);
        assert_eq!(p.feed(&rest).unwrap().len(), 9);
        assert_eq!(p.buffered(), 10);

        for len in [8193u16, u16::MAX] {
            let mut p = FrameParser::default();
            let mut bad = vec![0];
            bad.extend_from_slice(&len.to_le_bytes());
            bad.resize(100_000, 0);
            assert!(p.feed(&bad).is_err());
            assert_eq!(p.buffered(), 0);
            assert!(p.feed(&frame).is_err(), "parser must stay failed");
        }

        // Input after the final frame is not buffered.
        let mut p = FrameParser::default();
        let mut s = encode_tts_frame(&[1, 2], true);
        s.resize(100_000, 0);
        assert_eq!(p.feed(&s).unwrap().len(), 1);
        assert_eq!(p.buffered(), 0);
    }

    #[test]
    fn validation_and_cap() {
        let all = MAX_UTTERANCE_SAMPLES;
        assert_eq!(all, 480_000);
        let mut pcm = vec![0u8; 8192];
        assert_eq!(validate_and_cap(TtsCodec::Pcm16, &mut pcm, all), Ok(4096));
        assert_eq!(validate_and_cap(TtsCodec::Pcm16, &mut pcm, 100), Ok(100));
        assert_eq!(pcm.len(), 200);
        for mut bad in [vec![], vec![0u8; 3], vec![0u8; 8194]] {
            assert!(validate_and_cap(TtsCodec::Pcm16, &mut bad, all).is_err());
        }

        let orig = opus_records(10, 60);
        let mut o = orig.clone();
        assert_eq!(validate_and_cap(TtsCodec::Opus, &mut o, all), Ok(4800));
        assert_eq!(o, orig);
        assert_eq!(validate_and_cap(TtsCodec::Opus, &mut o, 960), Ok(960));
        assert_eq!(o, orig[..124]);
        for mut bad in [
            vec![0, 0],
            vec![3, 0, 0x78],
            vec![1],
            vec![1, 0, 0x7c], // stereo
            vec![1, 0, 0x70], // 10 ms
        ] {
            assert!(validate_and_cap(TtsCodec::Opus, &mut bad, all).is_err());
        }
    }
}
