use rusqlite::{params, Connection};
use serde_json::Value;

use crate::common::{collapse_ws, last_lines, truncate_chars, Candidate, Detail, PROMPT_MAX};

pub fn collect(conn: Option<&Connection>) -> Vec<Candidate> {
    let Some(conn) = conn else {
        return Vec::new();
    };
    let mut out = Vec::new();
    let Ok(mut stmt) = conn.prepare(
        "SELECT id, slug, time_updated, \
         (time_busy IS NOT NULL AND (time_idle IS NULL OR time_busy > time_idle)) \
         FROM session_v2 WHERE time_archived IS NULL \
         ORDER BY time_updated DESC LIMIT 60",
    ) else {
        return out;
    };
    let rows = stmt.query_map([], |row| {
        Ok((
            row.get::<_, String>(0)?,
            row.get::<_, String>(1)?,
            row.get::<_, i64>(2)?,
            row.get::<_, i64>(3)?,
        ))
    });
    let Ok(rows) = rows else {
        return out;
    };
    for row in rows.flatten() {
        let (id, slug, updated_ms, busy) = row;
        out.push(Candidate {
            active: updated_ms as f64 / 1000.0,
            live: busy != 0,
            kind: "opencode",
            key: id.clone(),
            detail: Detail::OpenCode {
                session_id: id,
                slug,
            },
        });
    }
    out
}

fn text_from_data(data: &str, field: &str) -> Option<String> {
    let value: Value = serde_json::from_str(data).ok()?;
    value.get(field).and_then(|v| v.as_str()).map(|s| s.to_string())
}

fn opencode_prompt(conn: &Connection, session_id: &str) -> String {
    let row: rusqlite::Result<String> = conn.query_row(
        "SELECT data FROM session_message WHERE session_id=? AND type='user' \
         ORDER BY seq DESC LIMIT 1",
        params![session_id],
        |row| row.get(0),
    );
    let Ok(data) = row else {
        return String::new();
    };
    let Some(text) = text_from_data(&data, "text") else {
        return String::new();
    };
    truncate_chars(&collapse_ws(&text), PROMPT_MAX)
}

fn opencode_lines(conn: &Connection, session_id: &str) -> Vec<String> {
    let Ok(mut stmt) = conn.prepare(
        "SELECT sm.seq, sp.data FROM session_part sp \
         JOIN session_message sm ON sm.id = sp.message_id \
         WHERE sp.session_id=? AND sp.type='text' AND sm.type='assistant' \
         ORDER BY sm.seq DESC, sp.ordinal ASC LIMIT 50",
    ) else {
        return Vec::new();
    };
    let rows = stmt.query_map(params![session_id], |row| {
        Ok((row.get::<_, i64>(0)?, row.get::<_, String>(1)?))
    });
    let Ok(rows) = rows else {
        return Vec::new();
    };
    let mut current_seq: Option<i64> = None;
    let mut parts: Vec<String> = Vec::new();
    for (seq, data) in rows.flatten() {
        if current_seq != Some(seq) {
            if !parts.is_empty() {
                return last_lines(&parts.join("\n"));
            }
            current_seq = Some(seq);
            parts.clear();
        }
        if let Some(text) = text_from_data(&data, "text") {
            if !text.trim().is_empty() {
                parts.push(text);
            }
        }
    }
    if parts.is_empty() {
        Vec::new()
    } else {
        last_lines(&parts.join("\n"))
    }
}

pub fn card(
    conn: Option<&Connection>,
    session_id: &str,
    slug: &str,
) -> (String, String, Vec<String>) {
    // id is the session slug; keyed separately by session_id.
    let Some(conn) = conn else {
        return (slug.to_string(), String::new(), Vec::new());
    };
    let prompt = opencode_prompt(conn, session_id);
    let lines = opencode_lines(conn, session_id);
    (slug.to_string(), prompt, lines)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_text_part() {
        let data = r#"{"type":"text","text":"hello"}"#;
        assert_eq!(text_from_data(data, "text"), Some("hello".to_string()));
        assert_eq!(text_from_data("{}", "text"), None);
    }
}
