use std::collections::HashSet;
use std::fs::File;
use std::io::{BufRead, BufReader};
use std::path::{Path, PathBuf};

use glob::glob;
use serde_json::Value;

use crate::common::{
    collapse_ws, for_each_json_line_rev, last_lines, mtime_secs, truncate_chars, Candidate,
    Detail, Paths, ProcInfo, PROMPT_MAX, TITLE_MAX,
};

const CODEX_PROMPT_MAX_BYTES: u64 = 8 * 1024 * 1024;
const CODEX_LINES_MAX_BYTES: u64 = 8 * 1024 * 1024;
const CODEX_ACTIVE_WINDOW: f64 = 120.0;

fn args_of(proc: &ProcInfo) -> Vec<&str> {
    proc.cmdline
        .iter()
        .skip(1)
        .map(|s| s.as_str())
        .filter(|a| !a.is_empty())
        .collect()
}

fn is_server_mode(args: &[&str]) -> bool {
    args.iter()
        .any(|a| matches!(*a, "app-server" | "code-mode-host" | "mcp-server"))
}

fn resume_uuid(args: &[&str]) -> Option<String> {
    let pos = args.iter().position(|a| *a == "resume")?;
    args[pos + 1..]
        .iter()
        .find(|a| !a.starts_with('-'))
        .map(|a| a.to_string())
}

fn codex_ident(args: &[&str]) -> Option<String> {
    if is_server_mode(args) {
        return None;
    }
    Some(resume_uuid(args).unwrap_or_else(|| "new".to_string()))
}

fn rollout_uuid(path: &Path) -> Option<String> {
    let stem = path.file_stem()?.to_str()?;
    if stem.len() < 36 {
        return None;
    }
    let tail = &stem[stem.len() - 36..];
    if tail
        .chars()
        .all(|c| c.is_ascii_hexdigit() || c == '-')
    {
        Some(tail.to_string())
    } else {
        None
    }
}

fn all_rollouts(sessions: &Path, now: f64) -> Vec<(f64, PathBuf)> {
    let pattern = format!("{}/*/*/*/rollout-*.jsonl", sessions.to_string_lossy());
    let Ok(paths) = glob(&pattern) else {
        return Vec::new();
    };
    let mut out = Vec::new();
    for path in paths.flatten() {
        let Some(mtime) = mtime_secs(&path) else {
            continue;
        };
        if mtime <= now + 5.0 {
            out.push((mtime, path));
        }
    }
    out.sort_by(|a, b| b.0.partial_cmp(&a.0).unwrap_or(std::cmp::Ordering::Equal));
    out
}

pub fn collect(paths: &Paths, procs: &[ProcInfo], now: f64) -> Vec<Candidate> {
    let mut out = Vec::new();
    let mut seen = HashSet::new();
    let mut app_server_running = false;
    for proc in procs {
        if proc.comm != "codex" {
            continue;
        }
        let args = args_of(proc);
        if is_server_mode(&args) {
            app_server_running = true;
            continue;
        }
        let Some(ident) = codex_ident(&args) else {
            continue;
        };
        let mut active = 0.0;
        if ident != "new" {
            if let Some(rollout) = codex_rollout(&paths.codex_sessions, &ident) {
                if let Some(mtime) = mtime_secs(&rollout) {
                    active = mtime;
                }
            }
        }
        if active == 0.0 {
            active = proc.dir_mtime.unwrap_or(0.0);
        }
        if !seen.insert(ident.clone()) {
            continue;
        }
        out.push(Candidate {
            active,
            live: true,
            kind: "codex",
            key: ident,
            detail: Detail::Codex,
        });
    }

    // T3 drives Codex threads through one shared `codex app-server` rather
    // than per-thread `codex resume` TUIs; their live state is the rollout
    // file being written right now. Older rollout files still make up the
    // recent-chat list.
    for (active, path) in all_rollouts(&paths.codex_sessions, now) {
        let Some(uuid) = rollout_uuid(&path) else {
            continue;
        };
        if !seen.insert(uuid.clone()) {
            continue;
        }
        let live = app_server_running && now - active <= CODEX_ACTIVE_WINDOW;
        out.push(Candidate {
            active,
            live,
            kind: "codex",
            key: uuid,
            detail: Detail::Codex,
        });
    }
    out
}

pub fn codex_rollout(sessions: &Path, uuid: &str) -> Option<PathBuf> {
    let pattern = format!(
        "{}/*/*/*/rollout-*-{}.jsonl",
        sessions.to_string_lossy(),
        uuid
    );
    glob(&pattern).ok()?.flatten().next()
}

fn payload_content_text(payload: &serde_json::Map<String, Value>) -> String {
    let Some(content) = payload.get("content") else {
        return String::new();
    };
    if let Some(text) = content.as_str() {
        return text.to_string();
    }
    let Some(blocks) = content.as_array() else {
        return String::new();
    };
    let mut parts = Vec::new();
    for block in blocks {
        let btype = block.get("type").and_then(|v| v.as_str()).unwrap_or("");
        if matches!(btype, "input_text" | "output_text" | "text") {
            if let Some(text) = block.get("text").and_then(|v| v.as_str()) {
                if !text.trim().is_empty() {
                    parts.push(text);
                }
            }
        }
    }
    parts.join("\n")
}

fn codex_prompt(path: &Path) -> String {
    let mut prompt = String::new();
    for_each_json_line_rev(path, CODEX_PROMPT_MAX_BYTES, |value| {
        let Some(payload) = value.get("payload").and_then(|v| v.as_object()) else {
            return false;
        };
        let ptype = payload.get("type").and_then(|v| v.as_str()).unwrap_or("");
        if ptype == "user_message" {
            let text = payload.get("message").and_then(|v| v.as_str()).unwrap_or("");
            let text = collapse_ws(text);
            if !text.is_empty() {
                prompt = truncate_chars(&text, PROMPT_MAX);
                return true;
            }
        }
        if ptype == "message" && payload.get("role").and_then(|v| v.as_str()) == Some("user") {
            let text = collapse_ws(&payload_content_text(payload));
            if !text.is_empty() {
                prompt = truncate_chars(&text, PROMPT_MAX);
                return true;
            }
        }
        if ptype == "item_completed" {
            let Some(item) = payload.get("item").and_then(|v| v.as_object()) else {
                return false;
            };
            if item.get("type").and_then(|v| v.as_str()) != Some("UserMessage") {
                return false;
            }
            let Some(content) = item.get("content").and_then(|v| v.as_array()) else {
                return false;
            };
            for chunk in content {
                let text = chunk.get("text").and_then(|v| v.as_str()).unwrap_or("");
                let text = collapse_ws(text);
                if !text.is_empty() {
                    prompt = truncate_chars(&text, PROMPT_MAX);
                    return true;
                }
            }
        }
        false
    });
    prompt
}

fn codex_lines(path: &Path) -> Vec<String> {
    let mut lines = Vec::new();
    for_each_json_line_rev(path, CODEX_LINES_MAX_BYTES, |value| {
        let Some(payload) = value.get("payload").and_then(|v| v.as_object()) else {
            return false;
        };
        let text = match payload.get("type").and_then(|v| v.as_str()) {
            Some("agent_message") => payload
                .get("message")
                .and_then(|v| v.as_str())
                .map(|s| s.to_string()),
            Some("task_complete") => payload
                .get("last_agent_message")
                .and_then(|v| v.as_str())
                .map(|s| s.to_string()),
            Some("message") if payload.get("role").and_then(|v| v.as_str()) == Some("assistant") => {
                Some(payload_content_text(payload))
            }
            _ => None,
        };
        if let Some(text) = text {
            if !text.is_empty() {
                lines = last_lines(&text);
                return true;
            }
        }
        false
    });
    lines
}

fn codex_title(path: &Path, uuid: &str) -> String {
    if let Ok(file) = File::open(path) {
        for line in BufReader::new(file).lines().map_while(Result::ok) {
            let Ok(value) = serde_json::from_str::<Value>(&line) else {
                continue;
            };
            let Some(payload) = value.get("payload").and_then(|v| v.as_object()) else {
                continue;
            };
            let text = match payload.get("type").and_then(|v| v.as_str()) {
                Some("user_message") => payload
                    .get("message")
                    .and_then(|v| v.as_str())
                    .map(|s| s.to_string())
                    .unwrap_or_default(),
                Some("message") if payload.get("role").and_then(|v| v.as_str()) == Some("user") => {
                    payload_content_text(payload)
                }
                _ => continue,
            };
            let text = collapse_ws(&text);
            if !text.is_empty()
                && !text.starts_with("[T3 Code:")
                && !text.starts_with("# AGENTS.md")
                && !text.starts_with("<environment_context>")
            {
                return truncate_chars(&text, TITLE_MAX);
            }
        }
    }
    truncate_chars(uuid, 8)
}

pub fn card(paths: &Paths, ident: &str) -> (String, String, Vec<String>) {
    let path = if ident != "new" {
        codex_rollout(&paths.codex_sessions, ident)
    } else {
        None
    };
    match path {
        Some(path) => (
            codex_title(&path, ident),
            codex_prompt(&path),
            codex_lines(&path),
        ),
        None => ("codex".to_string(), String::new(), Vec::new()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    use std::fs;

    #[test]
    fn distinguishes_codex_server_and_tui() {
        let server = ["-c", "check_for_update_on_startup=false", "app-server"];
        assert!(is_server_mode(&server));
        assert_eq!(codex_ident(&server), None);
        assert_eq!(codex_ident(&["resume", "uuid-123"]), Some("uuid-123".to_string()));
        assert_eq!(codex_ident(&[]), Some("new".to_string()));
    }

    #[test]
    fn parses_codex_rollout_tail() {
        let path = std::env::temp_dir().join(format!(
            "oblivion-agents-test-{}.jsonl",
            std::process::id()
        ));
        let rollout = [
            json!({"payload": {"type": "user_message", "message": "First prompt"}}),
            json!({"payload": {"type": "agent_message", "message": "working\nline two"}}),
            json!({"payload": {"type": "item_completed", "item": {
                "type": "UserMessage",
                "content": [{"type": "text", "text": "  Second \n prompt  "}]
            }}}),
            json!({"payload": {"type": "task_complete", "last_agent_message": "done\nalpha\nbeta"}}),
        ]
        .map(|v| v.to_string())
        .join("\n");
        fs::write(&path, rollout).unwrap();
        assert_eq!(codex_prompt(&path), "Second prompt");
        assert_eq!(codex_lines(&path), vec!["done", "alpha", "beta"]);
        assert_eq!(codex_title(&path, "abcdef1234"), "First prompt");
        fs::remove_file(&path).ok();
    }
}
