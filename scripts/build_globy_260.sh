#!/usr/bin/env bash
# ==============================================================================
# Globy Pro (V1) & Globy Duo (V2) Unified Release Build Script
#   - v1 -> Globy Pro (sdkconfig.jiuchuan_v1, PROJECT_VER=2.6.2)
#   - v2 -> Globy Duo (sdkconfig.jiuchuan_v2, PROJECT_VER=2.6.2-V2)
# Usage: ./scripts/build_globy_260.sh [v1|v2|all] [mac-origin|mac-plus-1|all]
# ==============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
DIST_DIR="$PROJECT_DIR/dist"

TARGET_VARIANT="${1:-all}"   # v1 | v2 | all
MAC_MODE="${2:-all}"         # mac-origin | mac-plus-1 | all
FW_VER="2.6.2"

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

merge_full() {
  local bdir="$1"
  local assets="$2"
  local out="$3"
  python -m esptool --chip esp32s3 merge-bin \
    -o "$out" \
    --flash-mode dio --flash-size 16MB --flash-freq 80m \
    0x0 "$bdir/bootloader/bootloader.bin" \
    0x8000 "$bdir/partition_table/partition-table.bin" \
    0xd000 "$bdir/ota_data_initial.bin" \
    0x20000 "$bdir/xiaozhi.bin" \
    0x800000 "$assets"
}

build_variant() {
  local variant="$1"
  local mac_mode="$2"
  local build_dir=""
  local board_cfg=""
  local proj_ver="$FW_VER"

  if [[ "$variant" == "v1" ]]; then
    build_dir="build_v1"
    board_cfg="sdkconfig.jiuchuan_v1"
    proj_ver="$FW_VER"
  elif [[ "$variant" == "v2" ]]; then
    build_dir="build_v2"
    board_cfg="sdkconfig.jiuchuan_v2"
    proj_ver="${FW_VER}-V2"
  else
    echo "Unknown variant: $variant (expected v1 | v2 | all)"
    exit 1
  fi

  local defaults="sdkconfig.defaults;sdkconfig.defaults.esp32s3;sdkconfig.globy.defaults;$board_cfg"
  if [[ "$mac_mode" == "mac-plus-1" ]]; then
    defaults="$defaults;sdkconfig.mac_plus_1"
    build_dir="${build_dir}_mac1"
  fi

  echo "=== Building $variant ($mac_mode, PROJECT_VER=$proj_ver) in $build_dir ==="
  (
    cd "$PROJECT_DIR"
    idf.py -B "$build_dir" \
      -D "SDKCONFIG=$build_dir/sdkconfig" \
      -D "SDKCONFIG_DEFAULTS=$defaults" \
      -D "IDF_TARGET=esp32s3" \
      -D "PROJECT_VER=$proj_ver" \
      build
  )

  if [[ "$variant" == "v1" ]]; then
    if [[ "$mac_mode" == "mac-plus-1" ]]; then
      # V1 OTA must come from build_v1_mac1 (CONFIG_CHANGED_MAC_ADDRESS=y) so both MAC and MAC+1 work.
      cp "$PROJECT_DIR/$build_dir/xiaozhi.bin" "$DIST_DIR/Globy_Pro_v${FW_VER}_V1_OTA_MAC_and_MAC+1.bin"
      merge_full "$PROJECT_DIR/$build_dir" "$PROJECT_DIR/assets_bin/Assets-Beige-HiTelly.bin" "$DIST_DIR/Globy_Pro_v${FW_VER}_V1_mac-plus-1_Beige_Full_0x0.bin"
      merge_full "$PROJECT_DIR/$build_dir" "$PROJECT_DIR/assets_bin/Assets-Rose-HiTelly.bin" "$DIST_DIR/Globy_Pro_v${FW_VER}_V1_mac-plus-1_Rose_Full_0x0.bin"
    else
      merge_full "$PROJECT_DIR/$build_dir" "$PROJECT_DIR/assets_bin/Assets-Beige-HiTelly.bin" "$DIST_DIR/Globy_Pro_v${FW_VER}_V1_mac-origin_Beige_Full_0x0.bin"
      merge_full "$PROJECT_DIR/$build_dir" "$PROJECT_DIR/assets_bin/Assets-Rose-HiTelly.bin" "$DIST_DIR/Globy_Pro_v${FW_VER}_V1_mac-origin_Rose_Full_0x0.bin"
    fi
  else
    cp "$PROJECT_DIR/$build_dir/xiaozhi.bin" "$DIST_DIR/Globy_Duo_v${FW_VER}-V2_OTA.bin"
    merge_full "$PROJECT_DIR/$build_dir" "$PROJECT_DIR/assets_bin/Assets-Rose-HiTelly.bin" "$DIST_DIR/Globy_Duo_v${FW_VER}-V2_${mac_mode}_Pink_Full_0x0.bin"
    merge_full "$PROJECT_DIR/$build_dir" "$PROJECT_DIR/assets_bin/Assets-Yellow-HiTelly.bin" "$DIST_DIR/Globy_Duo_v${FW_VER}-V2_${mac_mode}_Yellow_Full_0x0.bin"
  fi
}

case "$TARGET_VARIANT" in
  v1)
    if [[ "$MAC_MODE" == "all" ]]; then
      build_variant "v1" "mac-origin"
      build_variant "v1" "mac-plus-1"
    else
      build_variant "v1" "$MAC_MODE"
    fi
    ;;
  v2)
    [[ "$MAC_MODE" == "all" ]] && MAC_MODE="mac-origin"
    build_variant "v2" "$MAC_MODE"
    ;;
  all)
    if [[ "$MAC_MODE" == "all" ]]; then
      build_variant "v1" "mac-origin"
      build_variant "v1" "mac-plus-1"
      build_variant "v2" "mac-origin"
    else
      build_variant "v1" "$MAC_MODE"
      build_variant "v2" "$MAC_MODE"
    fi
    ;;
  *)
    echo "Usage: $(basename "$0") [v1|v2|all] [mac-origin|mac-plus-1|all]"
    exit 1
    ;;
esac

echo "=== Output artifacts in $DIST_DIR ==="
ls -lh "$DIST_DIR"/*.bin
