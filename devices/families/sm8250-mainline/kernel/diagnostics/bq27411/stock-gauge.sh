#!/system/bin/sh
# Run as the ordinary Android shell. Only emit allowlisted fields.
# Missing, restricted or expired logs are normal on production builds.
LC_ALL=C
export LC_ALL
if [ "$(getprop ro.product.device)" != OnePlus8TMO ] ||
   [ "$(getprop ro.build.version.release)" != 13 ] ||
   [ "$(getprop sys.boot_completed)" != 1 ]; then
    exit 1
fi

# Restrict the text on the phone, including on shells that merge stderr.
# Reject extra fields. Keep the primary gauge label separate from probe data.
{
    { cat /proc/devinfo/gauge; echo; } | sed -nE '
        s/^Device version:[[:space:]]*(bq27411|bq27541|zy0602|zy0603|unknown)$/version \1/p
        s/^Device manufacture:[[:space:]]*(TI|ZY|UNKNOWN)$/maker \1/p
    '
    for source in boot kernel; do
        {
            if [ "$source" = boot ]; then
                cat /proc/boot_dmesg
            else
                logcat -b kernel -d
            fi
            echo
        } | sed -nE 's/^(.*[[:blank:]])?DEVICE_TYPE is 0x([0-9A-Fa-f]{2,4}), FIRMWARE_VERSION is 0x([0-9A-Fa-f]{2,4})[[:blank:]]{1,2}batt_zy0603 = ([01])[[:space:]]*$/probe \2 \3 \4/p' |
            sed "s/^/$source /"
    done
} 2>/dev/null
echo complete
