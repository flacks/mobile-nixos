#!/usr/bin/env bash
set -euo pipefail

kernel_dir=${1:-$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)}
dts_patch="$kernel_dir/patches/0001-arm64-dts-qcom-add-minimal-OnePlus-8-support.patch"

python3 - "$dts_patch" <<'PY'
import pathlib
import re
import sys

patch = pathlib.Path(sys.argv[1]).read_text()
marker = "+++ b/arch/arm64/boot/dts/qcom/sm8250-oneplus-instantnoodle.dts\n"
section = patch[patch.index(marker) + len(marker):]
match = re.match(r"@@ -0,0 \+1,(\d+) @@\n", section)
if not match:
    raise SystemExit("FAIL: generated instantnoodle DTS hunk header is missing")
declared = int(match.group(1))
payload = section[match.end():]
for boundary in ("\ndiff --git ", "\n-- \n"):
    if boundary in payload:
        payload = payload.split(boundary, 1)[0]
actual = sum(1 for line in payload.splitlines() if line.startswith("+"))
if actual != declared:
    raise SystemExit(
        f"FAIL: generated instantnoodle DTS hunk declares {declared} lines but contains {actual}"
    )
PY

fail() {
  printf 'FAIL: %s\n' "$*" >&2
  exit 1
}

require_literal() {
  local marker=$1
  grep -Fq -- "$marker" "$dts_patch" || fail "QCA6390 DTS contract lacks: $marker"
}

require_literal $'+\tqca6390-pmu {'
require_literal $'+\t\tcompatible = "qcom,qca6390-pmu";'
require_literal $'+\t\twlan-enable-gpios = <&tlmm 20 GPIO_ACTIVE_HIGH>;'
require_literal $'+\t\tbt-enable-gpios = <&tlmm 21 GPIO_ACTIVE_HIGH>;'
require_literal $'+&pcieport0 {'
require_literal $'+\twifi@0 {'
require_literal $'+\t\tcompatible = "pci17cb,1101";'
require_literal $'+&uart6 {'
require_literal $'+\tbluetooth {'
require_literal $'+\t\tcompatible = "qcom,qca6390-bt";'

if grep -Fq $'+\tqca639x: qca639x {' "$dts_patch"; then
  fail 'legacy qca639x power-domain node still competes for WLAN GPIO20'
fi
if grep -Fq $'+\t\twlan-en-gpios = <&tlmm 20 GPIO_ACTIVE_HIGH>;' "$dts_patch"; then
  fail 'legacy wlan-en GPIO consumer still competes with qca6390-pmu'
fi
if [[ $(grep -Fc $'+\t\twlan-enable-gpios = <&tlmm 20 GPIO_ACTIVE_HIGH>;' "$dts_patch") -ne 1 ]]; then
  fail 'QCA6390 PMU must be the sole WLAN-enable GPIO20 owner'
fi

printf 'PASS: single QCA6390 PMU with Wi-Fi and Bluetooth consumers verified\n'
