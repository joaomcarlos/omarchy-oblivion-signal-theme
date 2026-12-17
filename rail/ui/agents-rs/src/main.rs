//! Emit currently-running and recently-active agent chats as one JSON line
//! per tick for the rail's AGENTS // LIVE module.
//!
//! Supported agents:
//! - Devin: session_locks/<slug>.lock holds a live PID; recent chats come
//!   from sessions.db with message_nodes text (transcript as fallback).
//! - Codex: live `codex` processes and recent rollouts under
//!   ~/.codex/sessions/**/rollout-*.jsonl.
//! - OpenCode: recent rows in ~/.local/share/opencode/opencode.db session_v2
//!   with text parts from session_part; busy rows are live.
//! - Claude Code: live `claude` processes plus recent transcripts under
//!   ~/.claude/projects/*/<session-id>.jsonl.
//! - Pi: live `pi` processes plus recent sessions under
//!   ~/.pi/agent/sessions/<project>/*.jsonl.
//! - Hermes: live entries from active_sessions.json plus recent sessions in
//!   ~/.hermes/state.db.

mod claude;
mod codex;
mod common;
mod devin;
mod hermes;
mod opencode;
mod pi;

use std::collections::{HashMap, HashSet};
use std::io::{self, Write};
use std::thread;
use std::time::Duration;

use serde_json::{json, Value};

use common::{home_dir, now_secs, scan_procs, Candidate, Dbs, Detail, Paths, ProcInfo, MAX_AGENTS};

const TICK: Duration = Duration::from_millis(1500);

type Card = (String, String, Vec<String>);

fn sort_candidates(list: &mut [Candidate]) {
    list.sort_by(|a, b| {
        b.active
            .partial_cmp(&a.active)
            .unwrap_or(std::cmp::Ordering::Equal)
            .then_with(|| b.kind.cmp(a.kind))
            .then_with(|| b.key.cmp(&a.key))
    });
}

fn select_candidates(found: Vec<Candidate>) -> Vec<Candidate> {
    let (live, idle): (Vec<_>, Vec<_>) = found.into_iter().partition(|c| c.live);
    let mut live = live;
    let mut idle = idle;
    sort_candidates(&mut live);
    sort_candidates(&mut idle);

    let mut selected: Vec<Candidate> = Vec::new();
    for c in live {
        if selected.len() < MAX_AGENTS {
            selected.push(c);
        }
    }

    let mut idle_selected = Vec::new();
    let mut leftover = Vec::new();
    let mut seen_kinds = HashSet::new();
    // Give every agent kind at least one recent chat before filling the rest
    // strictly by recency.
    for c in idle {
        if seen_kinds.insert(c.kind) && selected.len() + idle_selected.len() < MAX_AGENTS {
            idle_selected.push(c);
        } else {
            leftover.push(c);
        }
    }
    for c in leftover {
        if selected.len() + idle_selected.len() >= MAX_AGENTS {
            break;
        }
        idle_selected.push(c);
    }
    sort_candidates(&mut idle_selected);
    selected.extend(idle_selected);
    selected
}

fn snapshot(
    paths: &Paths,
    dbs: &Dbs,
    procs: &[ProcInfo],
    now: f64,
    cache: &mut HashMap<(String, String), (f64, Card)>,
) -> Vec<Value> {
    let mut found: Vec<Candidate> = Vec::new();
    found.extend(devin::collect(paths, dbs.devin.as_ref()));
    found.extend(codex::collect(paths, procs, now));
    found.extend(opencode::collect(dbs.opencode.as_ref()));
    found.extend(claude::collect(paths, procs));
    found.extend(pi::collect(paths, procs));
    found.extend(hermes::collect(paths, dbs.hermes.as_ref(), now));

    let selected = select_candidates(found);
    let current_keys: HashSet<(String, String)> = selected
        .iter()
        .map(|c| (c.kind.to_string(), c.key.clone()))
        .collect();
    if cache.len() > 256 {
        cache.retain(|k, _| current_keys.contains(k));
    }

    selected
        .into_iter()
        .map(|candidate| {
            let Candidate {
                active,
                live,
                kind,
                key,
                detail,
            } = candidate;
            let cache_key = (kind.to_string(), key.clone());
            let card = match cache.get(&cache_key) {
                Some((stamp, card)) if (*stamp - active).abs() < 1e-6 => card.clone(),
                _ => {
                    let card = match detail {
                        Detail::Devin => {
                            devin::card(dbs.devin.as_ref(), &paths.transcripts, &key)
                        }
                        Detail::Codex => codex::card(paths, &key),
                        Detail::OpenCode { session_id, slug } => {
                            opencode::card(dbs.opencode.as_ref(), &session_id, &slug)
                        }
                        Detail::Claude { path, session_id } => {
                            claude::card(path.as_deref(), &session_id)
                        }
                        Detail::Pi(path) => pi::card(&path),
                        Detail::Hermes(session_id) => {
                            hermes::card(dbs.hermes.as_ref(), &session_id)
                        }
                    };
                    cache.insert(cache_key, (active, card.clone()));
                    card
                }
            };
            let (id, prompt, lines) = card;
            json!({"id": id, "kind": kind, "prompt": prompt, "lines": lines, "active": live})
        })
        .collect()
}

fn main() {
    let paths = Paths::from_home(&home_dir());
    let mut dbs = Dbs::open(&paths);
    let mut cache: HashMap<(String, String), (f64, Card)> = HashMap::new();
    let stdout = io::stdout();
    let mut out = stdout.lock();
    loop {
        dbs.refresh(&paths);
        let procs = scan_procs();
        let agents = snapshot(&paths, &dbs, &procs, now_secs(), &mut cache);
        let line = json!({ "agents": agents }).to_string();
        if writeln!(out, "{line}").and_then(|_| out.flush()).is_err() {
            break;
        }
        thread::sleep(TICK);
    }
}
