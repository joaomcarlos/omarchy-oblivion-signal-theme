use std::env;
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use rusqlite::{Connection, OpenFlags};

pub const MAX_AGENTS: usize = 13;
pub const LAST_LINES: usize = 6;
pub const PROMPT_MAX: usize = 120;
pub const TITLE_MAX: usize = 18;

pub struct Paths {
    pub locks: PathBuf,
    pub transcripts: PathBuf,
    pub devin_db: PathBuf,
    pub codex_sessions: PathBuf,
    pub opencode_db: PathBuf,
    pub claude_home: PathBuf,
    pub pi_sessions: PathBuf,
    pub hermes_db: PathBuf,
    pub hermes_active: PathBuf,
}

impl Paths {
    pub fn from_home(home: &Path) -> Self {
        let cli = home.join(".local/share/devin/cli");
        Self {
            locks: cli.join("session_locks"),
            transcripts: cli.join("transcripts"),
            devin_db: cli.join("sessions.db"),
            codex_sessions: home.join(".codex/sessions"),
            opencode_db: home.join(".local/share/opencode/opencode.db"),
            claude_home: home.join(".claude"),
            pi_sessions: home.join(".pi/agent/sessions"),
            hermes_db: home.join(".hermes/state.db"),
            hermes_active: home.join(".hermes/runtime/active_sessions.json"),
        }
    }
}

pub struct Dbs {
    pub devin: Option<Connection>,
    pub opencode: Option<Connection>,
    pub hermes: Option<Connection>,
}

impl Dbs {
    pub fn open(paths: &Paths) -> Self {
        Self {
            devin: open_db(&paths.devin_db),
            opencode: open_db(&paths.opencode_db),
            hermes: open_db(&paths.hermes_db),
        }
    }

    pub fn refresh(&mut self, paths: &Paths) {
        if self.devin.is_none() {
            self.devin = open_db(&paths.devin_db);
        }
        if self.opencode.is_none() {
            self.opencode = open_db(&paths.opencode_db);
        }
        if self.hermes.is_none() {
            self.hermes = open_db(&paths.hermes_db);
        }
    }
}

pub enum Detail {
    Devin,
    Codex,
    OpenCode {
        session_id: String,
        slug: String,
    },
    Claude {
        path: Option<PathBuf>,
        session_id: String,
    },
    Pi(PathBuf),
    Hermes(String),
}

pub struct Candidate {
    pub active: f64,
    pub live: bool,
    pub kind: &'static str,
    pub key: String,
    pub detail: Detail,
}

pub struct ProcInfo {
    pub pid: u32,
    pub comm: String,
    pub cmdline: Vec<String>,
    pub cwd: Option<PathBuf>,
    pub dir_mtime: Option<f64>,
    pub env: Vec<(String, String)>,
}

impl ProcInfo {
    pub fn basename(&self) -> &str {
        self.cmdline
            .first()
            .and_then(|arg| Path::new(arg).file_name())
            .and_then(|name| name.to_str())
            .unwrap_or("")
    }

    pub fn env_value(&self, key: &str) -> Option<&str> {
        self.env
            .iter()
            .find(|(k, _)| k == key)
            .map(|(_, v)| v.as_str())
    }
}

pub fn open_db(path: &Path) -> Option<Connection> {
    let conn = Connection::open_with_flags(path, OpenFlags::SQLITE_OPEN_READ_ONLY).ok()?;
    let _ = conn.busy_timeout(Duration::from_millis(500));
    Some(conn)
}

pub fn now_secs() -> f64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs_f64())
        .unwrap_or(0.0)
}

pub fn mtime_secs(path: &Path) -> Option<f64> {
    fs::metadata(path)
        .ok()?
        .modified()
        .ok()?
        .duration_since(UNIX_EPOCH)
        .ok()
        .map(|d| d.as_secs_f64())
}

pub fn pid_alive(pid: i32) -> bool {
    if pid <= 0 {
        return false;
    }
    unsafe { libc::kill(pid, 0) == 0 }
}

pub fn collapse_ws(text: &str) -> String {
    text.split_whitespace().collect::<Vec<_>>().join(" ")
}

pub fn truncate_chars(text: &str, max: usize) -> String {
    text.chars().take(max).collect()
}

pub fn last_lines(text: &str) -> Vec<String> {
    let lines: Vec<String> = text
        .lines()
        .map(|l| l.trim().to_string())
        .filter(|l| !l.is_empty())
        .collect();
    let skip = lines.len().saturating_sub(LAST_LINES);
    lines.into_iter().skip(skip).collect()
}

pub fn read_tail(path: &Path, limit: u64) -> Option<String> {
    let mut file = File::open(path).ok()?;
    let size = file.metadata().ok()?.len();
    let start = size.saturating_sub(limit);
    file.seek(SeekFrom::Start(start)).ok()?;
    let mut buf = Vec::new();
    file.read_to_end(&mut buf).ok()?;
    Some(String::from_utf8_lossy(&buf).into_owned())
}

pub fn read_head(path: &Path, limit: u64) -> Option<String> {
    let file = File::open(path).ok()?;
    let mut buf = Vec::new();
    file.take(limit).read_to_end(&mut buf).ok()?;
    Some(String::from_utf8_lossy(&buf).into_owned())
}

/// Scan JSONL lines from the end of `path`, newest first, reading backwards in
/// chunks until `visit` returns true or `max_bytes` is reached.
pub fn for_each_json_line_rev(
    path: &Path,
    max_bytes: u64,
    mut visit: impl FnMut(serde_json::Value) -> bool,
) {
    let Ok(mut file) = File::open(path) else {
        return;
    };
    let Ok(size) = file.metadata().map(|m| m.len()) else {
        return;
    };
    const CHUNK: u64 = 65_536;
    let min_pos = size.saturating_sub(max_bytes);
    let mut pos = size;
    let mut carry: Vec<u8> = Vec::new();
    let mut stopped = false;

    while pos > min_pos && !stopped {
        let chunk_start = pos.saturating_sub(CHUNK).max(min_pos);
        let len = (pos - chunk_start) as usize;
        let mut chunk = vec![0u8; len];
        if file.seek(SeekFrom::Start(chunk_start)).is_err()
            || file.read_exact(&mut chunk).is_err()
        {
            break;
        }
        let mut buf = Vec::with_capacity(len + carry.len());
        buf.extend_from_slice(&chunk);
        buf.extend_from_slice(&carry);
        let first_nl = buf.iter().position(|&b| b == b'\n');
        match first_nl {
            Some(index) => {
                let rest = &buf[index + 1..];
                for seg in rest.rsplit(|&b| b == b'\n') {
                    let seg = trim_ascii(seg);
                    if seg.is_empty() {
                        continue;
                    }
                    if let Ok(value) = serde_json::from_slice::<serde_json::Value>(seg) {
                        if visit(value) {
                            stopped = true;
                            break;
                        }
                    }
                }
                carry = buf[..index].to_vec();
            }
            None => {
                carry = buf;
            }
        }
        pos = chunk_start;
    }

    if !stopped && pos == 0 {
        let seg = trim_ascii(&carry);
        if !seg.is_empty() {
            if let Ok(value) = serde_json::from_slice::<serde_json::Value>(seg) {
                let _ = visit(value);
            }
        }
    }
}

fn trim_ascii(bytes: &[u8]) -> &[u8] {
    let mut start = 0;
    let mut end = bytes.len();
    while start < end && bytes[start].is_ascii_whitespace() {
        start += 1;
    }
    while end > start && bytes[end - 1].is_ascii_whitespace() {
        end -= 1;
    }
    &bytes[start..end]
}

/// Value for `--flag=value` or `--flag value`.
pub fn arg_value(args: &[String], names: &[&str]) -> Option<String> {
    let mut i = 0;
    while i < args.len() {
        let arg = &args[i];
        for name in names {
            if let Some(value) = arg.strip_prefix(name).and_then(|rest| rest.strip_prefix('=')) {
                if !value.is_empty() {
                    return Some(value.to_string());
                }
            }
            if arg == name {
                if let Some(next) = args.get(i + 1) {
                    if !next.starts_with('-') {
                        return Some(next.clone());
                    }
                }
            }
        }
        i += 1;
    }
    None
}

pub fn scan_procs() -> Vec<ProcInfo> {
    let mut out = Vec::new();
    let Ok(entries) = fs::read_dir("/proc") else {
        return out;
    };
    for entry in entries.flatten() {
        let name = entry.file_name();
        let Some(name) = name.to_str() else {
            continue;
        };
        let Ok(pid) = name.parse::<u32>() else {
            continue;
        };
        let comm_path = entry.path().join("comm");
        let Ok(comm) = fs::read_to_string(&comm_path) else {
            continue;
        };
        let comm = comm.trim().to_string();
        let relevant = matches!(comm.as_str(), "codex" | "claude" | "pi");
        let mut cmdline = Vec::new();
        let mut cwd = None;
        let mut env = Vec::new();
        if relevant {
            if let Ok(raw) = fs::read(entry.path().join("cmdline")) {
                let raw = String::from_utf8_lossy(&raw);
                cmdline = raw
                    .split('\0')
                    .filter(|a| !a.is_empty())
                    .map(|a| a.to_string())
                    .collect();
            }
            cwd = fs::read_link(entry.path().join("cwd")).ok();
            if let Ok(raw) = fs::read(entry.path().join("environ")) {
                let raw = String::from_utf8_lossy(&raw);
                env = raw
                    .split('\0')
                    .filter_map(|kv| kv.split_once('='))
                    .map(|(k, v)| (k.to_string(), v.to_string()))
                    .collect();
            }
        }
        out.push(ProcInfo {
            pid,
            comm,
            cmdline,
            cwd,
            dir_mtime: mtime_secs(&entry.path()),
            env,
        });
    }
    out
}

pub fn home_dir() -> PathBuf {
    env::var_os("HOME")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("/"))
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
    fn parses_arg_values() {
        let args: Vec<String> = ["claude", "--session-id=abc", "--model", "x", "--resume", "def"]
            .iter()
            .map(|s| s.to_string())
            .collect();
        assert_eq!(arg_value(&args, &["--session-id"]), Some("abc".to_string()));
        assert_eq!(arg_value(&args, &["--resume"]), Some("def".to_string()));
        assert_eq!(arg_value(&args, &["--missing"]), None);
    }
}
