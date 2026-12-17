# Oblivion Signal

A dark-only [Omarchy](https://omarchy.org) theme inspired by the disciplined
instrument language of GMUNK's *Oblivion* graphics. Blue-slate void,
one-pixel steel-blue active borders, structural rules, dusty crimson
exceptions, and an 18px dot lattice that is noticed after the information,
not before it.

![Desktop](preview.png)
![Lock screen](preview-unlock.png)

## Screenshots

![btop and Nautilus under the theme, bar on top, telemetry rail live on the right edge](screenshots/desktop.png)

![Telemetry rail — signal FFT, system vitals, load trace, and live Factorio science telemetry](screenshots/rail.png)

### Design mockups

Pre-implementation mockups from the design investigation — fictional
content rendered in HTML to explore the visual language, not captures
of the running system.

| | |
| --- | --- |
| ![Desktop composite mockup — terminal, rail and notification hero frame](screenshots/mockups/desktop-composite.png) | ![Lock screen mockup — reticle auth instrument](screenshots/mockups/lock-screen.png) |
| ![Launcher mockup — acquisition pane](screenshots/mockups/launcher.png) | ![Notification mockup — info, warning and error states](screenshots/mockups/notification.png) |
| ![Bar/workspaces mockup — module spec sheet](screenshots/mockups/bar-workspaces.png) | ![Boot splash mockup — TET startup sequence](screenshots/mockups/boot.png) |

## Install

Omarchy switches to Oblivion Signal as soon as the installation finishes.
If you already have a theme named `oblivion-signal`, back up any local
changes first. The installer replaces that directory.

```bash
omarchy theme install https://github.com/joaomcarlos/omarchy-oblivion-signal-theme
```

`omarchy theme install` derives the theme name from the repository name —
this repo must be cloned as `omarchy-oblivion-signal-theme` (or
`oblivion-signal-theme`, `oblivion-signal`) for the theme to install as
`oblivion-signal`. The optional hook below also checks for that name.

### Wallpapers

The original dot lattice remains the default. Two 5120 × 1440 backgrounds
adapt the artwork from the Oblivion Signal website. Both keep the main
graphic inside a centered 16:9 crop.

- [Luna](backgrounds/oblivion-signal_luna.png) frames the Moon with an
  orbital reticle and a signal trace. Lunar maps from
  [NASA Goddard and Arizona State University](https://svs.gsfc.nasa.gov/4720/).
- [Wave](backgrounds/oblivion-signal_wave.png) expands the site's waveform
  into a static 16-band graph with a coral peak.

Use `omarchy theme bg next` to cycle through the installed backgrounds.
To select Luna directly, run the command below. Substitute `wave` for
`luna` to select Wave.

```bash
omarchy theme bg set ~/.config/omarchy/themes/oblivion-signal/backgrounds/oblivion-signal_luna.png
```

### Luna lock screen (optional)

With Luna selected, a large clock and date sit above Omarchy's password
field. Two arcs follow the minute hand and sweep around the Moon during
password verification. A failed attempt turns the ring coral. Other
wallpapers keep the standard lock view.

The installer builds a local plugin from the installed Omarchy lock screen.
It adds a visual layer behind the original field and leaves the password
and fingerprint code unchanged. Run these commands while unlocked.

```bash
python3 ~/.config/omarchy/themes/oblivion-signal/plugins/oblivion.lock/install.py
omarchy-shell shell rescanPlugins
omarchy plugin enable oblivion.lock
```

Use `omarchy plugin enable omarchy.lock` to restore the built-in lock.
The clone is a snapshot. After an Omarchy lock update, switch back to
the built-in lock and rerun the three commands to pick up the changes.

### Full window treatment (recommended)

Omarchy strips `*.lua` files from themes installed from a git repo and
regenerates `hyprland.lua` from `colors.toml`. That keeps the border
colors but loses this theme's one-pixel borders, square corners, and
mechanical animation curves. To get the full treatment, make the installed
copy a "user theme" by removing its `.git` directory, then re-apply:

```bash
rm -rf ~/.config/omarchy/themes/oblivion-signal/.git
omarchy theme set oblivion-signal
```

### Optional: font, GTK and icon automation hook

Install the hook from the installed theme directory, then reapply the
theme to run it. If you also want the full window treatment, you can
skip the earlier `omarchy theme set` command and run it just once here.

```bash
omarchy hook install theme-set ~/.config/omarchy/themes/oblivion-signal/hooks/theme-set.d/oblivion-signal
omarchy theme set oblivion-signal
```

When Oblivion Signal is applied, the hook:

- switches the `monospace` font alias to **OCRA** (the film's telemetry
  voice) — install any OCR-A font that resolves to family `OCRA`
  (`fc-match OCRA`) first, e.g. from the AUR;
- installs `gtk.css` to `~/.config/gtk-4.0/` and `gtk3.css` to
  `~/.config/gtk-3.0/`, backing up any files already there;
- links `icons/oblivion-signal` into `~/.local/share/icons/` and rebuilds
  the icon cache;
- enables the bundled `oblivion-signal-cursors` theme;
- links the `oblivion.workspaces` shell plugin into
  `~/.config/omarchy/plugins/` and swaps it into the bar slot of the stock
  workspaces widget (zero-padded readouts, underline on the focused cell,
  coral flicker on urgent workspaces);
- adds a marked `quickshell -p` autostart block to
  `~/.config/hypr/autostart.lua` and launches the telemetry rail (below).

Switching themes stops the rail and removes its autostart block. If the
hook saved your previous font, it also restores the font, GTK CSS files,
cursor theme and stock workspaces widget, and removes the plugin link.
If your monospace font was already OCRA, the hook skips that restoration.

### Icon theme

`icons.theme` names `oblivion-signal`, a custom icon theme shipped in
`icons/oblivion-signal/` — thin monoline steel-blue glyphs covering the
file-manager surfaces (folders with per-type emblems, home, trash, drives,
mimetypes, dialogs) plus `-symbolic` sidebar sizes and a handful of app
glyphs. The automation hook above links it into place; to do it manually:

```bash
ln -sfn ~/.config/omarchy/themes/oblivion-signal/icons/oblivion-signal ~/.local/share/icons/oblivion-signal
gtk-update-icon-cache -f ~/.local/share/icons/oblivion-signal
```

`Inherits=Papirus-Dark,hicolor` covers every icon this set does not draw,
so install
[papirus-icon-theme](https://github.com/PapirusDevelopmentTeam/papirus-icon-theme)
(`pacman -S papirus-icon-theme`, or extract a release tarball into
`~/.local/share/icons/`) as the fallback layer. Folders there are recolored
to nordic blues with `papirus-folders -C nordic -t Papirus-Dark`.

### Telemetry rail (optional)

`rail/` is a standalone [Quickshell](https://quickshell.ca) instance that
draws the right-hand instrument rail inside the workspace `gaps_out`
reservation. It reads the active theme's `colors.toml`, so it follows theme
swaps. The rail uses Saira for headings and OCR-A for readings.

- **SIGNAL // CH 03** shows 48 audio bands from PipeWire via `cava`.
  Each cap holds its peak for 300 ms. Coral marks the strongest peak,
  shown as a percentage of Cava's automatic scale. Without Cava, the
  display switches to a CPU-driven simulation labeled `SIMULATED`.
- **TET // SYSTEM // VITALS** — real readings from `rail/poll.sh`: GPU
  (temp + util) and GPU - VRAM, CPU (temp + util) and MEM, NET throughput,
  DISK read/write rates plus usage percent, and UPTIME. GPU rows hide when
  `nvidia-smi` reports nothing.
- **TRACE // LOAD** — a rolling two-minute CPU/MEM trace with NET ticks.
- **SCIENCE // RESEARCH** — the Factorio addon's effective-science-per-minute
  trace (raw packs/min multiplied by lab drain, module and research
  productivity, so it reads above the game's own packs/min), the technology
  under research, and its progress (see below).
- **AGENTS // LIVE** — running and recent chats across Devin, Codex,
  OpenCode, Claude Code, Pi and Hermes (see below).
- **PROCESS // TOP LOAD** — the five heaviest apps by live CPU%
  (`rail/ui/procs.py`, top-style deltas summed across each app's
  processes), one 64px square per app with its name, CPU% and memory RSS.
  All five fit in one row. Cards keep their space; agent transcript summaries
  shorten first when the rail is full.

The hook installs an autostart block and starts the rail when the theme is
applied. To run it manually:

```bash
quickshell -p ~/.config/omarchy/themes/oblivion-signal/rail
```

For autostart without the hook, add to `~/.config/hypr/autostart.lua`:

```lua
o.exec_on_start("quickshell -p " .. (os.getenv("HOME") or "") .. "/.config/omarchy/themes/oblivion-signal/rail")
```

The rail assumes ~400px of right `gaps_out` (see
`~/.config/hypr/monitors.lua`); on other workspaces or screens without the
reservation it draws over windows at the right edge.

#### AGENTS // LIVE

`rail/ui/agents` is a compiled Rust helper (source in
`rail/ui/agents-rs/`) that polls every 1.5s and emits one JSON line per
tick; the module renders up to 13 running and recent chats, live ones
first, each as `AGENT — session` over your latest prompt (`> …`) and, when
space allows, the model's last few lines. The header counts live chats and
total chats; at least one recent chat per agent is kept so idle agents
stay visible. Rebuild it after changing the source:

```bash
cargo build --release --manifest-path rail/ui/agents-rs/Cargo.toml
cp rail/ui/agents-rs/target/release/agents rail/ui/agents
```

- **Devin** — `~/.local/share/devin/cli/session_locks/<slug>.lock` holds the
  session PID; a live `devin` process means running. Recent chats come from
  `sessions.db`; text comes from the newest assistant segment in
  `message_nodes` (the transcript as fallback), and recency sorts on the
  newest message node, so mid-turn writes count.
- **Codex** — live `codex` TUI processes map to
  `~/.codex/sessions/**/rollout-*-<uuid>.jsonl`. T3's shared `codex
  app-server` is not a chat itself; its live threads are the rollout files
  written within the last two minutes, and older rollouts supply recent
  chats. Both the old `user_message` / `agent_message` / `task_complete`
  format and the newer `response_item` message format are parsed.
- **OpenCode** — recent non-archived rows in
  `~/.local/share/opencode/opencode.db` (`session_v2`), with the latest
  user text and assistant text parts from `session_message`/`session_part`;
  rows with `time_busy` newer than `time_idle` are live.
- **Claude Code** — live `claude` processes map via `--session-id` /
  `--resume` (or their working directory fallback) to
  `~/.claude/projects/*/<session-id>.jsonl`; older transcripts supply
  recent chats. Reads the last non-meta user prompt and assistant text
  blocks.
- **Pi** — live `pi` processes map via `--session` / `--session-id` (or the
  working directory's newest session file) under
  `~/.pi/agent/sessions/<project>/`; older session files supply recent
  chats. Reads the latest user message and assistant text blocks,
  preferring the session's display name.
- **Hermes** — live entries in `~/.hermes/runtime/active_sessions.json` and
  recently active unended rows in `~/.hermes/state.db` (`sessions`); older
  non-cron sessions supply recent chats, with the latest messages from
  `messages`.

#### SCIENCE // RESEARCH

`factorio/oblivion-science-signal/` is a Factorio 2.1 addon that sends each
sample as a UDP datagram to `127.0.0.1:34200`: the current research and its
progress, the effective research rate — technology units completed per
minute, measured from progress deltas so lab speed, productivity and drain
bonuses are all included — and every science pack's physical consumption
per minute (read from the item production statistics, where the GUI's
consumption side is the API's `output` category). Science packs are
discovered from every technology's research ingredients, so modded and
Space Age packs come along.

UDP needs a launch flag to work — set the game's launch options (Steam →
Properties → Launch Options) to:

```
--enable-lua-udp 34199 %command%
```

If your launch options already wrap `%command%` (e.g. `gamemoderun`,
`LD_PRELOAD=…`), keep the wrappers first and put the flag **after**
`%command%` — it belongs to Factorio's argv, not the wrapper's.

The channel is two-way: `rail/ui/science.py` ACKs every datagram back to
the game's port, and the mod only appends to `oblivion-science.jsonl` while
no ACKs are arriving — so the file is a live fallback, not a second copy,
and killing the listener resumes file writes within seconds. On the rail
side the listener tails the file until the first datagram proves UDP is
live, then sticks with it. Without the flag `send_udp`/`recv_udp` silently
do nothing and nothing breaks. It emits
`{"stale": true}` when samples go quiet — and the panel graphs the last ten
minutes of effective
SPM (readout: raw packs/min `>` effective units/min `espm`), with a column
per pack under the trace showing raw pack consumption,
each marked with that pack's own icon. The listener finds the icon in the
local install (following the running game's binary back to its `data/`
directory, then the usual Steam and standalone paths, then mod folders),
crops the sheet's first 64×64 frame into
`~/.cache/oblivion-signal/science-icons/`, and hands the rail those paths —
Wube's art is read from the install and never vendored into this repo. When no
icon is found, the column falls back to a letter: the colour's letter for
base-game packs (R red, G green, G grey, B blue, P purple, Y yellow, W white)
and the science's letter for Space Age packs (M metallurgic, E
electromagnetic, A agricultural, C cryogenic, P promethium). Install the addon
by linking it into the mod directory:

```bash
ln -sfn ~/.config/omarchy/themes/oblivion-signal/factorio/oblivion-science-signal \
  ~/.factorio/mods/oblivion-science-signal
```

Factorio only loads mods at startup, so restart the game after installing;
adding it to an existing save prompts the usual mods-changed confirmation.
Until the game is running the panel reads `NO SIGNAL`.

### Bar workspaces plugin (optional)

`plugins/oblivion.workspaces/` is a clone of the built-in `omarchy.workspaces`
bar widget. Workspace numbers run from `01` to `10`. The focused workspace
has a bright cyan number and a 2px underline. Urgent workspaces flicker
coral. The hook links it into
`~/.config/omarchy/plugins/` and swaps it into the bar slot of the stock
widget; switching themes restores the stock widget. Manual install:

```bash
ln -sfn ~/.config/omarchy/themes/oblivion-signal/plugins/oblivion.workspaces ~/.config/omarchy/plugins/oblivion.workspaces
omarchy-shell shell rescanPlugins
omarchy plugin enable oblivion.workspaces
```

### Boot surfaces (optional, need sudo)

`limine/limine.conf` recolors the Limine boot menu to the palette
(branding `OBLIVION SIGNAL`, steel-blue UI, dusty crimson errors). Merge
its palette/branding lines into `/boot/limine.conf` (or wherever your
Limine config lives) and run `omarchy-refresh-limine`.

Plymouth boot splash:

```bash
omarchy plymouth set '#0D141C' '#B5D2E3' ~/.config/omarchy/themes/oblivion-signal/plymouth/logo.png
```

## Files

| File | Purpose |
| --- | --- |
| `colors.toml` | Palette and semantic color roles |
| `shell.toml` | Shell surface overrides — bar, controls, popups, notifications, launcher, lock, spacing |
| `hyprland.lua` | Hyprland treatment — 1px cyan active border, teal inactive, no shadows, mechanical animations (stripped by `omarchy theme install`; see above) |
| `icons.theme` | Icon theme name (`oblivion-signal`) |
| `icons/oblivion-signal/` | Custom monoline icon set, inherits Papirus-Dark |
| `rail/` | Standalone Quickshell telemetry rail — signal trace, vitals, load trace, live agents (see above) |
| `factorio/oblivion-science-signal/` | Factorio 2.1 addon writing science telemetry for the rail |
| `plugins/oblivion.workspaces/` | Bar-widget clone of `omarchy.workspaces` — padded readouts, active underline |
| `plugins/oblivion.lock/` | Luna clock, orbital indicator and local lock plugin installer |
| `hooks/theme-set.d/oblivion-signal` | Automation hook — font, GTK CSS, icons, cursor, plugin swap, rail lifecycle |
| `gtk.css` / `gtk3.css` | libadwaita / GTK3 overrides, installed by the theme-set hook |
| `btop.theme` | btop color scheme |
| `chromium.theme` | Chromium browser tint |
| `limine/limine.conf` | Bootloader palette + branding |
| `plymouth/logo.svg` / `.png` | Boot splash reticle mark |
| `backgrounds/` | Original dot lattice and its SVG source, plus Luna and Wave wallpapers |
| `preview.png` / `preview-unlock.png` | Theme picker previews |
| `screenshots/` | README screenshots |

## Palette

| Role | Color | Use |
| --- | --- | --- |
| Void | `#080D13` / `#0D141C` | Desktop ground, inactive space |
| Structural slate | `#2C4A61` | Quiet rules, inactive ticks, grid structure |
| Muted data | `#5F7F93` | Secondary labels, non-active readings |
| Steel ice-blue | `#6FA8CC` | Selection, focus, live datum, active border |
| Bright readout | `#B5D2E3` / `#A3CFE3` | Primary text, hero value |
| Dusty crimson | `#A6455C` / `#C4705C` | Anomaly, limit, urgent action only |
| Caution | `#D8D9A8` | Occasional warning datum; never a general accent |

## License

MIT — see [LICENSE](LICENSE).
