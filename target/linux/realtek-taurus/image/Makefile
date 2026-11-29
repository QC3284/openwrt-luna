# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/image.mk

define Build/lz4
	$(STAGING_DIR_HOST)/bin/lz4 -c -12 --favor-decSpeed $@ > $@.new
	mv $@.new $@
endef

# LZ4-HC everywhere: U-Boot and the kernel decompress it in tens of ms
EROFSCOMP := lz4hc,12

define Device/Default
  PROFILES = Default $$(DEVICE_NAME)
  KERNEL_NAME := Image
  KERNEL_LOADADDR := 0x00000000
  KERNEL = kernel-bin | lz4 | \
	fit lz4 $$(KDIR)/image-$$(firstword $$(DEVICE_DTS)).dtb
  KERNEL_INITRAMFS = kernel-bin | lz4 | \
	fit lz4 $$(KDIR)/image-$$(firstword $$(DEVICE_DTS)).dtb with-initrd
  DEVICE_DTS = $$(SOC)-$(subst _,-,$(1))
  DEVICE_DTS_DIR := ../dts
  IMAGES :=
endef

include $(SUBTARGET).mk

$(eval $(call BuildImage))
