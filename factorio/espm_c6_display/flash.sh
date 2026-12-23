#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 ]]; then
  echo "usage: $0 /dev/serial/by-id/usb-...-if00" >&2
  exit 2
fi

port=$1
script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
build_dir=${BUILD_DIR:-/tmp/espm-c6-display-build}
fqbn='m5stack:esp32:m5stack_nano_c6:CDCOnBoot=cdc,CPUFreq=160,FlashSize=8M,PartitionScheme=default_8MB'
upstream_commit=643e6d1a0673190658bfc149c97ff8218daf2973
cache_root=${XDG_CACHE_HOME:-$HOME/.cache}/oblivion-espm-c6
upstream=$cache_root/ESP32-C6-Touch-LCD-1.47

mkdir -p "$cache_root"
if [[ ! -d $upstream/.git ]]; then
  git clone --depth 1 https://github.com/waveshareteam/ESP32-C6-Touch-LCD-1.47 "$upstream"
fi
if [[ $(git -C "$upstream" rev-parse HEAD) != "$upstream_commit" ]]; then
  git -C "$upstream" fetch --depth 1 origin "$upstream_commit"
  git -C "$upstream" checkout -q --detach "$upstream_commit"
fi
libraries=$upstream/examples/arduino/libraries

esptool_bin=''
for candidate in esptool /home/jc/.local/share/mise/installs/python/3.15.0/bin/esptool; do
  if "$candidate" version >/dev/null 2>&1; then
    esptool_bin=$candidate
    break
  fi
done

if [[ -z $esptool_bin ]]; then
  echo "refusing to flash: no working esptool found for the ESP32-C6 preflight" >&2
  exit 1
fi

probe=$("$esptool_bin" --port "$port" flash-id 2>&1 || true)
printf '%s\n' "$probe"
if [[ $probe != *ESP32-C6* ]]; then
  echo "refusing to flash: target did not identify as ESP32-C6" >&2
  exit 1
fi

arduino-cli compile --fqbn "$fqbn" --libraries "$libraries" --build-path "$build_dir" "$script_dir"
arduino-cli upload --fqbn "$fqbn" --input-dir "$build_dir" --port "$port"
