use std::collections::HashSet;
use std::fs;

use rusqlite::{params, Connection};
use serde_json::Value;

use crate::common::{
    collapse_ws, last_lines, pid_alive, truncate_chars, Candidate, Detail, Paths, PROMPT_MAX,
    TITLE_MAX,
};

const HERMES_ACTIVE_WINDOW: f64 = 900.0;

pub fn collect(paths: &Paths, conn: Option<&Connection>, now: f64) -> Vec<Candidate> {
    let mut out = Vec::new();
    let mut seen = HashSet::new();

    if let Ok(raw) = fs::read_to_string(&paths.hermes_active) {
        if let Ok(value) = serde_json::from_str::<Value>(&raw) {
            if let Some(entries) = value.get("entries").and_then(|v| v.as_array()) {
                for entry in entries {
                    let Some(pid) = entry.get("pid").and_then(|v| v.as_i64()) else {
                        continue;
                    };
                    if !pid_alive(pid as i32) {
                        continue;
                    }
                    let Some(session_id) = entry.get("session_id").and_then(|v| v.as_str()) else {
                        continue;
                    };
                    if !seen.insert(session_id.to_string()) {
                        continue;
                    }
                    let active = entry
                        .get("updated_at")
                        .and_then(|v| v.as_f64())
                        .unwrap_or(0.0);
                    out.push(Candidate {
                        active,
                        live: true,
                        kind: "hermes",
                        key: session_id.to_string(),
                        detail: Detail::Hermes(session_id.to_string()),
                    });
                }
            }
        }
    }

    if let Some(conn) = conn {
        let cutoff = now - HERMES_ACTIVE_WINDOW;
        let query = "SELECT id, COALESCE(last_activity_at, started_at) FROM sessions \
                     WHERE ended_at IS NULL AND COALESCE(last_activity_at, started_at) > ? \
                     ORDER BY COALESCE(last_activity_at, started_at) DESC LIMIT 10";
        if let Ok(mut stmt) = conn.prepare(query) {
            let rows = stmt.query_map(params![cutoff], |row| {
                Ok((row.get::<_, String>(0)?, row.get::<_, f64>(1)?))
            });
            if let Ok(rows) = rows {
                for (id, active) in rows.flatten() {
                    if !seen.insert(id.clone()) {
                        continue;
                    }
                    out.push(Candidate {
                        active,
                        live: true,
                        kind: "hermes",
                        key: id.clone(),
                        detail: Detail::Hermes(id),
                    });
                }
            }
        }

        let mut stmt = conn
            .prepare(
                "SELECT id, COALESCE(last_activity_at, started_at) FROM sessions \
                 WHERE source != 'cron' ORDER BY COALESCE(last_activity_at, started_at) DESC \
                 LIMIT 30",
            )
            .ok();
        if let Some(stmt) = stmt.as_mut() {
            if let Ok(rows) = stmt.query_map([], |row| {
                Ok((row.get::<_, String>(0)?, row.get::<_, f64>(1)?))
            }) {
                for (id, active) in rows.flatten() {
                    if !seen.insert(id.clone()) {
                        continue;
                    }
                    out.push(Candidate {
                        active,
                        live: false,
                        kind: "hermes",
                        key: id.clone(),
                        detail: Detail::Hermes(id),
                    });
                }
            }
        }
    }
    out
}

fn hermes_prompt(conn: &Connection, session_id: &str) -> String {
    let row: rusqlite::Result<String> = conn.query_row(
        "SELECT content FROM messages WHERE session_id=? AND role='user' \
         AND content IS NOT NULL AND length(trim(content)) > 0 \
         ORDER BY id DESC LIMIT 1",
        params![session_id],
        |row| row.get(0),
    );
    match row {
        Ok(text) => truncate_chars(&collapse_ws(&text), PROMPT_MAX),
        Err(_) => String::new(),
    }
}

fn hermes_lines(conn: &Connection, session_id: &str) -> Vec<String> {
    let row: rusqlite::Result<String> = conn.query_row(
        "SELECT content FROM messages WHERE session_id=? AND role='assistant' \
         AND content IS NOT NULL AND length(trim(content)) > 0 \
         ORDER BY id DESC LIMIT 1",
        params![session_id],
        |row| row.get(0),
    );
    match row {
        Ok(text) => last_lines(&text),
        Err(_) => Vec::new(),
    }
}

pub fn card(
    conn: Option<&Connection>,
    session_id: &str,
) -> (String, String, Vec<String>) {
    let Some(conn) = conn else {
        return (truncate_chars(session_id, 8), String::new(), Vec::new());
    };
    let title: String = conn
        .query_row(
            "SELECT COALESCE(title, '') FROM sessions WHERE id=?",
            params![session_id],
            |row| row.get(0),
        )
        .unwrap_or_default();
    let prompt = hermes_prompt(conn, session_id);
    let lines = hermes_lines(conn, session_id);
    let id = if title.trim().is_empty() {
        if prompt.is_empty() {
            truncate_chars(session_id, 8)
        } else {
            truncate_chars(&prompt, TITLE_MAX)
        }
    } else {
        truncate_chars(&collapse_ws(&title), TITLE_MAX)
    };
    (id, prompt, lines)
}

#[cfg(test)]
mod tests {
    use super::*;
    use rusqlite::Connection;
    use std::time::{SystemTime, UNIX_EPOCH};

    fn temp_db() -> std::path::PathBuf {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        std::env::temp_dir().join(format!("oblivion-hermes-test-{nanos}.db"))
    }

    #[test]
    fn reads_hermes_session_card() {
        let path = temp_db();
        let conn = Connection::open(&path).unwrap();
        conn.execute_batch(
            "CREATE TABLE sessions (id TEXT PRIMARY KEY, source TEXT, title TEXT, started_at REAL,
                last_activity_at REAL, ended_at REAL);
             CREATE TABLE messages (id INTEGER PRIMARY KEY AUTOINCREMENT, session_id TEXT,
                role TEXT, content TEXT, timestamp REAL);",
        )
        .unwrap();
        let now = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_secs_f64();
        conn.execute(
            "INSERT INTO sessions VALUES ('s1','desktop','Helmet research',?,?,NULL)",
            params![now - 5.0, now - 1.0],
        )
        .unwrap();
        conn.execute(
            "INSERT INTO messages (session_id, role, content, timestamp) VALUES
             ('s1','user','which helmet?',?),('s1','assistant','line a\nline b',?)",
            params![now - 3.0, now - 1.0],
        )
        .unwrap();
        let (id, prompt, lines) = card(Some(&conn), "s1");
        assert_eq!(id, "Helmet research");
        assert_eq!(prompt, "which helmet?");
        assert_eq!(lines, vec!["line a", "line b"]);
        drop(conn);
        fs::remove_file(&path).ok();
    }
}
