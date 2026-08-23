#!/usr/bin/env bash
set -euo pipefail

kernel_dir=${1:-$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)}
panel_base="$kernel_dir/patches/0002-drm-panel-add-Samsung-AMB655UV01-support.patch"
panel_update="$kernel_dir/patches/0004-drm-panel-update-AMB655UV01-command-sequence.patch"
audio="$kernel_dir/patches/0003-ASoC-codecs-add-TFA9872-and-TFA9874-support.patch"

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
panel="$tmp/drivers/gpu/drm/panel/panel-samsung-amb655uv01.c"
mkdir -p "$(dirname -- "$panel")"
python3 - "$panel_base" "$panel" <<'PY'
import pathlib
import sys

patch = pathlib.Path(sys.argv[1]).read_text()
marker = "+++ b/drivers/gpu/drm/panel/panel-samsung-amb655uv01.c\n"
section = patch[patch.index(marker) + len(marker):]
lines = []
for line in section.splitlines():
    if line.startswith("diff --git "):
        break
    if line.startswith("@@ "):
        continue
    if line.startswith("+") and not line.startswith("+++"):
        lines.append(line[1:])
pathlib.Path(sys.argv[2]).write_text("\n".join(lines) + "\n")
PY
patch -d "$tmp" -p1 --fuzz=0 < "$panel_update" >/dev/null

require_literal() {
  local needle=$1 file=$2
  grep -Fq -- "$needle" "$file" || {
    printf 'FAIL: %s does not contain: %s\n' "$file" "$needle" >&2
    exit 1
  }
}

require_literal $'\tctx->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);' "$panel"
require_literal $'\tif (IS_ERR(ctx->reset_gpio))' "$panel"
require_literal $'\t\tret = regulator_bulk_enable(ARRAY_SIZE(ctx->supplies), ctx->supplies);' "$panel"
require_literal $'\tdisable_ret = regulator_bulk_disable(ARRAY_SIZE(ctx->supplies),' "$panel"
require_literal $'\tctx->prepared = true;' "$panel"
require_literal $'\tbool supplies_enabled;' "$panel"
require_literal $'\tstruct regulator_bulk_data supplies[3];' "$panel"
require_literal $'\tif (!ctx->supplies_enabled) {' "$panel"
require_literal $'\tif (!disable_ret)' "$panel"
require_literal $'\t\tctx->supplies_enabled = false;' "$panel"
require_literal $'\tret = devm_add_action_or_reset(dev, samsung_amb655uv01_disable_supplies,' "$panel"
require_literal $'\tctx->supplies[0].supply = "vddio";' "$panel"
require_literal $'\tctx->supplies[1].supply = "vdd";' "$panel"
require_literal $'\tctx->supplies[2].supply = "avdd";' "$panel"
require_literal $'\tmipi_dsi_dcs_write_seq_multi(&dsi_ctx, 0x60, 0x10);' "$panel"
python3 - "$panel" <<'PY'
import pathlib
import re
import sys

source = pathlib.Path(sys.argv[1]).read_text()
needle = "static const struct drm_display_mode samsung_amb655uv01_modes[] = {\n\t{"
if needle not in source:
    raise SystemExit("FAIL: final panel mode array lacks a nested element initializer")
clock = ".clock = (1080 + 8 + 24 + 8) * (2400 + 8 + 4 + 6) * 90 / 1000,"
if source.count(clock) != 1:
    raise SystemExit("FAIL: final panel driver must expose exactly one validated 90 Hz timing")

def function(name):
    start = source.index(f"static int {name}(")
    brace = source.index("{", start)
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise SystemExit(f"FAIL: unterminated function {name}")

for required in (
    "#include <linux/mutex.h>",
    "struct mutex dsi_lock;",
    "mutex_init(&ctx->dsi_lock);",
):
    if required not in source:
        raise SystemExit(f"FAIL: final panel driver lacks DSI serialization: {required}")

for name in (
    "samsung_amb655uv01_on",
    "samsung_amb655uv01_off",
):
    body = function(name)
    if "lockdep_assert_held(&ctx->dsi_lock);" not in body:
        raise SystemExit(f"FAIL: {name} does not require the shared DSI mutex")

for name in (
    "samsung_amb655uv01_prepare",
    "samsung_amb655uv01_unprepare",
):
    body = function(name)
    if body.count("mutex_lock(&ctx->dsi_lock);") != 1:
        raise SystemExit(f"FAIL: {name} does not acquire the shared DSI mutex exactly once")
    if body.count("mutex_unlock(&ctx->dsi_lock);") != 1:
        raise SystemExit(f"FAIL: {name} does not release the shared DSI mutex exactly once")
    unlock = body.index("mutex_unlock(&ctx->dsi_lock);")
    if any(match.start() < unlock for match in re.finditer(r"\breturn\b", body)):
        raise SystemExit(f"FAIL: {name} can return before releasing the shared DSI mutex")

for name in (
    "samsung_amb655uv01_bl_get_brightness",
):
    body = function(name)
    required = (
        "unsigned long mode_flags;",
        "mutex_lock(&ctx->dsi_lock);",
        "mode_flags = dsi->mode_flags;",
        "dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;",
        "dsi->mode_flags = mode_flags;",
        "mutex_unlock(&ctx->dsi_lock);",
    )
    for marker in required:
        if body.count(marker) != 1:
            raise SystemExit(f"FAIL: {name} does not contain exactly one: {marker}")
    positions = [body.index(marker) for marker in required[1:]]
    if positions != sorted(positions):
        raise SystemExit(f"FAIL: {name} does not serialize capture, transfer-state change, restore, and unlock")
    unlock = body.index("mutex_unlock(&ctx->dsi_lock);")
    if any(match.start() < unlock for match in re.finditer(r"\breturn\b", body)):
        raise SystemExit(f"FAIL: {name} can return before restoring state and releasing the DSI mutex")

helper_name = "samsung_amb655uv01_set_brightness_locked"
if f"static int {helper_name}(" not in source:
    raise SystemExit("FAIL: final panel driver lacks a locked cached-brightness helper")
helper = function(helper_name)
for marker in (
    "lockdep_assert_held(&ctx->dsi_lock);",
    "mode_flags = dsi->mode_flags;",
    "mipi_dsi_dcs_set_display_brightness_large(dsi, brightness);",
    "dsi->mode_flags = mode_flags;",
):
    if marker not in helper:
        raise SystemExit(f"FAIL: locked brightness helper lacks: {marker}")
restore = helper.index("dsi->mode_flags = mode_flags;")
if any(match.start() < restore for match in re.finditer(r"\breturn\b", helper)):
    raise SystemExit("FAIL: locked brightness helper can return before restoring DSI flags")

update = function("samsung_amb655uv01_bl_update_status")
if "if (ctx->prepared)" not in update or f"{helper_name}(ctx, brightness)" not in update:
    raise SystemExit("FAIL: brightness update does not cache requests while the panel is unprepared")
if "mipi_dsi_dcs_set_display_brightness_large" in update:
    raise SystemExit("FAIL: brightness update bypasses the shared locked helper")
if update.count("mutex_lock(&ctx->dsi_lock);") != 1 or update.count("mutex_unlock(&ctx->dsi_lock);") != 1:
    raise SystemExit("FAIL: brightness update does not hold the shared DSI mutex exactly once")
update_unlock = update.index("mutex_unlock(&ctx->dsi_lock);")
if any(match.start() < update_unlock for match in re.finditer(r"\breturn\b", update)):
    raise SystemExit("FAIL: brightness update can return before releasing the shared DSI mutex")

get_brightness = function("samsung_amb655uv01_bl_get_brightness")
if "if (!ctx->prepared)" not in get_brightness or "backlight_get_brightness(bl)" not in get_brightness:
    raise SystemExit("FAIL: brightness read does not use the cached value while unprepared")

prepare = function("samsung_amb655uv01_prepare")
if prepare.count(f"{helper_name}(") != 1 or "backlight_get_brightness(ctx->panel.backlight)" not in prepare:
    raise SystemExit("FAIL: panel prepare does not apply cached brightness")
if prepare.index(f"{helper_name}(") > prepare.index("ctx->prepared = true;"):
    raise SystemExit("FAIL: panel prepare marks prepared before applying cached brightness")
PY
require_literal $'\t\t.brightness = 400,' "$panel"
require_literal $'\t\t.max_brightness = 1023,' "$panel"
if grep -Fq 'amb655uv01_60_mode' "$panel" || grep -Fq 'get_current_mode' "$panel"; then
  echo 'FAIL: final panel driver advertises or probes an unvalidated alternate refresh mode' >&2
  exit 1
fi
if [[ $(grep -Fc '.clock = ' "$panel") -ne 1 ]]; then
  echo 'FAIL: final panel driver must advertise exactly one physically validated mode' >&2
  exit 1
fi
require_literal $'+\tu32 mcc = 0, dcvof = 0, dcvos = 0, dctrip = 0, dctrip2 = 0;' "$audio"
require_literal $'+\t\tret = tfa987x_update_field(rmap, TFA987X_DCDC_CTRL6,' "$audio"
require_literal $'+\treturn snd_soc_component_update_bits(component, TFA987X_SYS_CTRL0,' "$audio"

# Two TFA9874 fields (DCVOF and DCVOS) must both target CTRL6.
if [[ $(grep -Fc $'+\t\tret = tfa987x_update_field(rmap, TFA987X_DCDC_CTRL6,' "$audio") -lt 2 ]]; then
  echo 'FAIL: TFA9874 boost fields do not both target DCDC_CTRL6' >&2
  exit 1
fi

# Probe must not discard any direct regmap write/update result.
if grep -Eq '^\+[[:space:]]*regmap_(write|update_bits)\(' "$audio"; then
  echo 'FAIL: TFA987x probe contains unchecked regmap operations' >&2
  exit 1
fi

printf 'PASS: panel power/reset and TFA987x register safety invariants verified\n'
