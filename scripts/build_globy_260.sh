#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
DIST_DIR="$PROJECT_DIR/dist"

TARGET_VARIANT="${1:-v1}"   # v1 | v2 | all
MAC_MODE="${2:-mac-origin}" # mac-origin | mac-plus-1

if [[ -f "/Users/tamtran/esp-idf-6.0.1/export.sh" ]]; then
  # shellcheck source=/dev/null
  source /Users/tamtran/esp-idf-6.0.1/export.sh >/dev/null 2>&1
elif [[ -n "${IDF_PATH:-}" && -f "$IDF_PATH/export.sh" ]]; then
  # shellcheck source=/dev/null
  source "$IDF_PATH/export.sh" >/dev/null 2>&1
else
  echo "ESP-IDF 6.0.1 export.sh not found. Set IDF_PATH."
  exit 1
fi

mkdir -p "$DIST_DIR"

build_variant() {
  local variant="$1"
  local build_dir=""
  local board_cfg=""
  local out_prefix=""

  local proj_ver="2.6.0"
  if [[ "$variant" == "v1" ]]; then
    build_dir="build_v1"
    board_cfg="sdkconfig.jiuchuan_v1"
    out_prefix="Globy_Pro_v2.6.0"
    proj_ver="2.6.0"
  elif [[ "$variant" == "v2" ]]; then
    build_dir="build_v2"
    board_cfg="sdkconfig.jiuchuan_v2"
    out_prefix="Globy_Duo_v2.6.0-V2"
    proj_ver="2.6.0-V2"
  else
    echo "Unknown variant: $variant (expected v1 | v2 | all)"
    exit 1
  fi

  local defaults="sdkconfig.defaults;sdkconfig.defaults.esp32s3;sdkconfig.globy.defaults;$board_cfg"
  if [[ "$MAC_MODE" == "mac-plus-1" ]]; then
    defaults="$defaults;sdkconfig.mac_plus_1"
    build_dir="${build_dir}_mac1"
  fi

  echo "=== Building $variant ($MAC_MODE, PROJECT_VER=$proj_ver) in $build_dir ==="
  (
    cd "$PROJECT_DIR"
    idf.py -B "$build_dir" \
      -D "SDKCONFIG=$build_dir/sdkconfig" \
      -D "SDKCONFIG_DEFAULTS=$defaults" \
      -D "IDF_TARGET=esp32s3" \
      -D "PROJECT_VER=$proj_ver" \
      build
  )

  cp "$PROJECT_DIR/$build_dir/xiaozhi.bin" "$DIST_DIR/${out_prefix}_${MAC_MODE}_OTA.bin"
  python -m esptool --chip esp32s3 merge-bin \
    -o "$DIST_DIR/${out_prefix}_${MAC_MODE}_Full_0x0.bin" \
    --flash-mode dio --flash-size 16MB --flash-freq 80m \
    0x0 "$PROJECT_DIR/$build_dir/bootloader/bootloader.bin" \
    0x8000 "$PROJECT_DIR/$build_dir/partition_table/partition-table.bin" \
    0xd000 "$PROJECT_DIR/$build_dir/ota_data_initial.bin" \
    0x20000 "$PROJECT_DIR/$build_dir/xiaozhi.bin" \
    0x800000 "$PROJECT_DIR/$build_dir/generated_assets.bin"

  echo "=== Output artifacts ==="
  ls -lh "$DIST_DIR/${out_prefix}_${MAC_MODE}_OTA.bin" "$DIST_DIR/${out_prefix}_${MAC_MODE}_Full_0x0.bin"
}

case "$TARGET_VARIANT" in
  v1|v2)
    build_variant "$TARGET_VARIANT"
    ;;
  all)
    build_variant "v1"
    build_variant "v2"
    ;;
  *)
    echo "Usage: $(basename "$0") [v1|v2|all] [mac-origin|mac-plus-1]"
    exit 1
    ;;
esac
