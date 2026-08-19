{ lib
, pkgs
, name

# mkbootimg specific values
, kernel
, initrd
, cmdline
, bootimg
, appendDTB
}:

let
  inherit (lib) optionalString;
  inherit (pkgs) buildPackages;
in
pkgs.runCommand name {
  nativeBuildInputs = with buildPackages; [
    android-tools
    dtbTool
  ];
  inherit kernel;
} ''
  PS4=" $ "
  echo Using kernel: $kernel
  ${optionalString (appendDTB != null) ''
  kernel=$PWD/kernel-with-dtbs
  (
    cd $(dirname ${kernel})
    set -x
    cat ${kernel} ${lib.escapeShellArgs appendDTB} > $kernel
  )
  echo Using appended dtb kernel now...
  ''}
  (
  set -x
  mkbootimg \
    --kernel  $kernel \
    ${optionalString (bootimg.dt != null) "--dt ${bootimg.dt}"} \
    ${optionalString (bootimg.dtb != null) "--dtb ${bootimg.dtb}"} \
    ${optionalString (bootimg.dtb_offset != null) "--dtb_offset ${bootimg.dtb_offset}"} \
    ${optionalString (bootimg.header_version != null) "--header_version ${bootimg.header_version}"} \
    --ramdisk ${initrd} \
    --cmdline       "${cmdline}" \
    --base           ${bootimg.flash.offset_base   } \
    --kernel_offset  ${bootimg.flash.offset_kernel } \
    --second_offset  ${bootimg.flash.offset_second } \
    --ramdisk_offset ${bootimg.flash.offset_ramdisk} \
    --tags_offset    ${bootimg.flash.offset_tags   } \
    --pagesize       ${bootimg.flash.pagesize      } \
    -o $out
  )
''
