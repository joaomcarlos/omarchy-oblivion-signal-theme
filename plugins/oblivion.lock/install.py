#!/usr/bin/env python3
"""Build a local lock view from the installed Omarchy release. Activation is separate."""

import json
import shutil
import subprocess
import tempfile
from pathlib import Path

plugin_id = "oblivion.lock"
plugins = Path.home() / ".config/omarchy/plugins"
target = plugins / plugin_id
catalog = json.loads(subprocess.check_output(["omarchy-plugin-catalog"]))
stock = next(p for p in catalog if p["id"] == "omarchy.lock" and p["firstParty"])
source = Path(stock["sourceDir"])
manifest = json.loads((source / "manifest.json").read_text())
view = (source / "LockView.qml").read_text()

# Leave the stock wallpaper decoded and remove its blur only when the dial loads.
effect = "    MultiEffect {\n      anchors.fill: wallpaper\n      source: wallpaper\n"
mouse = "    MouseArea {\n      anchors.fill: parent\n      hoverEnabled: true\n"
if view.count(effect) != 1 or view.count(mouse) != 1 or manifest["entryPoints"]["service"] != "Service.qml":
    raise SystemExit("Unrecognized Omarchy lock layout. Leaving the installed plugin untouched.")

overlay = '''    Loader {
      id: luna
      anchors.fill: parent
      enabled: false
      active: root.loadBackground && root.backgroundPath.endsWith("/oblivion-signal_luna.png")
      source: "Luna.qml"
      readonly property bool checking: root.authenticatingPassword
      readonly property bool failed: root.errorState
    }

'''
view = view.replace(effect, effect + "      visible: luna.status !== Loader.Ready\n")
view = view.replace(mouse, overlay + mouse)
manifest["id"] = plugin_id
manifest["name"] = "Oblivion Signal • Luna"
manifest["omarchy"]["clonedFrom"] = "omarchy.lock"

plugins.mkdir(parents=True, exist_ok=True)
if target.is_symlink() or (target.exists() and not (target / ".luna").is_file()):
    raise SystemExit(f"Refusing to overwrite {target}")
if target.exists():
    installed = json.loads(subprocess.check_output(["omarchy-plugin-list", "--json"]))
    if any(p["id"] == plugin_id and p["enabled"] for p in installed):
        raise SystemExit("Switch back first with 'omarchy plugin enable omarchy.lock'.")

with tempfile.TemporaryDirectory(dir=plugins.parent) as tmp:
    stage = Path(tmp) / plugin_id
    shutil.copytree(source, stage)
    (stage / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    (stage / "LockView.qml").write_text(view)
    shutil.copyfile(Path(__file__).with_name("Luna.qml"), stage / "Luna.qml")
    (stage / ".luna").touch()
    if target.exists():
        target.rename(Path(tmp) / "old")
    try:
        stage.rename(target)
    except OSError:
        if (Path(tmp) / "old").exists():
            (Path(tmp) / "old").rename(target)
        raise
print(f"Installed {target}. Rescan plugins and enable {plugin_id} to use it.")
