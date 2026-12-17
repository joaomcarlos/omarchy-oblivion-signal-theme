use std::collections::HashSet;
use std::fs;
use std::path::Path;

use rusqlite::{params, Connection};
use serde_json::Value;

use crate::common::{
    collapse_ws, last_lines, mtime_secs, pid_alive, truncate_chars, Candidate, Detail, Paths,
    PROMPT_MAX,
};

fn devin_process(pid: i32) -> bool {
    if !pid_alive(pid) {
        return false;
    }
    fs::read_to_string(format!("/proc/{pid}/comm"))
        .map(|comm| comm.trim().starts_with("devin"))
        .unwrap_or(false)
}

pub fn collect(paths: &Paths, conn: Option<&Connection>) -> Vec<Candidate> {
    let mut out = Vec::new();
    let mut seen = HashSet::new();
    if let Ok(entries) = fs::read_dir(&paths.locks) {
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
            if !devin_process(pid) {
                continue;
            }
            let active = conn.map(|c| devin_active(c, slug)).unwrap_or(0.0);
            let active = if active != 0.0 {
                active
            } else {
                mtime_secs(&entry.path()).unwrap_or(0.0)
            };
            if !seen.insert(slug.to_string()) {
                continue;
            }
            out.push(Candidate {
                active,
                live: true,
                kind: "devin",
                key: slug.to_string(),
                detail: Detail::Devin,
            });
        }
    }

    if let Some(conn) = conn {
        let mut stmt = conn
            .prepare(
                "SELECT id, COALESCE(last_activity_at, created_at) FROM sessions \
                 WHERE COALESCE(hidden, 0) = 0 \
                 ORDER BY COALESCE(last_activity_at, created_at) DESC LIMIT 60",
            )
            .ok();
        if let Some(stmt) = stmt.as_mut() {
            if let Ok(rows) = stmt.query_map([], |row| {
                Ok((row.get::<_, String>(0)?, row.get::<_, Option<i64>>(1)?))
            }) {
                for (id, ts) in rows.flatten() {
                    if !seen.insert(id.clone()) {
                        continue;
                    }
                    out.push(Candidate {
                        active: ts.unwrap_or(0) as f64,
                        live: false,
                        kind: "devin",
                        key: id,
                        detail: Detail::Devin,
                    });
                }
            }
        }
    }
    out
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

pub fn card(
    conn: Option<&Connection>,
    transcripts: &Path,
    slug: &str,
) -> (String, String, Vec<String>) {
    let prompt = devin_prompt(conn, slug);
    let lines = devin_lines(conn, transcripts, slug);
    (slug.to_string(), prompt, lines)
}
