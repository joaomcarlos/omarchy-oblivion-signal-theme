use std::collections::HashSet;
use std::fs;
use std::path::{Path, PathBuf};

use glob::glob;
use serde_json::Value;

use crate::common::{
    arg_value, collapse_ws, last_lines, mtime_secs, read_head, read_tail, truncate_chars, Candidate,
    Detail, Paths, ProcInfo, PROMPT_MAX, TITLE_MAX,
};

const PI_TAIL: u64 = 1_048_576;
const PI_HEAD: u64 = 131_072;

pub fn collect(paths: &Paths, procs: &[ProcInfo]) -> Vec<Candidate> {
    let mut out = Vec::new();
    let mut seen = HashSet::new();
    for proc in procs {
        if proc.comm != "pi" && proc.basename() != "pi" {
            continue;
        }
        let cwd = proc.cwd.as_deref();
        let session_dir = arg_value(&proc.cmdline, &["--session-dir"])
            .map(|v| resolve_path(cwd, &v))
            .or_else(|| proc.env_value("PI_CODING_AGENT_SESSION_DIR").map(PathBuf::from));
        let agent_dir = arg_value(&proc.cmdline, &["--agent-dir"])
            .map(|v| resolve_path(cwd, &v))
            .or_else(|| proc.env_value("PI_CODING_AGENT_DIR").map(PathBuf::from));
        let base = session_dir
            .or_else(|| agent_dir.map(|d| d.join("sessions")))
            .unwrap_or_else(|| paths.pi_sessions.clone());

        let session = arg_value(&proc.cmdline, &["--session"]);
        let session_id = arg_value(&proc.cmdline, &["--session-id"]);
        let path = if let Some(session) = session.as_deref() {
            let as_path = PathBuf::from(session);
            if as_path.is_file() {
                Some(as_path)
            } else {
                search_by_id(&base, session)
            }
        } else if let Some(id) = session_id.as_deref() {
            cwd.and_then(|cwd| find_in_project(&base, cwd, Some(id)))
                .or_else(|| search_by_id(&base, id))
        } else {
            cwd.and_then(|cwd| find_in_project(&base, cwd, None))
        };
        let Some(path) = path else {
            continue;
        };
        let key = path.to_string_lossy().into_owned();
        if !seen.insert(key.clone()) {
            continue;
        }
        let active = mtime_secs(&path).or(proc.dir_mtime).unwrap_or(0.0);
        out.push(Candidate {
            active,
            live: true,
            kind: "pi",
            key,
            detail: Detail::Pi(path),
        });
    }

    let pattern = format!(
        "{}/*/*.jsonl",
        paths.pi_sessions.to_string_lossy()
    );
    let mut files = Vec::new();
    if let Ok(entries) = glob(&pattern) {
        for path in entries.flatten() {
            if let Some(mtime) = mtime_secs(&path) {
                files.push((mtime, path));
            }
        }
    }
    files.sort_by(|a, b| b.0.partial_cmp(&a.0).unwrap_or(std::cmp::Ordering::Equal));
    for (active, path) in files {
        let key = path.to_string_lossy().into_owned();
        if !seen.insert(key.clone()) {
            continue;
        }
        out.push(Candidate {
            active,
            live: false,
            kind: "pi",
            key,
            detail: Detail::Pi(path),
        });
    }
    out
}

fn resolve_path(cwd: Option<&Path>, value: &str) -> PathBuf {
    let path = PathBuf::from(value);
    if path.is_absolute() {
        path
    } else if let Some(cwd) = cwd {
        cwd.join(path)
    } else {
        path
    }
}

fn encode_project_dir(cwd: &Path) -> String {
    format!(
        "--{}--",
        cwd.to_string_lossy().trim_matches('/').replace('/', "-")
    )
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

fn find_in_project(base: &Path, cwd: &Path, id: Option<&str>) -> Option<PathBuf> {
    let dir = base.join(encode_project_dir(cwd));
    if let Some(id) = id {
        let entries = fs::read_dir(&dir).ok()?;
        let mut best: Option<(f64, PathBuf)> = None;
        for entry in entries.flatten() {
            let path = entry.path();
            let Some(name) = path.file_name().and_then(|n| n.to_str()) else {
                continue;
            };
            if path.extension().and_then(|e| e.to_str()) != Some("jsonl") {
                continue;
            }
            if !name.contains(id) {
                continue;
            }
            let mtime = mtime_secs(&path).unwrap_or(0.0);
            if best.as_ref().map(|(m, _)| mtime > *m).unwrap_or(true) {
                best = Some((mtime, path));
            }
        }
        if let Some((_, path)) = best {
            return Some(path);
        }
    }
    newest_jsonl(&dir)
}

fn search_by_id(base: &Path, id: &str) -> Option<PathBuf> {
    let mut best: Option<(f64, PathBuf)> = None;
    let Ok(dirs) = fs::read_dir(base) else {
        return None;
    };
    for dir in dirs.flatten() {
        let Ok(files) = fs::read_dir(dir.path()) else {
            continue;
        };
        for file in files.flatten() {
            let path = file.path();
            let Some(name) = path.file_name().and_then(|n| n.to_str()) else {
                continue;
            };
            if path.extension().and_then(|e| e.to_str()) != Some("jsonl") || !name.contains(id) {
                continue;
            }
            let mtime = mtime_secs(&path).unwrap_or(0.0);
            if best.as_ref().map(|(m, _)| mtime > *m).unwrap_or(true) {
                best = Some((mtime, path));
            }
        }
    }
    best.map(|(_, path)| path)
}

fn pi_text(content: &Value, separator: &str) -> String {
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
    parts.join(separator)
}

fn pi_meta(path: &Path) -> (String, String) {
    let mut id = String::new();
    let mut name = String::new();
    let mut first_user = String::new();
    if let Some(head) = read_head(path, PI_HEAD) {
        for line in head.lines() {
            let Ok(value) = serde_json::from_str::<Value>(line) else {
                continue;
            };
            match value.get("type").and_then(|v| v.as_str()) {
                Some("session") => {
                    if let Some(session_id) = value.get("id").and_then(|v| v.as_str()) {
                        id = session_id.to_string();
                    }
                }
                Some("session_info") => {
                    if let Some(n) = value.get("name").and_then(|v| v.as_str()) {
                        let n = collapse_ws(n);
                        if !n.is_empty() {
                            name = n;
                        }
                    }
                }
                Some("message") if first_user.is_empty() => {
                    let Some(message) = value.get("message") else {
                        continue;
                    };
                    if message.get("role").and_then(|v| v.as_str()) != Some("user") {
                        continue;
                    }
                    let Some(content) = message.get("content") else {
                        continue;
                    };
                    let text = collapse_ws(&pi_text(content, " "));
                    if !text.is_empty() {
                        first_user = text;
                    }
                }
                _ => {}
            }
        }
    }
    let title = if !name.is_empty() {
        truncate_chars(&name, TITLE_MAX)
    } else if !first_user.is_empty() {
        truncate_chars(&first_user, TITLE_MAX)
    } else {
        truncate_chars(&id, 8)
    };
    (id, title)
}

pub fn card(path: &Path) -> (String, String, Vec<String>) {
    let (session_id, title) = pi_meta(path);
    let mut prompt = String::new();
    let mut lines = Vec::new();
    if let Some(tail) = read_tail(path, PI_TAIL) {
        for line in tail.lines().rev() {
            let line = line.trim();
            if line.is_empty() {
                continue;
            }
            let Ok(value) = serde_json::from_str::<Value>(line) else {
                continue;
            };
            if value.get("type").and_then(|v| v.as_str()) != Some("message") {
                continue;
            }
            let Some(message) = value.get("message") else {
                continue;
            };
            let role = message.get("role").and_then(|v| v.as_str()).unwrap_or("");
            let Some(content) = message.get("content") else {
                continue;
            };
            if role == "user" && prompt.is_empty() {
                let text = collapse_ws(&pi_text(content, " "));
                if !text.is_empty() {
                    prompt = truncate_chars(&text, PROMPT_MAX);
                }
            } else if role == "assistant" && lines.is_empty() {
                let text = pi_text(content, "\n");
                let found = last_lines(&text);
                if !found.is_empty() {
                    lines = found;
                }
            }
            if !prompt.is_empty() && !lines.is_empty() {
                break;
            }
        }
    }
    let id = if title.is_empty() {
        truncate_chars(&session_id, 8)
    } else {
        title
    };
    (id, prompt, lines)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn parses_pi_session_tail() {
        let path = std::env::temp_dir().join(format!(
            "oblivion-pi-test-{}.jsonl",
            std::process::id()
        ));
        let rows = [
            json!({"type":"session","id":"abc12345","cwd":"/home/jc/x"}),
            json!({"type":"session_info","name":"Check widget"}),
            json!({"type":"message","message":{"role":"user",
                "content":[{"type":"text","text":"first prompt"}]}}),
            json!({"type":"message","message":{"role":"assistant",
                "content":[{"type":"toolCall","name":"bash"}]}}),
            json!({"type":"message","message":{"role":"user",
                "content":[{"type":"text","text":"second prompt"}]}}),
            json!({"type":"message","message":{"role":"assistant",
                "content":[{"type":"thinking","thinking":"hmm"},
                            {"type":"text","text":"line one\nline two"}]}}),
        ]
        .map(|v| v.to_string())
        .join("\n");
        fs::write(&path, rows).unwrap();
        let (id, prompt, lines) = card(&path);
        assert_eq!(id, "Check widget");
        assert_eq!(prompt, "second prompt");
        assert_eq!(lines, vec!["line one", "line two"]);
        fs::remove_file(&path).ok();
    }

    #[test]
    fn encodes_pi_project_dirs() {
        assert_eq!(
            encode_project_dir(Path::new("/home/jc/Projects/personal/OmarchyTweaks")),
            "--home-jc-Projects-personal-OmarchyTweaks--"
        );
    }
}
