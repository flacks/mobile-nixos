#!/usr/bin/env bash
set -euo pipefail
usage() {
  printf 'usage: %s ADB_SERIAL OUTPUT_DIRECTORY\n' "$0" >&2
  exit 2
}

[[ $# == 2 ]] || usage
serial=$1
out=$2

[[ $serial =~ ^[A-Za-z0-9._:-]+$ ]] || {
  printf 'invalid ADB serial\n' >&2
  exit 2
}
[[ ! -e $out ]] || {
  printf 'output path already exists: %s\n' "$out" >&2
  exit 2
}

mkdir -p "$out/device" "$out/artifacts" "$out/analysis"
adb -s "$serial" get-state | grep -Fxq device

capture() {
  local name=$1
  shift
  {
    printf '$'
    printf ' %q' "$@"
    printf '\n'
    adb -s "$serial" shell "$@"
  } >"$out/device/$name" 2>&1 || true
}

# This program expands only in the remote shell.
# shellcheck disable=SC2016
capture build-properties sh -c '
  for key in ro.baseband ro.boot.baseband ro.build.fingerprint ro.vendor.build.fingerprint ro.product.board; do
    printf "%s=" "$key"
    getprop "$key"
  done
  for svc in vendor.mdm_launcher vendor.mdm_helper vendor.rmt_storage vendor.pd_mapper vendor.qrtr-ns vendor.netmgrd; do
    printf "init.svc.%s=" "$svc"
    getprop "init.svc.$svc"
  done
'

capture modem-processes sh -c '
  ps -A -o USER,PID,PPID,NAME,ARGS 2>&1 | grep -E "mdm|rmt_storage|(^|/)ks( |$)|qrtr|pd.mapper|netmgr|qcril|port.bridge|sahara|mhi" || true
'

# shellcheck disable=SC2016
capture modem-process-metadata sh -c '
  for name in mdm_helper ks rmt_storage; do
    for pid in $(pidof "$name" 2>/dev/null); do
      echo "=== $name pid=$pid cmdline ==="
      tr "\000" " " < "/proc/$pid/cmdline" 2>/dev/null || true
      echo
      echo "=== $name pid=$pid fds ==="
      ls -l "/proc/$pid/fd" 2>&1 || true
      echo "=== $name pid=$pid maps ==="
      sed -n "1,240p" "/proc/$pid/maps" 2>&1 || true
    done
  done
'

capture modem-device-nodes sh -c '
  ls -l /dev/esoc* /dev/mhi* 2>&1 || true
'

# shellcheck disable=SC2016
capture pci-identity sh -c '
  for dev in /sys/bus/pci/devices/*; do
    [ -r "$dev/vendor" ] || continue
    vendor=$(cat "$dev/vendor")
    device=$(cat "$dev/device")
    [ "$vendor:$device" = "0x17cb:0x0306" ] || continue
    echo "device=$dev"
    for field in vendor device subsystem_vendor subsystem_device class current_link_speed current_link_width; do
      [ -r "$dev/$field" ] && printf "%s=%s\n" "$field" "$(cat "$dev/$field")"
    done
    [ -L "$dev/driver" ] && echo "driver=$(readlink "$dev/driver")"
  done
'

# shellcheck disable=SC2016
capture mhi-esoc-topology sh -c '
  for bus in /sys/bus/mhi/devices /sys/bus/esoc/devices; do
    echo "=== $bus ==="
    [ -d "$bus" ] || continue
    for dev in "$bus"/*; do
      [ -e "$dev" ] || continue
      echo "-- $dev"
      find "$dev" -maxdepth 1 -type f -readable -size -4097c -print 2>/dev/null |
        while read -r field; do
          printf "%s=" "${field##*/}"
          sed -n "1p" "$field" 2>/dev/null || true
        done
    done
  done
'

capture bounded-logs sh -c '
  logcat -b kernel -d -t 1500 2>&1 | grep -Ei "mhi|sahara|mdm|esoc|rmt.storage" | tail -n 500 || true
'

artifacts=(
  /vendor/bin/ks
  /vendor/bin/mdm_helper
  /vendor/bin/mdm_helper_proxy
  /vendor/bin/rmt_storage
  /vendor/lib64/libmdmimgload.so
  /vendor/lib64/libmdmdetect.so
  /vendor/lib64/liboemnvbk_img_helper.so
  /vendor/bin/init.mdm.sh
  /vendor/bin/init.qcom.efs.sync.sh
  /vendor/etc/init/hw/init.target.rc
  /vendor/etc/init/init_mdm_helper.rc
  /vendor/etc/init/vendor.qti.rmt_storage.rc
  /odm/etc/init/hw/init.at.target.rc
  /sys/firmware/fdt
)

for remote in "${artifacts[@]}"; do
  dest="$out/artifacts/${remote#/}"
  mkdir -p "$(dirname "$dest")"
  adb -s "$serial" pull "$remote" "$dest" >"$dest.pull.log" 2>&1 || true
done

: >"$out/SHA256SUMS"
while IFS= read -r -d '' file; do
  case $file in
    *.pull.log) continue ;;
  esac
  sha256sum "$file" >>"$out/SHA256SUMS"
  rel=${file#"$out/artifacts/"}
  safe=${rel//\//__}
  if command -v readelf >/dev/null 2>&1; then
    readelf -Ws "$file" >"$out/analysis/$safe.symbols.txt" 2>&1 || true
  fi
  strings -a -n 5 "$file" >"$out/analysis/$safe.strings.txt" 2>&1 || true
done < <(find "$out/artifacts" -type f -print0)

printf 'observer=embedded-sdx55-android-metadata-v1\nserial=%s\n' "$serial" >"$out/RESULT.txt"
printf 'No partition payloads were read or copied.\n' >>"$out/RESULT.txt"
chmod -R a-w "$out"
printf 'COMPLETE: %s\n' "$out"
