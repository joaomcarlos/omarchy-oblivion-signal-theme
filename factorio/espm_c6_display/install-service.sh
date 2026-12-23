#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 ]]; then
  echo "usage: $0 /dev/serial/by-id/usb-...-if00" >&2
  exit 2
fi

port=$1
if [[ $port != /dev/serial/by-id/* ]]; then
  echo "use the persistent /dev/serial/by-id path, not a numbered tty" >&2
  exit 2
fi
if [[ ! -e $port ]]; then
  echo "serial path does not exist: $port" >&2
  exit 1
fi

script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
unit_dir=$HOME/.config/systemd/user
unit=$unit_dir/oblivion-espm-c6.service
mkdir -p "$unit_dir"

cat >"$unit" <<EOF
[Unit]
Description=Oblivion research ESPM display feeder
After=default.target

[Service]
Type=simple
ExecStart=/usr/bin/python3 $script_dir/feed.py $port
Restart=always
RestartSec=2

[Install]
WantedBy=default.target
EOF

systemctl --user daemon-reload
systemctl --user enable --now oblivion-espm-c6.service
systemctl --user --no-pager --full status oblivion-espm-c6.service | sed -n '1,16p'
