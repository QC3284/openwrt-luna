# SPDX-License-Identifier: GPL-2.0-only

define KernelPackage/sound-soc-rtl9607dq
  TITLE:=Realtek RTL9607DQ SSP (PCM/TDM) support
  KCONFIG:= \
	CONFIG_SND_SOC_BT_SCO \
	CONFIG_SND_SOC_RTL9607DQ_SSP
  FILES:= \
	$(LINUX_DIR)/sound/soc/codecs/snd-soc-bt-sco.ko \
	$(LINUX_DIR)/sound/soc/realtek/snd-soc-rtl9607dq-ssp.ko
  AUTOLOAD:=$(call AutoLoad,56,snd-soc-bt-sco snd-soc-rtl9607dq-ssp)
  DEPENDS:=@TARGET_realtek_taurus +kmod-sound-soc-core +kmod-sound-soc-simple-card
  $(call AddDepends/sound)
endef

define KernelPackage/sound-soc-rtl9607dq/description
 Support for the voice PCM/TDM interface (SSP) of the Realtek RTL9607DQ,
 with a simple-audio-card and a dummy codec for the FXS SLIC.
endef

$(eval $(call KernelPackage,sound-soc-rtl9607dq))

define KernelPackage/crypto-hw-rtl9607dq
  TITLE:=Realtek RTL9607DQ crypto engine
  DEPENDS:=@TARGET_realtek_taurus +kmod-crypto-aead +kmod-crypto-gcm
  KCONFIG:= \
	CONFIG_CRYPTO_HW=y \
	CONFIG_CRYPTO_DEV_RTL9607DQ
  FILES:=$(LINUX_DIR)/drivers/crypto/rtl9607dq-crypto.ko
  AUTOLOAD:=$(call AutoLoad,90,rtl9607dq-crypto)
  $(call AddDepends/crypto)
endef

define KernelPackage/crypto-hw-rtl9607dq/description
 AES-CBC and AES-GCM engine of the Realtek RTL9607DQ. It registers below the
 ARMv8 crypto extensions, so it is used when asked for by its driver name.
endef

$(eval $(call KernelPackage,crypto-hw-rtl9607dq))
