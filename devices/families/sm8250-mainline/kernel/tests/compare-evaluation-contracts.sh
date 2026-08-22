#!/usr/bin/env bash
set -euo pipefail

if (($# != 2)); then
  echo "usage: $0 OLD_TREE NEW_TREE" >&2
  exit 2
fi
old_tree=$(realpath "$1")
new_tree=$(realpath "$2")

eval_json() {
  local tree=$1 expression=$2
  (cd "$tree" && nix-instantiate --eval --strict --json -E "$expression")
}

host_expr='let e = import ./lib/eval-with-configuration.nix { device = "uefi-x86_64"; configuration = []; }; in { device = e.config.mobile.device.name; systemType = e.config.mobile.system.type; kernel = e.config.mobile.boot.stage-1.kernel.package.name; output = e.config.mobile.outputs.default.name; }'
target_expr='let e = import ./lib/eval-with-configuration.nix { device = "oneplus-instantnoodle"; system = "aarch64-linux"; configuration = []; }; in { device = e.config.mobile.device.name; systemType = e.config.mobile.system.type; ab = e.config.mobile.system.android.ab_partitions; headerVersion = e.config.mobile.system.android.bootimg.header_version; pageSize = e.config.mobile.system.android.bootimg.flash.pagesize; dtbOffset = e.config.mobile.system.android.bootimg.dtb_offset; kernelTarget = e.config.mobile.boot.stage-1.kernel.package.target; }'

old_host=$(eval_json "$old_tree" "$host_expr")
new_host=$(eval_json "$new_tree" "$host_expr")
[[ "$old_host" == "$new_host" ]] || {
  printf 'FAIL: unaffected uefi-x86_64 contract changed\nold: %s\nnew: %s\n' "$old_host" "$new_host" >&2
  exit 1
}

old_target=$(eval_json "$old_tree" "$target_expr")
new_target=$(eval_json "$new_tree" "$target_expr")
[[ "$old_target" == "$new_target" ]] || {
  printf 'FAIL: OnePlus 8 boot-image contract changed\nold: %s\nnew: %s\n' "$old_target" "$new_target" >&2
  exit 1
}

printf 'PASS: unaffected host output and OnePlus 8 boot-image contracts are unchanged\n'
