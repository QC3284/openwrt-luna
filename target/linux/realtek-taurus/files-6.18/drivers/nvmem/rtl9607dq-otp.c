// SPDX-License-Identifier: GPL-2.0-only
/*
 * OTP of the Realtek RTL9607DQ (Cortina Access) SoC
 *
 * The OTP controller is secure: the BL31 runtime service returns the bytes
 * of the non-secure window of the OTP, eight at a time, in registers.
 *
 * Copyright (C) 2026 Ifran Ali <khanu.i.i.k.2000@gmail.com>
 */

#include <linux/arm-smccc.h>
#include <linux/minmax.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/nvmem-provider.h>
#include <linux/platform_device.h>
#include <linux/string.h>

#define RTL9607DQ_SIP_OTP_READ		0x82000a20
#define RTL9607DQ_OTP_SIZE		0x100

static int rtl9607dq_otp_read_word(unsigned int offset, __le64 *word)
{
	struct arm_smccc_res res;

	arm_smccc_smc(RTL9607DQ_SIP_OTP_READ, offset, 0, 0, 0, 0, 0, 0, &res);
	if (res.a0)
		return -EIO;

	*word = cpu_to_le64(res.a1);

	return 0;
}

static int rtl9607dq_otp_read(void *context, unsigned int offset, void *val,
			      size_t bytes)
{
	u8 *buf = val;

	while (bytes) {
		unsigned int skip = offset % 8;
		size_t n = min_t(size_t, bytes, 8 - skip);
		__le64 word;
		int ret;

		ret = rtl9607dq_otp_read_word(offset - skip, &word);
		if (ret)
			return ret;

		memcpy(buf, (u8 *)&word + skip, n);
		buf += n;
		offset += n;
		bytes -= n;
	}

	return 0;
}

static int rtl9607dq_otp_probe(struct platform_device *pdev)
{
	struct nvmem_config config = {
		.dev = &pdev->dev,
		.name = "rtl9607dq-otp",
		.owner = THIS_MODULE,
		.read_only = true,
		.root_only = true,
		.size = RTL9607DQ_OTP_SIZE,
		.word_size = 1,
		.stride = 1,
		.reg_read = rtl9607dq_otp_read,
	};
	__le64 word;
	int ret;

	ret = rtl9607dq_otp_read_word(0, &word);
	if (ret)
		return dev_err_probe(&pdev->dev, ret,
				     "no OTP service in the secure firmware\n");

	return PTR_ERR_OR_ZERO(devm_nvmem_register(&pdev->dev, &config));
}

static const struct of_device_id rtl9607dq_otp_of_match[] = {
	{ .compatible = "realtek,rtl9607dq-otp" },
	{ }
};
MODULE_DEVICE_TABLE(of, rtl9607dq_otp_of_match);

static struct platform_driver rtl9607dq_otp_driver = {
	.probe = rtl9607dq_otp_probe,
	.driver = {
		.name = "rtl9607dq-otp",
		.of_match_table = rtl9607dq_otp_of_match,
	},
};
module_platform_driver(rtl9607dq_otp_driver);

MODULE_AUTHOR("Ifran Ali <khanu.i.i.k.2000@gmail.com>");
MODULE_DESCRIPTION("Realtek RTL9607DQ OTP driver");
MODULE_LICENSE("GPL");
