// SPDX-License-Identifier: GPL-2.0-only
/*
 * Chip identification of the Realtek RTL9607DQ (Cortina Access Taurus) SoC
 * family: the chip ID of the GLB block, the chip mode the OTP holds and the
 * silicon revision, the last two from the BL31 runtime service.
 *
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 */

#include <linux/arm-smccc.h>
#include <linux/bitfield.h>
#include <linux/mfd/syscon.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/slab.h>
#include <linux/sys_soc.h>

#define GLB_JTAG_ID			0x000
#define  GLB_JTAG_ID_CHIP		GENMASK(31, 16)
#define  GLB_JTAG_ID_VENDOR		GENMASK(11, 0)

#define TAURUS_CHIP_ID			0x6706

#define RTL9607DQ_SIP_OTP_CHIP_MODE	0x82000a21
#define RTL9607DQ_SIP_CHIP_REVISION	0x82001106

#define TAURUS_CHIP_MODE_NAME		GENMASK(15, 4)

struct taurus_chip_name {
	u16 mode;
	const char *name;
};

/* chip mode & 0xfff0, from the Realtek SDK */
static const struct taurus_chip_name taurus_chip_names[] = {
	{ 0x000, "CA8277C" },
	{ 0x010, "RTL9617C-VW" },
	{ 0x020, "RTL9617C" },
	{ 0x030, "RTL9615C" },
	{ 0x040, "RTL9607DQ" },
	{ 0x080, "RTL8198XB" },
	{ 0x100, "RTL9619" },
	{ 0x110, "RTL9619C" },
	{ 0x210, "RTL9607DM" },
	{ 0x220, "RTL9607DS" },
	{ 0x240, "RTL9617CM" },
	{ 0x280, "RTL9607DM" },
};

static const char *taurus_chip_name(u32 mode)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(taurus_chip_names); i++)
		if (taurus_chip_names[i].mode == (mode & TAURUS_CHIP_MODE_NAME))
			return taurus_chip_names[i].name;

	return NULL;
}

static int rtl9607dq_chip_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct soc_device_attribute *attr;
	struct arm_smccc_res res;
	struct soc_device *soc;
	struct regmap *glb;
	const char *name;
	u32 id;
	int ret;

	glb = syscon_regmap_lookup_by_phandle(dev->of_node, "realtek,glb");
	if (IS_ERR(glb))
		return dev_err_probe(dev, PTR_ERR(glb), "no GLB syscon\n");

	ret = regmap_read(glb, GLB_JTAG_ID, &id);
	if (ret)
		return ret;
	if (FIELD_GET(GLB_JTAG_ID_CHIP, id) != TAURUS_CHIP_ID)
		return dev_err_probe(dev, -ENODEV, "unknown chip id %#x\n", id);

	attr = devm_kzalloc(dev, sizeof(*attr), GFP_KERNEL);
	if (!attr)
		return -ENOMEM;

	attr->family = "Realtek Taurus";

	arm_smccc_smc(RTL9607DQ_SIP_OTP_CHIP_MODE, 0, 0, 0, 0, 0, 0, 0, &res);
	name = res.a0 ? NULL : taurus_chip_name(res.a1);
	if (name)
		attr->soc_id = name;
	else
		attr->soc_id = devm_kasprintf(dev, GFP_KERNEL, "%#06x",
					      (u32)FIELD_GET(GLB_JTAG_ID_CHIP, id));

	arm_smccc_smc(RTL9607DQ_SIP_CHIP_REVISION, 0, 0, 0, 0, 0, 0, 0, &res);
	if (res.a0 >= 'A' && res.a0 <= 'Z')
		attr->revision = devm_kasprintf(dev, GFP_KERNEL, "%c",
						(char)res.a0);

	if (!attr->soc_id)
		return -ENOMEM;

	soc = soc_device_register(attr);
	if (IS_ERR(soc))
		return PTR_ERR(soc);
	platform_set_drvdata(pdev, soc);

	dev_info(dev, "%s rev %s, vendor %#05lx\n", attr->soc_id,
		 attr->revision ?: "?", FIELD_GET(GLB_JTAG_ID_VENDOR, id));

	return 0;
}

static void rtl9607dq_chip_remove(struct platform_device *pdev)
{
	soc_device_unregister(platform_get_drvdata(pdev));
}

static const struct of_device_id rtl9607dq_chip_of_match[] = {
	{ .compatible = "realtek,rtl9607dq-chip-info" },
	{ }
};
MODULE_DEVICE_TABLE(of, rtl9607dq_chip_of_match);

static struct platform_driver rtl9607dq_chip_driver = {
	.probe = rtl9607dq_chip_probe,
	.remove = rtl9607dq_chip_remove,
	.driver = {
		.name = "rtl9607dq-chip",
		.of_match_table = rtl9607dq_chip_of_match,
	},
};
module_platform_driver(rtl9607dq_chip_driver);

MODULE_AUTHOR("Ifran Ali <khanu.i.i.k.2000@gmail.com>");
MODULE_DESCRIPTION("Realtek RTL9607DQ chip identification");
MODULE_LICENSE("GPL");
