//! Streaming client for an OpenAI-compatible `/v1/chat/completions` endpoint
//! (Ollama or llama.cpp `llama-server`).

use super::prompt::ChatMessage;
use crate::config::{AiNpcConfig, ApiKey};
use crate::persistence::BoxFuture;
use serde_json::{json, Value};
use tokio::sync::oneshot;

pub const TEMPERATURE: f64 = 0.7;
pub const MAX_OUTPUT_TOKENS: u32 = 80;
/// Upper bound on bytes read from one streamed response.
const MAX_RESPONSE_BYTES: usize = 256 * 1024;
/// Upper bound on accumulated reply text; the sanitizer trims far below this.
const MAX_TEXT_BYTES: usize = 8 * 1024;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum LlmError {
    /// The host could not be reached (asleep, off the LAN, refused).
    Unavailable(String),
    /// The host answered with an error or an unusable response.
    Failed(String),
}

/// A text-only model backend. Dropping the returned future cancels the request.
pub trait LlmBackend: Send + Sync + 'static {
    /// Generates one reply. `first_token` must be signalled when the first
    /// content arrives.
    fn generate(
        &self,
        messages: Vec<ChatMessage>,
        first_token: oneshot::Sender<()>,
    ) -> BoxFuture<'_, Result<String, LlmError>>;
}

pub struct HttpLlmClient {
    client: reqwest::Client,
    endpoint: String,
    model: String,
    api_key: Option<ApiKey>,
    disable_thinking: bool,
}

/// Accepts a base URL, a `/v1` base, or the full completions URL.
pub fn completions_endpoint(url: &str) -> Result<String, String> {
    let parsed = reqwest::Url::parse(url).map_err(|e| format!("invalid AI NPC URL: {e}"))?;
    if parsed.scheme() != "http" && parsed.scheme() != "https" {
        return Err("AI NPC URL must use http or https".into());
    }
    let base = url.trim_end_matches('/');
    Ok(if base.ends_with("/chat/completions") {
        base.to_string()
    } else if base.ends_with("/v1") {
        format!("{base}/chat/completions")
    } else {
        format!("{base}/v1/chat/completions")
    })
}

/// Builds the request body. Never includes `tools` or function-calling fields.
pub fn request_body(model: &str, messages: &[ChatMessage], disable_thinking: bool) -> Value {
    let mut body = json!({
        "model": model,
        "messages": messages,
        "stream": true,
        "temperature": TEMPERATURE,
        "max_tokens": MAX_OUTPUT_TOKENS,
    });
    if disable_thinking {
        // Ollama's OpenAI-compatible switch and llama.cpp's template kwarg.
        body["reasoning_effort"] = json!("none");
        body["chat_template_kwargs"] = json!({ "enable_thinking": false });
    }
    body
}

impl HttpLlmClient {
    pub fn new(cfg: &AiNpcConfig) -> Result<Self, String> {
        let url = cfg
            .url
            .as_deref()
            .ok_or("AETHERVALE_AI_NPC_URL is not set")?;
        let endpoint = completions_endpoint(url)?;
        let client = reqwest::Client::builder()
            .no_proxy()
            .redirect(reqwest::redirect::Policy::none())
            .connect_timeout(std::time::Duration::from_millis(cfg.first_token_timeout_ms))
            .build()
            .map_err(|e| format!("failed to build HTTP client: {e}"))?;
        Ok(Self {
            client,
            endpoint,
            model: cfg.model.clone(),
            api_key: cfg.api_key.clone().filter(|k| !k.0.is_empty()),
            disable_thinking: cfg.should_disable_thinking(),
        })
    }

    async fn stream(
        &self,
        messages: Vec<ChatMessage>,
        first_token: oneshot::Sender<()>,
    ) -> Result<String, LlmError> {
        let body = request_body(&self.model, &messages, self.disable_thinking).to_string();
        let mut req = self
            .client
            .post(&self.endpoint)
            .header("content-type", "application/json")
            .header("accept", "text/event-stream")
            .body(body);
        if let Some(key) = &self.api_key {
            req = req.bearer_auth(&key.0);
        }
        let mut resp = req.send().await.map_err(|e| {
            if e.is_connect() {
                LlmError::Unavailable(e.without_url().to_string())
            } else {
                LlmError::Failed(e.without_url().to_string())
            }
        })?;
        if !resp.status().is_success() {
            return Err(LlmError::Failed(format!("HTTP {}", resp.status())));
        }

        let mut first = Some(first_token);
        let mut parser = SseParser::default();
        let mut seen = 0usize;
        while let Some(chunk) = resp
            .chunk()
            .await
            .map_err(|e| LlmError::Failed(e.without_url().to_string()))?
        {
            seen += chunk.len();
            if seen > MAX_RESPONSE_BYTES {
                return Err(LlmError::Failed("response too large".into()));
            }
            parser.feed(&chunk)?;
            if !parser.text.is_empty() {
                if let Some(tx) = first.take() {
                    let _ = tx.send(());
                }
            }
            if parser.done || parser.text.len() > MAX_TEXT_BYTES {
                break;
            }
        }
        parser.finish()?;
        if let Some(tx) = first.take() {
            let _ = tx.send(());
        }
        Ok(parser.text)
    }
}

impl LlmBackend for HttpLlmClient {
    fn generate(
        &self,
        messages: Vec<ChatMessage>,
        first_token: oneshot::Sender<()>,
    ) -> BoxFuture<'_, Result<String, LlmError>> {
        Box::pin(self.stream(messages, first_token))
    }
}

#[derive(Default)]
struct SseParser {
    buf: Vec<u8>,
    text: String,
    done: bool,
    events: usize,
}

impl SseParser {
    fn feed(&mut self, bytes: &[u8]) -> Result<(), LlmError> {
        self.buf.extend_from_slice(bytes);
        while !self.done {
            let Some(pos) = self.buf.iter().position(|&b| b == b'\n') else {
                break;
            };
            let line: Vec<u8> = self.buf.drain(..=pos).collect();
            self.line(&line)?;
        }
        Ok(())
    }

    fn finish(&mut self) -> Result<(), LlmError> {
        if !self.done && !self.buf.is_empty() {
            let line = std::mem::take(&mut self.buf);
            self.line(&line)?;
        }
        if self.events == 0 {
            return Err(LlmError::Failed("no stream events in response".into()));
        }
        Ok(())
    }

    fn line(&mut self, line: &[u8]) -> Result<(), LlmError> {
        let line = String::from_utf8_lossy(line);
        let Some(data) = line.trim().strip_prefix("data:") else {
            return Ok(());
        };
        let data = data.trim();
        if data.is_empty() {
            return Ok(());
        }
        self.events += 1;
        if data == "[DONE]" {
            self.done = true;
            return Ok(());
        }
        let v: Value = serde_json::from_str(data)
            .map_err(|_| LlmError::Failed("malformed stream event".into()))?;
        if v.get("error").is_some_and(|e| !e.is_null()) {
            return Err(LlmError::Failed("model reported an error".into()));
        }
        let choice = &v["choices"][0];
        if let Some(t) = choice["delta"]["content"].as_str() {
            self.text.push_str(t);
        }
        if choice["finish_reason"].is_string() {
            self.done = true;
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn endpoint_normalization() {
        let want = "http://llm.example:11434/v1/chat/completions";
        assert_eq!(
            completions_endpoint("http://llm.example:11434/").unwrap(),
            want
        );
        assert_eq!(
            completions_endpoint("http://llm.example:11434/v1").unwrap(),
            want
        );
        assert_eq!(completions_endpoint(want).unwrap(), want);
        assert!(completions_endpoint("file:///etc/passwd").is_err());
    }

    #[test]
    fn body_has_no_tools() {
        let msgs = vec![ChatMessage::new("user", "hi")];
        let b = request_body("m", &msgs, false);
        assert!(b.get("tools").is_none() && b.get("functions").is_none());
        assert_eq!(b["max_tokens"], 80);
        assert_eq!(b["stream"], true);
        assert!(b.get("reasoning_effort").is_none());
        let b = request_body("m", &msgs, true);
        assert_eq!(b["chat_template_kwargs"]["enable_thinking"], false);
    }

    #[test]
    fn sse_parser_handles_split_chunks() {
        let mut p = SseParser::default();
        let s = "data: {\"choices\":[{\"delta\":{\"role\":\"assistant\"}}]}\n\ndata: {\"choices\":[{\"delta\":{\"content\":\"Héllo\"}}]}\n\ndata: [DONE]\n\n".as_bytes();
        for c in s.chunks(7) {
            p.feed(c).unwrap();
        }
        p.finish().unwrap();
        assert!(p.done);
        assert_eq!(p.text, "Héllo");
        let mut bad = SseParser::default();
        bad.feed(b"<html>").unwrap();
        assert!(bad.finish().is_err());
    }
}
