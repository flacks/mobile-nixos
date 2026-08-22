#!/usr/bin/env bash
set -euo pipefail

kernel_dir=${1:-$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)}
panel="$kernel_dir/patches/0002-drm-panel-add-Samsung-AMB655UV01-support.patch"
audio="$kernel_dir/patches/0003-ASoC-codecs-add-TFA9872-and-TFA9874-support.patch"

require_literal() {
  local needle=$1 file=$2
  grep -Fq -- "$needle" "$file" || {
    printf 'FAIL: %s does not contain: %s\n' "$file" "$needle" >&2
    exit 1
  }
}

require_literal $'+\tctx->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);' "$panel"
require_literal $'+\tif (IS_ERR(ctx->reset_gpio))' "$panel"
require_literal $'+\t\tret = regulator_bulk_enable(ARRAY_SIZE(ctx->supplies), ctx->supplies);' "$panel"
require_literal $'+\tdisable_ret = regulator_bulk_disable(ARRAY_SIZE(ctx->supplies),' "$panel"
require_literal $'+\tctx->prepared = true;' "$panel"
require_literal $'+\tbool supplies_enabled;' "$panel"
require_literal $'+\tif (!ctx->supplies_enabled) {' "$panel"
require_literal $'+\tif (!disable_ret)' "$panel"
require_literal $'+\t\tctx->supplies_enabled = false;' "$panel"
require_literal $'+\tret = devm_add_action_or_reset(dev, samsung_amb655uv01_disable_supplies,' "$panel"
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
