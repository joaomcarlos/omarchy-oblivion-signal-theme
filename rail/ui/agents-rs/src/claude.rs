use std::collections::HashSet;
use std::fs;
use std::path::{Path, PathBuf};

use serde_json::Value;

use crate::common::{
    arg_value, collapse_ws, last_lines, mtime_secs, read_head, read_tail, truncate_chars, Candidate,
    Detail, Paths, ProcInfo, PROMPT_MAX, TITLE_MAX,
};

const CLAUDE_TAIL: u64 = 1_048_576;
const CLAUDE_HEAD: u64 = 131_072;

pub fn collect(paths: &Paths, procs: &[ProcInfo]) -> Vec<Candidate> {
    let mut out = Vec::new();
    let mut seen = HashSet::new();
    for proc in procs {
        if proc.comm != "claude" && proc.basename() != "claude" {
            continue;
        }
        let home = proc
            .env_value("CLAUDE_CONFIG_DIR")
            .filter(|v| !v.is_empty())
            .map(PathBuf::from)
            .unwrap_or_else(|| paths.claude_home.clone());
        let session_id = arg_value(&proc.cmdline, &["--session-id", "--resume", "--session"]);
        let mut path = session_id
            .as_deref()
            .and_then(|id| find_session_file(&home, id));
        if path.is_none() && session_id.is_none() {
            path = proc
                .cwd
                .as_deref()
                .and_then(|cwd| newest_session_for_cwd(&home, cwd));
        }
        let key = session_id
            .clone()
            .or_else(|| path.as_deref().and_then(file_stem))
            .unwrap_or_else(|| format!("pid-{}", proc.pid));
        if !seen.insert(key.clone()) {
            continue;
        }
        let active = path
            .as_deref()
            .and_then(mtime_secs)
            .or(proc.dir_mtime)
            .unwrap_or(0.0);
        out.push(Candidate {
            active,
            live: true,
            kind: "claude",
            key: key.clone(),
            detail: Detail::Claude {
                path,
                session_id: session_id.unwrap_or(key),
            },
        });
    }

    let mut files = Vec::new();
    if let Ok(projects) = fs::read_dir(paths.claude_home.join("projects")) {
        for dir in projects.flatten() {
            if let Ok(entries) = fs::read_dir(dir.path()) {
                for entry in entries.flatten() {
                    let path = entry.path();
                    if path.extension().and_then(|e| e.to_str()) != Some("jsonl") {
                        continue;
                    }
                    if let Some(mtime) = mtime_secs(&path) {
                        files.push((mtime, path));
                    }
                }
            }
        }
    }
    files.sort_by(|a, b| b.0.partial_cmp(&a.0).unwrap_or(std::cmp::Ordering::Equal));
    for (active, path) in files {
        let Some(session_id) = file_stem(&path) else {
            continue;
        };
        if !seen.insert(session_id.clone()) {
            continue;
        }
        out.push(Candidate {
            active,
            live: false,
            kind: "claude",
            key: session_id.clone(),
            detail: Detail::Claude {
                path: Some(path),
                session_id,
            },
        });
    }
    out
}

fn file_stem(path: &Path) -> Option<String> {
    path.file_stem()
        .and_then(|s| s.to_str())
        .map(|s| s.to_string())
}

fn find_session_file(home: &Path, session_id: &str) -> Option<PathBuf> {
    let projects = home.join("projects");
    let entries = fs::read_dir(projects).ok()?;
    for entry in entries.flatten() {
        let candidate = entry.path().join(format!("{session_id}.jsonl"));
        if candidate.is_file() {
            return Some(candidate);
        }
    }
    None
}

fn encode_project_dir(cwd: &Path) -> String {
    cwd.to_string_lossy()
        .chars()
        .map(|c| {
            if c.is_ascii_alphanumeric() || c == '-' || c == '_' {
                c
            } else {
                '-'
            }
        })
        .collect()
}

fn newest_session_for_cwd(home: &Path, cwd: &Path) -> Option<PathBuf> {
    let dir = home.join("projects").join(encode_project_dir(cwd));
    newest_jsonl(&dir)
}

fn newest_jsonl(dir: &Path) -> Option<PathBuf> {
    let entries = fs::read_dir(dir).ok()?;
    let mut best: Option<(f64, PathBuf)> = None;
    for entry in entries.flatten() {
        let path = entry.path();
        if path.extension().and_then(|e| e.to_str()) != Some("jsonl") {
            continue;
        }
        let mtime = mtime_secs(&path).unwrap_or(0.0);
        if best.as_ref().map(|(m, _)| mtime > *m).unwrap_or(true) {
            best = Some((mtime, path));
        }
    }
    best.map(|(_, path)| path)
}

fn is_flag(value: &Value, key: &str) -> bool {
    value.get(key).and_then(|v| v.as_bool()) == Some(true)
}

fn user_text(value: &Value) -> String {
    let Some(message) = value.get("message") else {
        return String::new();
    };
    let Some(content) = message.get("content") else {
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
        if block.get("type").and_then(|v| v.as_str()) == Some("text") {
            if let Some(text) = block.get("text").and_then(|v| v.as_str()) {
                if !text.trim().is_empty() {
                    parts.push(text);
                }
            }
        }
    }
    parts.join(" ")
}

fn assistant_text(value: &Value) -> String {
    let Some(message) = value.get("message") else {
        return String::new();
    };
    let Some(content) = message.get("content") else {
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
        if block.get("type").and_then(|v| v.as_str()) == Some("text") {
            if let Some(text) = block.get("text").and_then(|v| v.as_str()) {
                if !text.trim().is_empty() {
                    parts.push(text);
                }
            }
        }
    }
    parts.join("\n")
}

fn claude_title(path: &Path, session_id: &str) -> String {
    let mut custom = String::new();
    let mut first_user = String::new();
    if let Some(head) = read_head(path, CLAUDE_HEAD) {
        for line in head.lines() {
            let Ok(value) = serde_json::from_str::<Value>(line) else {
                continue;
            };
            match value.get("type").and_then(|v| v.as_str()) {
                Some("custom-title") => {
                    if let Some(title) = value.get("customTitle").and_then(|v| v.as_str()) {
                        let title = collapse_ws(title);
                        if !title.is_empty() {
                            custom = title;
                        }
                    }
                }
                Some("user") => {
                    if first_user.is_empty()
                        && !is_flag(&value, "isMeta")
                        && !is_flag(&value, "isSidechain")
                    {
                        let text = collapse_ws(&user_text(&value));
                        if !text.is_empty() {
                            first_user = text;
                        }
                    }
                }
                _ => {}
            }
        }
    }
    if !custom.is_empty() {
        truncate_chars(&custom, TITLE_MAX)
    } else if !first_user.is_empty() {
        truncate_chars(&first_user, TITLE_MAX)
    } else {
        truncate_chars(session_id, 8)
    }
}

pub fn card(path: Option<&Path>, session_id: &str) -> (String, String, Vec<String>) {
    let Some(path) = path else {
        return (truncate_chars(session_id, 8), String::new(), Vec::new());
    };
    let id = claude_title(path, session_id);
    let mut prompt = String::new();
    let mut lines = Vec::new();
    if let Some(tail) = read_tail(path, CLAUDE_TAIL) {
        for line in tail.lines().rev() {
            let line = line.trim();
            if line.is_empty() {
                continue;
            }
            let Ok(value) = serde_json::from_str::<Value>(line) else {
                continue;
            };
            if is_flag(&value, "isSidechain") {
                continue;
            }
            match value.get("type").and_then(|v| v.as_str()) {
                Some("user") if prompt.is_empty() => {
                    if is_flag(&value, "isMeta") {
                        continue;
                    }
                    let text = collapse_ws(&user_text(&value));
                    if !text.is_empty() {
                        prompt = truncate_chars(&text, PROMPT_MAX);
                    }
                }
                Some("assistant") if lines.is_empty() => {
                    let text = assistant_text(&value);
                    let found = last_lines(&text);
                    if !found.is_empty() {
                        lines = found;
                    }
                }
                _ => {}
            }
            if !prompt.is_empty() && !lines.is_empty() {
                break;
            }
        }
    }
    (id, prompt, lines)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn parses_claude_session_tail() {
        let path = std::env::temp_dir().join(format!(
            "oblivion-claude-test-{}.jsonl",
            std::process::id()
        ));
        let rows = [
            json!({"type":"custom-title","customTitle":"Fix the widget"}),
            json!({"type":"user","message":{"role":"user","content":"Original prompt"}}),
            json!({"type":"assistant","isSidechain":false,"message":{"role":"assistant",
                "content":[{"type":"text","text":"old answer"}]}}),
            json!({"type":"user","isMeta":true,"message":{"role":"user","content":"Skill loaded"}}),
            json!({"type":"assistant","isSidechain":false,"message":{"role":"assistant",
                "content":[{"type":"tool_use","name":"Bash"}]}}),
            json!({"type":"user","message":{"role":"user","content":"latest prompt"}}),
            json!({"type":"assistant","isSidechain":false,"message":{"role":"assistant",
                "content":[{"type":"text","text":"first line\nsecond line\nthird line"}]}}),
        ]
        .map(|v| v.to_string())
        .join("\n");
        fs::write(&path, rows).unwrap();
        let (id, prompt, lines) = card(Some(&path), "abcdef1234");
        assert_eq!(id, "Fix the widget");
        assert_eq!(prompt, "latest prompt");
        assert_eq!(lines, vec!["first line", "second line", "third line"]);
        fs::remove_file(&path).ok();
    }

    #[test]
    fn encodes_project_dirs() {
        assert_eq!(
            encode_project_dir(Path::new("/home/jc/.t3/scratch/foo")),
            "-home-jc--t3-scratch-foo"
        );
    }
}
