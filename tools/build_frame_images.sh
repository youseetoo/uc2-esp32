#!/usr/bin/env bash
# Build firmware images as the frame firmware server publishes them. CI and the Pi both use this.
#
#   tools/build_frame_images.sh                every image of the FRAME
#   tools/build_frame_images.sh ENV [ENV ...]  only these PlatformIO environments
#
# Writes to build/fw-images/:
#   esp32_<ENV>[_mot<axis>].bin         app image, for updates (USB at 0x10000, or over CAN)
#   esp32_<ENV>[_mot<axis>]_merged.bin  whole flash from 0x0, for a new or dead board only: it wipes
#                                       the stored node id, position and end-switch lock
#   version.json                        version, commit, size and sha256 of every image
#
# Needs platformio (6.2.0) and ccache on the PATH. One build at a time per checkout: every
# environment copies its PinConfig.h to main/PinConfig.h. A failed environment does not stop the
# others; the script then ends with 1.
set -euo pipefail
cd "$(dirname "$0")/.."

OUT=build/fw-images
ENVS=("$@")
if [[ $# -eq 0 ]]; then
  ENVS=(UC2_canopen_{master,slave_{led,motor,laser,gpio,gpio_led,ledpanel}}_release)
fi

CORE="$(pio system info --json-output | python3 -c 'import json,sys; print(json.load(sys.stdin)["core_dir"]["value"])')"
mkdir -p "$OUT"
failed=()

build() { # ENV [AXIS]
  local env="$1" axis="${2:-}" name="esp32_$1${2:+_mot$2}" dir=".pio/build/$1"
  echo "==> $name"
  UC2_CAN_AXIS="$axis" pio run -e "$env" ${PIO_JOBS:+-j "$PIO_JOBS"} || return 1
  cp "$dir/firmware.bin" "$OUT/$name.bin"

  # Chip and offsets come from the build itself: the chip id is byte 12 of the image header, and
  # boot_app0 belongs where this board's partition table has otadata (the master has none; a fixed
  # address would land in its stored settings).
  local chip boot otadata
  read -r chip boot otadata < <(python3 - "$dir/firmware.bin" "$dir/partitions.bin" <<'PY'
import struct, sys
chip = open(sys.argv[1], "rb").read(13)[12]
table = open(sys.argv[2], "rb").read()
rows = [table[i:i + 32] for i in range(0, len(table), 32)]
otadata = [hex(struct.unpack("<I", r[4:8])[0]) for r in rows if r[:4] == b"\xaa\x50\x01\x00"]
print(*{0: ("esp32", "0x1000"), 5: ("esp32c3", "0x0"), 9: ("esp32s3", "0x0")}[chip], *otadata[:1])
PY
)
  # Flash mode, frequency and size stay as compiled into the bootloader, as "pio run -t upload"
  # flashes them; forcing other values gave boards that did not start.
  pio pkg exec -p tool-esptoolpy -- esptool.py --chip "$chip" merge_bin -o "$OUT/${name}_merged.bin" \
    --flash_mode keep --flash_freq keep --flash_size keep \
    "$boot" "$dir/bootloader.bin" 0x8000 "$dir/partitions.bin" \
    ${otadata:+"$otadata" "$CORE/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin"} \
    0x10000 "$dir/firmware.bin"
}

for env in "${ENVS[@]}"; do
  axes=("")
  # The motor image exists once per axis, and once without: node 11 until NVS says otherwise
  [[ "$env" == *canopen_slave_motor* ]] && axes=("" A X Y Z)
  for axis in "${axes[@]}"; do
    build "$env" "$axis" || failed+=("$env${axis:+ $axis}")
  done
done

python3 tools/write_fw_manifest.py "$OUT" \
  --version "$(sed -n 's/^#define UC2_FW_VERSION "\(.*\)"$/\1/p' main/uc2_fw_version.h)" \
  --commit "$(git rev-parse HEAD)" \
  --commit-time "$(TZ=UTC git show -s --format=%ad --date=format-local:'%Y-%m-%dT%H:%M:%SZ' HEAD)"

if [[ ${#failed[@]} -gt 0 ]]; then
  printf 'FAILED: %s\n' "${failed[@]}"
  exit 1
fi
