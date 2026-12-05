# Globy Pro (V1) & Globy Duo (V2) — `jiuchuan-s3-globy`

Board support package for both **Globy Pro (Jiuchuan S3 V1)** and **Globy Duo (Jiuchuan S3 V2)**.

## Hardware Variants

| Variant | Product Name | Kconfig | Audio Codec | Power & Charging | Power Button `GPIO3` |
|---|---|---|---|---|---|
| **V1** | **Globy Pro** | `CONFIG_JIUCHUAN_S3_V1=y` (`sdkconfig.jiuchuan_v1`) | `Es8311AudioCodec` (1-Mic) | `PWR_EN=GPIO5`, `PWR_ADC=GPIO4` | Internal `INPUT_PULLDOWN` |
| **V2** | **Globy Duo** | `CONFIG_JIUCHUAN_S3_V2=y` (`sdkconfig.jiuchuan_v2`) | `JiuchuanAudioCodec` (`ES8311 + ES7210`) | `PWR_EN=GPIO15`, `VBAT=GPIO4`, `VBUS=GPIO5`, `DONE=GPIO16` | External pulldown (`GPIO_PULLDOWN_DISABLE`) |

## Build & Release

```bash
# Build all 8 v2.6.2 artifacts (V1 Globy Pro + V2 Globy Duo) into dist/
./scripts/build_globy_260.sh all

# Build only Globy Duo (V2): OTA + Pink/Yellow Full 0x0
./scripts/build_globy_260.sh v2 mac-origin
```

See [docs/GLOBY_V2.6.2_OVERVIEW.md](../../../docs/GLOBY_V2.6.2_OVERVIEW.md) for full architecture, OTA separation rules, and audio/UI details.
