//! Emit currently-running Devin and Codex sessions as one JSON line per tick
//! for the rail's AGENTS // LIVE module.
//!
//! Devin: session_locks/<slug>.lock holds a live PID; sessions.db
//! message_nodes yields the newest assistant text segment (transcript as
//! fallback).
//!
//! Codex: a live `codex resume <uuid>` process maps to
//! ~/.codex/sessions/**/rollout-*-<uuid>.jsonl; the last agent_message /
//! task_complete payload yields the stream lines.

use std::env;
use std::fs::{self, File};
use std::io::{self, BufRead, BufReader, Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::thread;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use glob::glob;
use rusqlite::{params, Connection, OpenFlags};
use serde_json::{json, Value};

const MAX_AGENTS: usize = 5;
const LAST_LINES: usize = 6;
const MAX_IDLE: f64 = 3.0 * 86400.0;
const TICK: Duration = Duration::from_millis(1500);
const PROMPT_MAX: usize = 120;
const TITLE_MAX: usize = 18;
const CODEX_PROMPT_TAIL: u64 = 524_288;
const CODEX_LINES_TAIL: u64 = 262_144;

struct Paths {
    locks: PathBuf,
    transcripts: PathBuf,
    sessions_db: PathBuf,
    codex_sessions: PathBuf,
}

impl Paths {
    fn from_home(home: &Path) -> Self {
        let cli = home.join(".local/share/devin/cli");
        Self {
            locks: cli.join("session_locks"),
            transcripts: cli.join("transcripts"),
            sessions_db: cli.join("sessions.db"),
            codex_sessions: home.join(".codex/sessions"),
        }
    }
}

fn now_secs() -> f64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs_f64())
        .unwrap_or(0.0)
}

fn mtime_secs(path: &Path) -> Option<f64> {
    fs::metadata(path)
        .ok()?
        .modified()
        .ok()?
        .duration_since(UNIX_EPOCH)
        .ok()
        .map(|d| d.as_secs_f64())
}

fn pid_alive(pid: i32) -> bool {
    if pid <= 0 {
        return false;
    }
    unsafe { libc::kill(pid, 0) == 0 }
}

fn collapse_ws(text: &str) -> String {
    text.split_whitespace().collect::<Vec<_>>().join(" ")
}

fn truncate_chars(text: &str, max: usize) -> String {
    text.chars().take(max).collect()
}

fn last_lines(text: &str) -> Vec<String> {
    let lines: Vec<String> = text
        .lines()
        .map(|l| l.trim().to_string())
        .filter(|l| !l.is_empty())
        .collect();
    let skip = lines.len().saturating_sub(LAST_LINES);
    lines.into_iter().skip(skip).collect()
}

fn open_db(path: &Path) -> Option<Connection> {
    let conn = Connection::open_with_flags(path, OpenFlags::SQLITE_OPEN_READ_ONLY).ok()?;
    let _ = conn.busy_timeout(Duration::from_millis(500));
    Some(conn)
}

/// Newest node timestamp for a session. Node ids increase monotonically as
/// messages are written, so the last row's created_at matches
/// MAX(created_at) — and the (session_id, node_id) index makes it O(log n)
/// instead of scanning the whole session.
fn devin_active(conn: &Connection, slug: &str) -> f64 {
    let row: rusqlite::Result<Option<i64>> = conn.query_row(
        "SELECT created_at FROM message_nodes WHERE session_id=? \
         ORDER BY node_id DESC LIMIT 1",
        params![slug],
        |row| row.get(0),
    );
    match row {
        Ok(Some(ts)) => ts as f64,
        _ => 0.0,
    }
}

fn devin_sessions(paths: &Paths, conn: Option<&Connection>) -> Vec<(f64, &'static str, String)> {
    let mut out = Vec::new();
    let Ok(entries) = fs::read_dir(&paths.locks) else {
        return out;
    };
    for entry in entries.flatten() {
        let name = entry.file_name();
        let Some(name) = name.to_str() else {
            continue;
        };
        if name.starts_with('.') {
            continue;
        }
        let Some(slug) = name.strip_suffix(".lock") else {
            continue;
        };
        let Ok(raw) = fs::read_to_string(entry.path()) else {
            continue;
        };
        let Ok(pid) = raw.trim().parse::<i32>() else {
            continue;
        };
        if !pid_alive(pid) {
            continue;
        }
        let active = conn.map(|c| devin_active(c, slug)).unwrap_or(0.0);
        let active = if active != 0.0 {
            active
        } else {
            mtime_secs(&entry.path()).unwrap_or(0.0)
        };
        out.push((active, "devin", slug.to_string()));
    }
    out
}

fn devin_message(conn: &Connection, slug: &str, role: &str) -> Option<String> {
    conn.query_row(
        "SELECT chat_message FROM message_nodes WHERE session_id=? \
         AND json_extract(chat_message,'$.role')=? \
         AND json_extract(chat_message,'$.content') != '' \
         ORDER BY node_id DESC LIMIT 1",
        params![slug, role],
        |row| row.get::<_, String>(0),
    )
    .ok()
}

fn devin_prompt(conn: Option<&Connection>, slug: &str) -> String {
    let Some(conn) = conn else {
        return String::new();
    };
    let Some(raw) = devin_message(conn, slug, "user") else {
        return String::new();
    };
    let Ok(value) = serde_json::from_str::<Value>(&raw) else {
        return String::new();
    };
    let text = value.get("content").and_then(|v| v.as_str()).unwrap_or("");
    truncate_chars(&collapse_ws(text), PROMPT_MAX)
}

fn devin_lines(conn: Option<&Connection>, transcripts: &Path, slug: &str) -> Vec<String> {
    if let Some(conn) = conn {
        if let Some(raw) = devin_message(conn, slug, "assistant") {
            if let Ok(value) = serde_json::from_str::<Value>(&raw) {
                let text = value.get("content").and_then(|v| v.as_str()).unwrap_or("");
                let lines = last_lines(text);
                if !lines.is_empty() {
                    return lines;
                }
            }
        }
    }
    let path = transcripts.join(format!("{slug}.json"));
    let Ok(text) = fs::read_to_string(path) else {
        return Vec::new();
    };
    let Ok(value) = serde_json::from_str::<Value>(&text) else {
        return Vec::new();
    };
    let Some(steps) = value.get("steps").and_then(|v| v.as_array()) else {
        return Vec::new();
    };
    for step in steps.iter().rev() {
        if step.get("source").and_then(|v| v.as_str()) != Some("agent") {
            continue;
        }
        let Some(message) = step.get("message").and_then(|v| v.as_str()) else {
            continue;
        };
        if message.is_empty() {
            continue;
        }
        let lines = last_lines(message);
        if !lines.is_empty() {
            return lines;
        }
    }
    Vec::new()
}

fn codex_rollout(sessions: &Path, uuid: &str) -> Option<PathBuf> {
    let pattern = format!(
        "{}/*/*/*/rollout-*-{}.jsonl",
        sessions.to_string_lossy(),
        uuid
    );
    glob(&pattern).ok()?.flatten().next()
}

fn read_tail(path: &Path, limit: u64) -> Option<String> {
    let mut file = File::open(path).ok()?;
    let size = file.metadata().ok()?.len();
    let start = size.saturating_sub(limit);
    file.seek(SeekFrom::Start(start)).ok()?;
    let mut buf = Vec::new();
    file.read_to_end(&mut buf).ok()?;
    Some(String::from_utf8_lossy(&buf).into_owned())
}

fn codex_sessions(paths: &Paths) -> Vec<(f64, &'static str, String)> {
    let mut out = Vec::new();
    let Ok(entries) = fs::read_dir("/proc") else {
        return out;
    };
    for entry in entries.flatten() {
        let name = entry.file_name();
        let Some(name) = name.to_str() else {
            continue;
        };
        if name.parse::<u32>().is_err() {
            continue;
        }
        let comm_path = entry.path().join("comm");
        let Ok(comm) = fs::read_to_string(&comm_path) else {
            continue;
        };
        if comm.trim() != "codex" {
            continue;
        }
        let Ok(cmdline) = fs::read(entry.path().join("cmdline")) else {
            continue;
        };
        let cmdline = String::from_utf8_lossy(&cmdline).into_owned();
        let args: Vec<&str> = cmdline.split('\0').skip(1).filter(|a| !a.is_empty()).collect();
        if args.is_empty() || matches!(args[0], "app-server" | "code-mode-host" | "mcp-server") {
            continue;
        }
        let uuid = if args[0] == "resume" && args.len() > 1 {
            args[1].to_string()
        } else {
            String::new()
        };
        let mut active = 0.0;
        if !uuid.is_empty() {
            if let Some(rollout) = codex_rollout(&paths.codex_sessions, &uuid) {
                if let Some(mtime) = mtime_secs(&rollout) {
                    active = mtime;
                }
            }
        }
        if active == 0.0 {
            if let Some(mtime) = mtime_secs(&entry.path()) {
                active = mtime;
            }
        }
        let ident = if uuid.is_empty() {
            "new".to_string()
        } else {
            uuid
        };
        out.push((active, "codex", ident));
    }
    out
}

fn codex_prompt(path: &Path) -> String {
    let Some(tail) = read_tail(path, CODEX_PROMPT_TAIL) else {
        return String::new();
    };
    for line in tail.lines().rev() {
        let line = line.trim();
        if line.is_empty() {
            continue;
        }
        let Ok(value) = serde_json::from_str::<Value>(line) else {
            continue;
        };
        let Some(obj) = value.as_object() else {
            continue;
        };
        let Some(payload) = obj.get("payload").and_then(|v| v.as_object()) else {
            continue;
        };
        let ptype = payload.get("type").and_then(|v| v.as_str()).unwrap_or("");
        if ptype == "user_message" {
            let text = payload.get("message").and_then(|v| v.as_str()).unwrap_or("");
            let text = collapse_ws(text);
            if !text.is_empty() {
                return truncate_chars(&text, PROMPT_MAX);
            }
        }
        if ptype == "item_completed" {
            let Some(item) = payload.get("item").and_then(|v| v.as_object()) else {
                continue;
            };
            if item.get("type").and_then(|v| v.as_str()) != Some("UserMessage") {
                continue;
            }
            let Some(content) = item.get("content").and_then(|v| v.as_array()) else {
                continue;
            };
            for chunk in content {
                let text = chunk.get("text").and_then(|v| v.as_str()).unwrap_or("");
                let text = collapse_ws(text);
                if !text.is_empty() {
                    return truncate_chars(&text, PROMPT_MAX);
                }
            }
        }
    }
    String::new()
}

fn codex_lines(path: &Path) -> Vec<String> {
    let Some(tail) = read_tail(path, CODEX_LINES_TAIL) else {
        return Vec::new();
    };
    for line in tail.lines().rev() {
        let line = line.trim();
        if line.is_empty() {
            continue;
        }
        let Ok(value) = serde_json::from_str::<Value>(line) else {
            continue;
        };
        let Some(obj) = value.as_object() else {
            continue;
        };
        let Some(payload) = obj.get("payload").and_then(|v| v.as_object()) else {
            continue;
        };
        let text = match payload.get("type").and_then(|v| v.as_str()) {
            Some("agent_message") => payload.get("message").and_then(|v| v.as_str()),
            Some("task_complete") => payload.get("last_agent_message").and_then(|v| v.as_str()),
            _ => None,
        };
        if let Some(text) = text {
            if !text.is_empty() {
                return last_lines(text);
            }
        }
    }
    Vec::new()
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
            if payload.get("type").and_then(|v| v.as_str()) != Some("user_message") {
                continue;
            }
            let message = payload.get("message").and_then(|v| v.as_str()).unwrap_or("");
            let text = collapse_ws(message);
            if !text.is_empty() {
                return truncate_chars(&text, TITLE_MAX);
            }
        }
    }
    truncate_chars(uuid, 8)
}

fn snapshot(paths: &Paths, conn: Option<&Connection>, now: f64) -> Vec<Value> {
    let mut found = devin_sessions(paths, conn);
    found.extend(codex_sessions(paths));
    found.retain(|(active, _, _)| now - active < MAX_IDLE);
    found.sort_by(|a, b| {
        b.0.partial_cmp(&a.0)
            .unwrap_or(std::cmp::Ordering::Equal)
            .then_with(|| b.1.cmp(a.1))
            .then_with(|| b.2.cmp(&a.2))
    });

    found
        .into_iter()
        .take(MAX_AGENTS)
        .map(|(_, kind, ident)| {
            if kind == "devin" {
                let prompt = devin_prompt(conn, &ident);
                let lines = devin_lines(conn, &paths.transcripts, &ident);
                json!({"id": ident, "kind": kind, "prompt": prompt, "lines": lines})
            } else {
                let path = if ident != "new" {
                    codex_rollout(&paths.codex_sessions, &ident)
                } else {
                    None
                };
                let (id, prompt, lines) = match path {
                    Some(path) => (
                        codex_title(&path, &ident),
                        codex_prompt(&path),
                        codex_lines(&path),
                    ),
                    None => ("codex".to_string(), String::new(), Vec::new()),
                };
                json!({"id": id, "kind": kind, "prompt": prompt, "lines": lines})
            }
        })
        .collect()
}

fn main() {
    let home = env::var_os("HOME")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("/"));
    let paths = Paths::from_home(&home);
    // Keep one read-only connection across ticks; reopen only if the DB was
    // not there yet when we started.
    let mut conn = open_db(&paths.sessions_db);
    let stdout = io::stdout();
    let mut out = stdout.lock();
    loop {
        if conn.is_none() {
            conn = open_db(&paths.sessions_db);
        }
        let agents = snapshot(&paths, conn.as_ref(), now_secs());
        let line = json!({ "agents": agents }).to_string();
        if writeln!(out, "{line}").and_then(|_| out.flush()).is_err() {
            break;
        }
        thread::sleep(TICK);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn truncates_on_char_boundaries() {
        assert_eq!(truncate_chars("abcdef", 3), "abc");
        assert_eq!(truncate_chars("héllo", 2), "hé");
        assert_eq!(truncate_chars("abc", 10), "abc");
    }

    #[test]
    fn collapses_whitespace() {
        assert_eq!(collapse_ws("  a\n\tb   c "), "a b c");
        assert_eq!(collapse_ws("\n \t"), "");
    }

    #[test]
    fn last_lines_strips_and_caps() {
        let text = "\n a \n\n b\n c\n d\n e\n f\n g\n h\n";
        assert_eq!(last_lines(text), vec!["c", "d", "e", "f", "g", "h"]);
    }

    #[test]
    fn last_lines_can_be_empty() {
        assert!(last_lines("  \n\n ").is_empty());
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
