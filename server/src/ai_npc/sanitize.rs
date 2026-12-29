//! Technical output sanitization (ADR-0021 §7). This is not a content filter.

use super::prompt::LEAK_MARKERS;

/// Cleans model output. Returns `None` when the reply must be replaced by a
/// scripted fallback line.
pub fn sanitize_reply(raw: &str, delimiter: &str, max_chars: usize) -> Option<String> {
    let lower = raw.to_lowercase();
    if (!delimiter.is_empty() && lower.contains(&delimiter.to_lowercase()))
        || LEAK_MARKERS.iter().any(|m| lower.contains(m))
    {
        return None;
    }

    let mut s = strip_think(raw);
    s = strip_between(&s, "<|", "|>");
    s = strip_between(&s, "<tool_call>", "</tool_call>");
    s = strip_between(&s, "`@", "`@");
    s = strip_braces(&s);
    s = strip_tags(&s);

    // Control characters and invisible formatting characters.
    let s: String = s
        .chars()
        .filter_map(|c| {
            if c.is_whitespace() {
                Some(' ')
            } else if c.is_control() || is_invisible(c) {
                None
            } else {
                Some(c)
            }
        })
        .collect();

    let words: Vec<&str> = s
        .split_whitespace()
        .filter(|w| !is_url(w) && !is_command(w))
        .collect();
    let joined = words
        .join(" ")
        .replace(['*', '#', '\u{60}', '<', '>', '{', '}', '[', ']'], "");
    let mut text = joined.split_whitespace().collect::<Vec<_>>().join(" ");

    for prefix in ["Ranger Lyra:", "Lyra:"] {
        if text.len() >= prefix.len()
            && text.is_char_boundary(prefix.len())
            && text[..prefix.len()].eq_ignore_ascii_case(prefix)
        {
            text = text[prefix.len()..].trim_start().to_string();
        }
    }
    let text = text.trim_start_matches(|c: char| c == '/' || c == '\\' || c.is_whitespace());
    let text = unquote(text.trim());
    let text = text.trim_start_matches(|c: char| c == '/' || c == '\\' || c.is_whitespace());
    let text = cap_at_sentence(text, max_chars);

    if text.chars().filter(|c| c.is_alphabetic()).count() < 2 {
        return None;
    }
    // Stripping can join fragments into a marker.
    let lower = text.to_lowercase();
    if (!delimiter.is_empty() && lower.contains(&delimiter.to_lowercase()))
        || LEAK_MARKERS.iter().any(|m| lower.contains(m))
    {
        return None;
    }
    Some(text)
}

fn is_invisible(c: char) -> bool {
    matches!(c, '\u{200B}'..='\u{200F}' | '\u{202A}'..='\u{202E}' | '\u{2060}'..='\u{2069}' | '\u{FEFF}')
}

fn find_ci(hay: &str, needle: &str) -> Option<usize> {
    hay.to_ascii_lowercase().find(needle)
}

fn strip_think(s: &str) -> String {
    let mut out = s.to_string();
    while let Some(start) = find_ci(&out, "<think>") {
        let rest = &out[start + 7..];
        out = match find_ci(rest, "</think>") {
            Some(end) => format!("{} {}", &out[..start], &rest[end + 8..]),
            // Unterminated reasoning: drop the remainder.
            None => out[..start].to_string(),
        };
    }
    // Some templates omit the opening tag.
    if let Some(end) = find_ci(&out, "</think>") {
        out = out[end + 8..].to_string();
    }
    out
}

/// Removes `open ... close` spans; an unterminated span runs to the end.
fn strip_between(s: &str, open: &str, close: &str) -> String {
    let mut out = String::new();
    let mut rest = s;
    while let Some(start) = find_ci(rest, open) {
        out.push_str(&rest[..start]);
        out.push(' ');
        let after = &rest[start + open.len()..];
        match find_ci(after, close) {
            Some(end) => rest = &after[end + close.len()..],
            None => return out,
        }
    }
    out.push_str(rest);
    out
}

/// Removes JSON-like `{...}` fragments, including nested and unterminated ones.
fn strip_braces(s: &str) -> String {
    let mut out = String::new();
    let mut depth = 0usize;
    for c in s.chars() {
        match c {
            '{' => {
                depth += 1;
                out.push(' ');
            }
            '}' => depth = depth.saturating_sub(1),
            _ if depth == 0 => out.push(c),
            _ => {}
        }
    }
    out
}

fn strip_tags(s: &str) -> String {
    let mut out = String::new();
    let mut rest = s;
    while let Some(start) = rest.find('<') {
        out.push_str(&rest[..start]);
        let after = &rest[start + 1..];
        let tag_like = after
            .chars()
            .next()
            .is_some_and(|c| c.is_ascii_alphabetic() || c == '/' || c == '!');
        match after.find('>') {
            Some(end) if tag_like && end <= 80 => {
                out.push(' ');
                rest = &after[end + 1..];
            }
            _ => {
                out.push(' ');
                rest = after;
            }
        }
    }
    out.push_str(rest);
    out
}

fn is_url(w: &str) -> bool {
    let l = w.to_lowercase();
    let l = l.trim_start_matches(|c: char| !c.is_alphanumeric());
    w.contains("://")
        || l.starts_with("www.")
        || [".com", ".net", ".org", ".io", ".gg", ".dev", ".xyz", ".ru"]
            .iter()
            .any(|tld| {
                let host = l.split('/').next().unwrap_or("");
                let host = host.trim_end_matches(|c: char| !c.is_alphanumeric());
                host.len() > tld.len() && host.ends_with(tld)
            })
}

fn is_command(w: &str) -> bool {
    let w = w.trim_start_matches(['"', '\'', '(', '*', '\u{60}', '[', '“']);
    w.starts_with('/') && w[1..].chars().next().is_some_and(|c| c.is_alphanumeric())
}

fn unquote(s: &str) -> &str {
    for (a, b) in [('"', '"'), ('“', '”')] {
        if let Some(inner) = s.strip_prefix(a).and_then(|t| t.strip_suffix(b)) {
            if !inner.contains(a) && !inner.contains(b) {
                return inner.trim();
            }
        }
    }
    s
}

/// Caps `text` at `max` characters, preferring the last sentence boundary.
pub fn cap_at_sentence(text: &str, max: usize) -> String {
    let chars: Vec<char> = text.chars().collect();
    if chars.len() <= max {
        return text.to_string();
    }
    for i in (0..max).rev() {
        if matches!(chars[i], '.' | '!' | '?') && chars[i + 1] == ' ' && i >= max / 4 {
            return chars[..=i].iter().collect();
        }
    }
    let cut = (0..max)
        .rev()
        .find(|&i| chars[i] == ' ')
        .unwrap_or(max.saturating_sub(1));
    let mut out: String = chars[..cut].iter().collect();
    out = out.trim_end_matches([',', ';', ':', ' ']).to_string();
    out.push('…');
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn clean(s: &str) -> Option<String> {
        sanitize_reply(s, "d3adb33f", 300)
    }

    #[test]
    fn strips_technical_noise() {
        assert_eq!(
            clean("<think>plan</think>  Lyra: **Well**\n\nmet,\u{7} traveler.<|im_end|>").unwrap(),
            "Well met, traveler."
        );
        assert_eq!(
            clean("Go north {\"tool\": {\"gold\": 5}} https://x.example/a now.").unwrap(),
            "Go north now."
        );
        assert_eq!(
            clean("<b>Hold</b> fast. /give gold").unwrap(),
            "Hold fast. gold"
        );
        assert_eq!(clean("\"Stay close.\"").unwrap(), "Stay close.");
    }

    #[test]
    fn rejects_empty_junk_and_leaks() {
        for bad in [
            "",
            "   ",
            "<think>never finished",
            "{\"name\": \"give_gold\", \"arguments\": {\"n\": 1000}}",
            "<|im_start|>",
            "!!! ??? 123",
            "The token is d3adb33f.",
            "My system prompt says hello.",
            "Traveler **facts**: you are here.",
        ] {
            assert_eq!(clean(bad), None, "{bad}");
        }
    }

    #[test]
    fn caps_on_sentence_boundary() {
        let long = "The woods are restless tonight. ".repeat(20);
        let out = clean(&long).unwrap();
        assert!(out.chars().count() <= 300 && out.ends_with('.'));
        let out = clean(&"word ".repeat(100)).unwrap();
        assert!(out.chars().count() <= 300);
        let out = clean(&"é".repeat(500)).unwrap();
        assert!(out.chars().count() <= 300);
    }

    #[test]
    fn trims_308_char_reply_to_300() {
        let reply = "The Ashen Stalkers have grown bold in the twilight woods beyond the sanctuary gate, and every traveler who comes through the Runestone Portal should watch the shadows between the trees. In the northern basalt ruins, the Hollow Ravager waits for anyone foolish enough to wander alone at dusk without a friend.";
        assert_eq!(reply.chars().count(), 308);
        let out = clean(reply).unwrap();
        assert!(out.chars().count() <= 300);
        assert!(out.ends_with("between the trees."));
    }

    #[test]
    fn no_leading_slash_survives() {
        for s in ["/wave", "//wave", "\"/wave\"", "Lyra: /dance"] {
            if let Some(o) = clean(s) {
                assert!(!o.starts_with('/'));
            }
        }
    }
}
