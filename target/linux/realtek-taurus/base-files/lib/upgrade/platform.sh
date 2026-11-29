REQUIRE_IMAGE_METADATA=1

RAMFS_COPY_BIN='fw_printenv fw_setenv'
RAMFS_COPY_DATA='/etc/fw_env.config /var/lock/fw_printenv.lock'

# The stock firmware is gone for good: the first upgrade removes all of its
# volumes, which gives rootfs_data their space, and adds the two volumes (one
# LEB each) that hold the environment of U-Boot. nand_do_upgrade writes the
# kernel to "kernel".
vsol_hg325ax30_volumes() {
	local ubidev="$1" vol

	for vol in ubi_Config ubi_DTB0 ubi_DTB1 ubi_k0 ubi_k1 ubi_r0 ubi_r1 \
		   ubi_framework1 ubi_framework2 ubi_apps provisioning; do
		[ -n "$(nand_find_volume "$ubidev" "$vol")" ] || continue
		ubirmvol "/dev/$ubidev" -N "$vol" || return 1
	done

	for vol in ubootenv ubootenv2; do
		[ -n "$(nand_find_volume "$ubidev" "$vol")" ] ||
			ubimkvol "/dev/$ubidev" -N "$vol" -S 1 || return 1
	done
}

vsol_hg325ax30_prepare() {
	local ubidev

	ubidev="$(nand_attach_ubi "$CI_UBIPART")" || return 1
	vsol_hg325ax30_volumes "$ubidev"
}

# U-Boot counts the boots of the new image until /etc/init.d/bootcount clears
# upgrade_available. Only its own environment has bootlimit: neither the vendor
# one nor the empty volumes of a first upgrade are written.
vsol_hg325ax30_arm_bootcount() {
	[ -n "$(fw_printenv -n bootlimit 2>/dev/null)" ] || return 0
	printf 'bootcount 0\nupgrade_available 1\n' | fw_setenv -s -
}

# While the image is written only the upgrade LED (PON LOS) blinks: the PON,
# Internet, LAN and USB LEDs keep their triggers otherwise and stay lit.
indicate_upgrade() {
	local upgrade led

	. /etc/diag.sh
	upgrade="$(get_dt_led upgrade)"
	for led in /sys/class/leds/*; do
		[ "${led##*/}" = "$upgrade" ] && continue
		echo none > "$led/trigger" 2>/dev/null
		echo 0 > "$led/brightness" 2>/dev/null
	done
	set_state upgrade
}

platform_check_image() {
	case "$(board_name)" in
	vsol,hg325ax30)
		nand_do_platform_check "$(board_name)" "$1"
		return $?
		;;
	esac

	return 0
}

platform_do_upgrade() {
	case "$(board_name)" in
	vsol,hg325ax30)
		CI_UBIPART="ubi_device"
		vsol_hg325ax30_prepare || {
			echo "cannot prepare the UBI volumes"
			return 1
		}
		vsol_hg325ax30_arm_bootcount
		nand_do_upgrade "$1"
		;;
	*)
		default_do_upgrade "$1"
		;;
	esac
}
