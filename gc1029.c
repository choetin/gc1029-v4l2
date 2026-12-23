// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * Copyright (C) 2026 divilis <choetin@gmail.com>
 *
 * GalaxyCore GC1029 IR sensor driver (Intel IPU6 / Meteor Lake)
 *
 * 1/9" 720p (1280x720) 10-bit IR CMOS sensor, MIPI CSI-2, as wired on the
 * HUAWEI MateBook X Pro 2024 (VGHH-XX, ACPI\GCTI1029, INT3472 PMIC, 19.2 MHz MCLK).
 *
 * Register tables, timing, chip ID, exposure, VTS, and gain LUT were extracted
 * from the machine's own Windows driver: gc1029.sys (64.22000.0.6, 2023-09-27)
 * and graph_settings_gc1029_gc1029_MTL.xml.
 */

#include <linux/acpi.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/regmap.h>
#include <media/v4l2-async.h>
#include <media/v4l2-cci.h>
#include <media/v4l2-common.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-fwnode.h>

#define GC1029_CHIP_ID			0x1029
#define GC1029_REG_CHIP_ID_H		CCI_REG8(0x03f0)
#define GC1029_REG_CHIP_ID_L		CCI_REG8(0x03f1)

/* Soft reset register (write 0x80 + 1 ms delay) */
#define GC1029_REG_SW_RESET		CCI_REG8(0x03fe)

/* Stream control (from gc1029.sys tables @ VA 0x23630 / 0x23650) */
#define GC1029_REG_STREAM_CTRL		CCI_REG8(0x0203)
#define GC1029_STREAM_OFF		0xca
#define GC1029_STREAM_ON		0xce

/* Timing / exposure / gain registers (from gc1029.sys @ VA 0x0b1b0..0x0b379) */
#define GC1029_REG_VTS_H		CCI_REG8(0x0641)
#define GC1029_REG_VTS_L		CCI_REG8(0x0642)
#define GC1029_REG_EXPOSURE_H		CCI_REG8(0x0603)
#define GC1029_REG_EXPOSURE_L		CCI_REG8(0x0604)

#define GC1029_REG_AGAIN_0		CCI_REG8(0x00d0)
#define GC1029_REG_AGAIN_1		CCI_REG8(0x0d02)
#define GC1029_REG_AGAIN_2		CCI_REG8(0x0d03)
#define GC1029_REG_DGAIN_H		CCI_REG8(0x00b1)
#define GC1029_REG_DGAIN_L		CCI_REG8(0x00b2)

/* External clock expected by the Windows init sequence */
#define GC1029_XCLK_FREQ		19200000

/*
 * Mode timing from gc1029.sys mode descriptor @ VA 0x26fd0:
 *   Crop/output: 1280x720
 *   HTS: 2346 (0x092a; 0x0605/0x0606 = 0x0495 -> 1173 * 2 = 2346)
 *   VTS: 750  (0x02ee; 0x0641/0x0642 = 0x02ee)
 *   Pixel rate: 52,800,000 Hz (52.8 MHz / (2346 * 750) = 30.0085 fps)
 *   MIPI data rate: 422.4 Mbps/lane -> link_freq = 211.2 MHz (DDR)
 */
#define GC1029_WIDTH			1280
#define GC1029_HEIGHT			720
#define GC1029_HTS			2346
#define GC1029_VTS			750
#define GC1029_VTS_MAX			0x3fff
#define GC1029_HBLANK			(GC1029_HTS - GC1029_WIDTH)
#define GC1029_VBLANK			(GC1029_VTS - GC1029_HEIGHT)
#define GC1029_VBLANK_MAX		(GC1029_VTS_MAX - GC1029_HEIGHT)
#define GC1029_EXPOSURE_MIN		4
#define GC1029_EXPOSURE_MARGIN		16
#define GC1029_EXPOSURE_MAX		0x3fef
#define GC1029_EXPOSURE_DEFAULT		500
#define GC1029_EXPOSURE_STEP		1

#define GC1029_ANA_GAIN_MIN		0x40	/* 1.0x (1/64 units) */
#define GC1029_ANA_GAIN_MAX		0x400	/* 16.0x (1/64 units) */
#define GC1029_ANA_GAIN_STEP		1
#define GC1029_ANA_GAIN_DEFAULT		0x40

#define GC1029_PIXEL_RATE		52800000LL
#define GC1029_LINK_FREQ		211200000LL	/* 422.4 Mbps / 2 (DDR) */

/*
 * Default MBUS code matches graph_settings_gc1029_gc1029_MTL.xml
 * (bayer_order="GRBG", bpp="10", sensor_type="IR").
 */
#define GC1029_MBUS_CODE		MEDIA_BUS_FMT_SGRBG10_1X10

struct gc1029_gain_lut {
	u32 code;	/* gain in 1/64 units */
	u8 r00d0;	/* reg 0x00d0 */
	u8 r0d02;	/* reg 0x0d02 */
	u8 r0d03;	/* reg 0x0d03 */
};

/* Extracted verbatim from gc1029.sys @ VA 0x27000 (triples) and 0x27040 (codes) */
static const struct gc1029_gain_lut gc1029_gain_table[] = {
	{ 0x040, 0x00, 0x00, 0x00 },	/*  1.0000x */
	{ 0x04b, 0x00, 0x00, 0x50 },	/*  1.1719x */
	{ 0x059, 0x00, 0x02, 0x00 },	/*  1.3906x */
	{ 0x080, 0x00, 0x04, 0x00 },	/*  2.0000x */
	{ 0x097, 0x00, 0x04, 0x50 },	/*  2.3594x */
	{ 0x0b3, 0x00, 0x06, 0x00 },	/*  2.7969x */
	{ 0x0d4, 0x00, 0x06, 0x50 },	/*  3.3125x */
	{ 0x0fa, 0x00, 0x06, 0x92 },	/*  3.9062x */
	{ 0x100, 0x00, 0x08, 0x00 },	/*  4.0000x */
	{ 0x12f, 0x00, 0x08, 0x50 },	/*  4.7344x */
	{ 0x166, 0x00, 0x0a, 0x00 },	/*  5.5938x */
	{ 0x1a8, 0x00, 0x0a, 0x50 },	/*  6.6250x */
	{ 0x200, 0x00, 0x0c, 0x00 },	/*  8.0000x */
	{ 0x25e, 0x00, 0x0c, 0x50 },	/*  9.4688x */
	{ 0x2cc, 0x00, 0x0b, 0x00 },	/* 11.1875x */
	{ 0x351, 0x01, 0x0a, 0x50 },	/* 13.2656x */
	{ 0x400, 0x00, 0x0d, 0x00 },	/* 16.0000x */
};

/*
 * Init sequence extracted from gc1029.sys @ VA 0x236b0..0x23d40.
 * Split around the 10 ms delay near the end of the table.
 * Note: Windows driver VA 0x237d0 contains 0xd013 = 0x00 between 0x0d12 and
 * 0x0d14 — clearly a typo for 0x0d13 = 0x00 in Intel's reference table.
 */
static const struct cci_reg_sequence gc1029_720p_30fps_pre[] = {
	{ CCI_REG8(0x03fe), 0xf0 },
	{ CCI_REG8(0x03fe), 0xf0 },
	{ CCI_REG8(0x03fe), 0xf0 },
	{ CCI_REG8(0x03fe), 0x00 },
	{ CCI_REG8(0x03f2), 0x00 },
	{ CCI_REG8(0x03f3), 0x00 },
	{ CCI_REG8(0x03f5), 0xc0 },
	{ CCI_REG8(0x03f7), 0x00 },
	{ CCI_REG8(0x03f9), 0x01 },
	{ CCI_REG8(0x03fc), 0x8e },
	{ CCI_REG8(0x0d0b), 0x01 },
	{ CCI_REG8(0x0d0c), 0x04 },
	{ CCI_REG8(0x0d0d), 0x00 },
	{ CCI_REG8(0x0d0e), 0x00 },
	{ CCI_REG8(0x0d0f), 0x00 },
	{ CCI_REG8(0x0d10), 0x58 },
	{ CCI_REG8(0x0d11), 0x00 },
	{ CCI_REG8(0x0d12), 0x00 },
	{ CCI_REG8(0x0d13), 0x00 },	/* Windows table typo: 0xd013 */
	{ CCI_REG8(0x0d14), 0x08 },
	{ CCI_REG8(0x0d17), 0x01 },
	{ CCI_REG8(0x0605), 0x04 },
	{ CCI_REG8(0x0606), 0x95 },
	{ CCI_REG8(0x0608), 0x10 },
	{ CCI_REG8(0x060a), 0x18 },
	{ CCI_REG8(0x000c), 0x02 },
	{ CCI_REG8(0x060d), 0x02 },
	{ CCI_REG8(0x060e), 0xe0 },
	{ CCI_REG8(0x000f), 0x05 },
	{ CCI_REG8(0x0010), 0x10 },
	{ CCI_REG8(0x0017), 0x09 },
	{ CCI_REG8(0x0673), 0x92 },
	{ CCI_REG8(0x0076), 0x00 },
	{ CCI_REG8(0x0676), 0x00 },
	{ CCI_REG8(0x0641), 0x02 },
	{ CCI_REG8(0x0642), 0xee },
	{ CCI_REG8(0x067a), 0x0a },
	{ CCI_REG8(0x064a), 0x0d },
	{ CCI_REG8(0x061a), 0x05 },
	{ CCI_REG8(0x006b), 0x18 },
	{ CCI_REG8(0x00a1), 0x01 },
	{ CCI_REG8(0x0d08), 0x01 },
	{ CCI_REG8(0x0d09), 0x01 },
	{ CCI_REG8(0x0d07), 0x05 },
	{ CCI_REG8(0x0d01), 0x06 },
	{ CCI_REG8(0x0d0a), 0x01 },
	{ CCI_REG8(0x0058), 0x40 },
	{ CCI_REG8(0x0629), 0x60 },
	{ CCI_REG8(0x0620), 0x70 },
	{ CCI_REG8(0x06b6), 0x03 },
	{ CCI_REG8(0x068c), 0x16 },
	{ CCI_REG8(0x00d5), 0x03 },
	{ CCI_REG8(0x00d7), 0x18 },
	{ CCI_REG8(0x0102), 0xa9 },
	{ CCI_REG8(0x0603), 0x02 },
	{ CCI_REG8(0x0604), 0x03 },
	{ CCI_REG8(0x007a), 0x36 },
	{ CCI_REG8(0x0153), 0x00 },
	{ CCI_REG8(0x0190), 0x01 },
	{ CCI_REG8(0x0192), 0x08 },
	{ CCI_REG8(0x0194), 0x08 },
	{ CCI_REG8(0x0195), 0x02 },
	{ CCI_REG8(0x0196), 0xd0 },
	{ CCI_REG8(0x0197), 0x05 },
	{ CCI_REG8(0x0198), 0x00 },
	{ CCI_REG8(0x0201), 0x23 },
	{ CCI_REG8(0x0202), 0x5f },
	{ CCI_REG8(0x0203), 0xce },
	{ CCI_REG8(0x0212), 0x06 },
	{ CCI_REG8(0x0213), 0x40 },
	{ CCI_REG8(0x0215), 0x10 },
	{ CCI_REG8(0x021b), 0x10 },
	{ CCI_REG8(0x021c), 0x10 },
	{ CCI_REG8(0x0221), 0x04 },
	{ CCI_REG8(0x0222), 0x03 },
	{ CCI_REG8(0x0223), 0x20 },
	{ CCI_REG8(0x0226), 0x05 },
	{ CCI_REG8(0x0229), 0x03 },
	{ CCI_REG8(0x022a), 0x03 },
	{ CCI_REG8(0x022b), 0x05 },
	{ CCI_REG8(0x023e), 0x98 },
	{ CCI_REG8(0x0d1a), 0x80 },
	{ CCI_REG8(0x0d1b), 0x46 },
	{ CCI_REG8(0x0d1c), 0x00 },
	{ CCI_REG8(0x05be), 0x00 },
	{ CCI_REG8(0x05a9), 0x01 },
	{ CCI_REG8(0x0a67), 0x80 },
	{ CCI_REG8(0x0a88), 0x02 },
	{ CCI_REG8(0x0a89), 0xd4 },
	{ CCI_REG8(0x0a8a), 0x05 },
	{ CCI_REG8(0x0a8b), 0x08 },
	{ CCI_REG8(0x0a70), 0x07 },
	{ CCI_REG8(0x0a73), 0xe0 },
	{ CCI_REG8(0x0a75), 0x01 },
	{ CCI_REG8(0x0015), 0x00 },
	{ CCI_REG8(0x0a82), 0x00 },
	{ CCI_REG8(0x0a83), 0x68 },
	{ CCI_REG8(0x0a84), 0x07 },
	{ CCI_REG8(0x0a85), 0x00 },
	{ CCI_REG8(0x0a5a), 0x80 },
};

static const struct cci_reg_sequence gc1029_720p_30fps_post[] = {
	{ CCI_REG8(0x05be), 0x01 },
	{ CCI_REG8(0x0180), 0x04 },
	{ CCI_REG8(0x0015), 0x03 },
	{ GC1029_REG_STREAM_CTRL, GC1029_STREAM_OFF },
};

struct gc1029_mode {
	u32 width;
	u32 height;
	u32 hts;
	u32 vts;
	u32 max_fps;
};

static const struct gc1029_mode gc1029_modes[] = {
	{
		.width = GC1029_WIDTH,
		.height = GC1029_HEIGHT,
		.hts = GC1029_HTS,
		.vts = GC1029_VTS,
		.max_fps = 30,
	},
};

static const s64 gc1029_link_freqs[] = {
	GC1029_LINK_FREQ,
};

struct gc1029 {
	struct i2c_client *client;
	struct regmap *regmap;
	struct v4l2_subdev sd;
	struct media_pad pad;

	struct clk *xclk;
	struct gpio_desc *reset_gpio;
	struct gpio_desc *powerdown_gpio;
	struct regulator_bulk_data supplies[3];

	struct v4l2_ctrl_handler ctrls;
	struct v4l2_ctrl *pixel_rate;
	struct v4l2_ctrl *link_freq;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *exposure;
	struct v4l2_ctrl *analogue_gain;

	struct mutex mutex;	/* serializes state & streaming */
	const struct gc1029_mode *cur_mode;
	bool streaming;
};

static inline struct gc1029 *to_gc1029(struct v4l2_subdev *sd)
{
	return container_of(sd, struct gc1029, sd);
}

static int gc1029_write_gain(struct gc1029 *gc1029, u32 gain)
{
	const struct gc1029_gain_lut *entry = &gc1029_gain_table[0];
	unsigned int i;
	u32 fine;
	int ret = 0;

	gain = clamp_val(gain, GC1029_ANA_GAIN_MIN, GC1029_ANA_GAIN_MAX);
	for (i = 0; i < ARRAY_SIZE(gc1029_gain_table); i++) {
		if (gain < gc1029_gain_table[i].code)
			break;
		entry = &gc1029_gain_table[i];
	}

	/* Matches gc1029.sys @ VA 0x0b2a5..0x0b379 */
	fine = (gain << 6) / entry->code;

	cci_write(gc1029->regmap, GC1029_REG_AGAIN_0, entry->r00d0, &ret);
	cci_write(gc1029->regmap, GC1029_REG_AGAIN_1, entry->r0d02, &ret);
	cci_write(gc1029->regmap, GC1029_REG_AGAIN_2, entry->r0d03, &ret);
	cci_write(gc1029->regmap, GC1029_REG_DGAIN_H, (fine >> 6) & 0x0f, &ret);
	cci_write(gc1029->regmap, GC1029_REG_DGAIN_L, (fine & 0x3f) << 2, &ret);

	return ret;
}

static int gc1029_write_vts_exp(struct gc1029 *gc1029, u32 vts, u32 exp)
{
	int ret = 0;

	exp = clamp_val(exp, GC1029_EXPOSURE_MIN, GC1029_EXPOSURE_MAX);
	if (vts < exp + GC1029_EXPOSURE_MARGIN)
		vts = exp + GC1029_EXPOSURE_MARGIN;
	vts = min_t(u32, vts, GC1029_VTS_MAX);

	cci_write(gc1029->regmap, GC1029_REG_VTS_H, (vts >> 8) & 0xff, &ret);
	cci_write(gc1029->regmap, GC1029_REG_VTS_L, vts & 0xff, &ret);
	cci_write(gc1029->regmap, GC1029_REG_EXPOSURE_H, (exp >> 8) & 0xff, &ret);
	cci_write(gc1029->regmap, GC1029_REG_EXPOSURE_L, exp & 0xff, &ret);

	return ret;
}

static void gc1029_fill_fmt(const struct gc1029_mode *mode,
			    struct v4l2_mbus_framefmt *fmt)
{
	fmt->width = mode->width;
	fmt->height = mode->height;
	fmt->code = GC1029_MBUS_CODE;
	fmt->field = V4L2_FIELD_NONE;
	fmt->colorspace = V4L2_COLORSPACE_RAW;
	fmt->ycbcr_enc = V4L2_YCBCR_ENC_DEFAULT;
	fmt->quantization = V4L2_QUANTIZATION_FULL_RANGE;
	fmt->xfer_func = V4L2_XFER_FUNC_NONE;
}

static int gc1029_power_on(struct gc1029 *gc1029)
{
	struct device *dev = &gc1029->client->dev;
	int ret;

	if (gc1029->supplies[0].supply) {
		ret = regulator_bulk_enable(ARRAY_SIZE(gc1029->supplies),
					    gc1029->supplies);
		if (ret) {
			dev_err(dev, "Failed to enable regulators: %d\n", ret);
			return ret;
		}
		usleep_range(5000, 6000);
	}

	ret = clk_prepare_enable(gc1029->xclk);
	if (ret) {
		dev_err(dev, "Failed to enable xclk: %d\n", ret);
		goto err_reg;
	}
	usleep_range(5000, 6000);

	if (gc1029->reset_gpio) {
		gpiod_set_value_cansleep(gc1029->reset_gpio, 0);
		msleep(20);
		gpiod_set_value_cansleep(gc1029->reset_gpio, 1);
		msleep(20);
		gpiod_set_value_cansleep(gc1029->reset_gpio, 0);
		msleep(10);
	}

	if (gc1029->powerdown_gpio) {
		gpiod_set_value_cansleep(gc1029->powerdown_gpio, 1);
		msleep(10);
		gpiod_set_value_cansleep(gc1029->powerdown_gpio, 0);
		msleep(10);
	}

	msleep(20);
	return 0;

err_reg:
	if (gc1029->supplies[0].supply)
		regulator_bulk_disable(ARRAY_SIZE(gc1029->supplies),
				       gc1029->supplies);
	return ret;
}

static void gc1029_power_off(struct gc1029 *gc1029)
{
	if (gc1029->reset_gpio)
		gpiod_set_value_cansleep(gc1029->reset_gpio, 0);
	if (gc1029->powerdown_gpio)
		gpiod_set_value_cansleep(gc1029->powerdown_gpio, 1);

	clk_disable_unprepare(gc1029->xclk);

	if (gc1029->supplies[0].supply)
		regulator_bulk_disable(ARRAY_SIZE(gc1029->supplies),
				       gc1029->supplies);
}

static int gc1029_detect(struct gc1029 *gc1029)
{
	struct device *dev = &gc1029->client->dev;
	u64 id_h = 0, id_l = 0;
	u16 chip_id;
	int ret;

	ret = cci_read(gc1029->regmap, GC1029_REG_CHIP_ID_H, &id_h, NULL);
	if (ret)
		return ret;
	ret = cci_read(gc1029->regmap, GC1029_REG_CHIP_ID_L, &id_l, NULL);
	if (ret)
		return ret;

	chip_id = ((id_h & 0xff) << 8) | (id_l & 0xff);
	if (chip_id != GC1029_CHIP_ID) {
		dev_err(dev, "Unexpected chip ID: 0x%04x (expected 0x%04x)\n",
			chip_id, GC1029_CHIP_ID);
		return -ENODEV;
	}

	dev_info(dev, "Detected GalaxyCore GC1029 IR sensor (ID 0x%04x)\n", chip_id);
	return 0;
}

static int gc1029_apply_init_regs(struct gc1029 *gc1029)
{
	int ret;

	ret = cci_write(gc1029->regmap, GC1029_REG_SW_RESET, 0x80, NULL);
	if (ret)
		return ret;
	usleep_range(1000, 2000);

	ret = cci_multi_reg_write(gc1029->regmap, gc1029_720p_30fps_pre,
				  ARRAY_SIZE(gc1029_720p_30fps_pre), NULL);
	if (ret)
		return ret;
	msleep(10);

	return cci_multi_reg_write(gc1029->regmap, gc1029_720p_30fps_post,
				   ARRAY_SIZE(gc1029_720p_30fps_post), NULL);
}

static int gc1029_init_state(struct v4l2_subdev *sd,
			     struct v4l2_subdev_state *sd_state)
{
	struct v4l2_mbus_framefmt *fmt =
		v4l2_subdev_state_get_format(sd_state, 0);

	gc1029_fill_fmt(&gc1029_modes[0], fmt);
	return 0;
}

static const struct v4l2_subdev_internal_ops gc1029_internal_ops = {
	.init_state = gc1029_init_state,
};

static int gc1029_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index > 0)
		return -EINVAL;

	code->code = GC1029_MBUS_CODE;
	return 0;
}

static int gc1029_enum_frame_size(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *sd_state,
				  struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index >= ARRAY_SIZE(gc1029_modes))
		return -EINVAL;
	if (fse->code != GC1029_MBUS_CODE)
		return -EINVAL;

	fse->min_width = gc1029_modes[fse->index].width;
	fse->max_width = gc1029_modes[fse->index].width;
	fse->min_height = gc1029_modes[fse->index].height;
	fse->max_height = gc1029_modes[fse->index].height;
	return 0;
}

static int gc1029_get_fmt(struct v4l2_subdev *sd,
			  struct v4l2_subdev_state *sd_state,
			  struct v4l2_subdev_format *fmt)
{
	struct gc1029 *gc1029 = to_gc1029(sd);

	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY)
		fmt->format = *v4l2_subdev_state_get_format(sd_state, fmt->pad);
	else
		gc1029_fill_fmt(gc1029->cur_mode, &fmt->format);

	return 0;
}

static int gc1029_set_fmt(struct v4l2_subdev *sd,
			  struct v4l2_subdev_state *sd_state,
			  struct v4l2_subdev_format *fmt)
{
	struct gc1029 *gc1029 = to_gc1029(sd);

	if (gc1029->streaming && fmt->which == V4L2_SUBDEV_FORMAT_ACTIVE)
		return -EBUSY;

	gc1029_fill_fmt(&gc1029_modes[0], &fmt->format);
	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY)
		*v4l2_subdev_state_get_format(sd_state, fmt->pad) = fmt->format;
	else
		gc1029->cur_mode = &gc1029_modes[0];

	return 0;
}

static const struct v4l2_subdev_pad_ops gc1029_pad_ops = {
	.enum_mbus_code = gc1029_enum_mbus_code,
	.enum_frame_size = gc1029_enum_frame_size,
	.get_fmt = gc1029_get_fmt,
	.set_fmt = gc1029_set_fmt,
};

static int gc1029_s_stream(struct v4l2_subdev *sd, int enable)
{
	struct gc1029 *gc1029 = to_gc1029(sd);
	struct device *dev = &gc1029->client->dev;
	int ret = 0;

	mutex_lock(&gc1029->mutex);

	if (gc1029->streaming == !!enable)
		goto out_unlock;

	if (enable) {
		ret = pm_runtime_resume_and_get(dev);
		if (ret < 0)
			goto out_unlock;

		ret = gc1029_apply_init_regs(gc1029);
		if (ret) {
			dev_err(dev, "Failed to write init regs: %d\n", ret);
			goto err_rpm_put;
		}

		ret = __v4l2_ctrl_handler_setup(&gc1029->ctrls);
		if (ret) {
			dev_err(dev, "Failed to apply controls: %d\n", ret);
			goto err_rpm_put;
		}

		ret = cci_write(gc1029->regmap, GC1029_REG_STREAM_CTRL,
				GC1029_STREAM_ON, NULL);
		if (ret) {
			dev_err(dev, "Failed to start streaming: %d\n", ret);
			goto err_rpm_put;
		}
		gc1029->streaming = true;
	} else {
		ret = cci_write(gc1029->regmap, GC1029_REG_STREAM_CTRL,
				GC1029_STREAM_OFF, NULL);
		gc1029->streaming = false;
		pm_runtime_put(dev);
	}

	mutex_unlock(&gc1029->mutex);
	return ret;

err_rpm_put:
	pm_runtime_put(dev);
out_unlock:
	mutex_unlock(&gc1029->mutex);
	return ret;
}

static int gc1029_s_ctrl(struct v4l2_ctrl *ctrl)
{
	struct gc1029 *gc1029 = container_of(ctrl->handler, struct gc1029, ctrls);
	struct device *dev = &gc1029->client->dev;
	u32 vts;
	int ret = 0;

	if (ctrl->id == V4L2_CID_VBLANK) {
		s64 exp_max = gc1029->cur_mode->height + ctrl->val -
			      GC1029_EXPOSURE_MARGIN;
		exp_max = clamp_t(s64, exp_max, GC1029_EXPOSURE_MIN,
				  GC1029_EXPOSURE_MAX);
		__v4l2_ctrl_modify_range(gc1029->exposure, GC1029_EXPOSURE_MIN,
					 exp_max, GC1029_EXPOSURE_STEP,
					 min_t(s64, gc1029->exposure->val, exp_max));
	}

	if (!pm_runtime_get_if_in_use(dev))
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_VBLANK:
		vts = gc1029->cur_mode->height + ctrl->val;
		ret = gc1029_write_vts_exp(gc1029, vts, gc1029->exposure->val);
		break;
	case V4L2_CID_EXPOSURE:
		vts = gc1029->cur_mode->height + gc1029->vblank->val;
		ret = gc1029_write_vts_exp(gc1029, vts, ctrl->val);
		break;
	case V4L2_CID_ANALOGUE_GAIN:
		ret = gc1029_write_gain(gc1029, ctrl->val);
		break;
	default:
		ret = -EINVAL;
		break;
	}

	pm_runtime_put(dev);
	return ret;
}

static const struct v4l2_ctrl_ops gc1029_ctrl_ops = {
	.s_ctrl = gc1029_s_ctrl,
};

static const struct v4l2_subdev_core_ops gc1029_core_ops = {
	.subscribe_event = v4l2_ctrl_subdev_subscribe_event,
	.unsubscribe_event = v4l2_event_subdev_unsubscribe,
};

static const struct v4l2_subdev_video_ops gc1029_video_ops = {
	.s_stream = gc1029_s_stream,
};

static const struct v4l2_subdev_ops gc1029_subdev_ops = {
	.core = &gc1029_core_ops,
	.video = &gc1029_video_ops,
	.pad = &gc1029_pad_ops,
};

static int gc1029_runtime_suspend(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct gc1029 *gc1029 = to_gc1029(sd);

	gc1029_power_off(gc1029);
	return 0;
}

static int gc1029_runtime_resume(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct gc1029 *gc1029 = to_gc1029(sd);

	return gc1029_power_on(gc1029);
}

static DEFINE_RUNTIME_DEV_PM_OPS(gc1029_pm_ops, gc1029_runtime_suspend,
				 gc1029_runtime_resume, NULL);

static int gc1029_check_hwcfg(struct device *dev, struct gc1029 *gc1029)
{
	struct v4l2_fwnode_endpoint bus_cfg = {
		.bus_type = V4L2_MBUS_CSI2_DPHY,
	};
	struct fwnode_handle *ep;
	int ret;

	ep = fwnode_graph_get_next_endpoint(dev_fwnode(dev), NULL);
	if (!ep)
		return -EPROBE_DEFER;

	ret = v4l2_fwnode_endpoint_alloc_parse(ep, &bus_cfg);
	fwnode_handle_put(ep);
	if (ret)
		return ret;

	if (!bus_cfg.nr_of_link_frequencies) {
		dev_err(dev, "No link-frequencies property found\n");
		ret = -EINVAL;
		goto out_free;
	}

	if (bus_cfg.link_frequencies[0] != GC1029_LINK_FREQ)
		dev_warn(dev, "Unexpected link freq %llu Hz (expected %lld Hz)\n",
			 bus_cfg.link_frequencies[0], GC1029_LINK_FREQ);

	dev_info(dev, "CSI-2: %u lane(s), link_freq=%llu Hz\n",
		 bus_cfg.bus.mipi_csi2.num_data_lanes,
		 bus_cfg.link_frequencies[0]);

out_free:
	v4l2_fwnode_endpoint_free(&bus_cfg);
	return ret;
}

static int gc1029_init_controls(struct gc1029 *gc1029)
{
	struct v4l2_ctrl_handler *hdl = &gc1029->ctrls;
	struct v4l2_fwnode_device_properties props;
	int ret;

	ret = v4l2_ctrl_handler_init(hdl, 8);
	if (ret)
		return ret;

	hdl->lock = &gc1029->mutex;

	gc1029->pixel_rate = v4l2_ctrl_new_std(hdl, &gc1029_ctrl_ops,
					       V4L2_CID_PIXEL_RATE,
					       GC1029_PIXEL_RATE,
					       GC1029_PIXEL_RATE, 1,
					       GC1029_PIXEL_RATE);

	gc1029->link_freq = v4l2_ctrl_new_int_menu(hdl, &gc1029_ctrl_ops,
						   V4L2_CID_LINK_FREQ,
						   ARRAY_SIZE(gc1029_link_freqs) - 1,
						   0, gc1029_link_freqs);
	if (gc1029->link_freq)
		gc1029->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	gc1029->hblank = v4l2_ctrl_new_std(hdl, &gc1029_ctrl_ops,
					   V4L2_CID_HBLANK,
					   GC1029_HBLANK, GC1029_HBLANK, 1,
					   GC1029_HBLANK);
	if (gc1029->hblank)
		gc1029->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	gc1029->vblank = v4l2_ctrl_new_std(hdl, &gc1029_ctrl_ops,
					   V4L2_CID_VBLANK,
					   GC1029_VBLANK, GC1029_VBLANK_MAX, 1,
					   GC1029_VBLANK);

	gc1029->exposure = v4l2_ctrl_new_std(hdl, &gc1029_ctrl_ops,
					     V4L2_CID_EXPOSURE,
					     GC1029_EXPOSURE_MIN,
					     GC1029_VTS - GC1029_EXPOSURE_MARGIN,
					     GC1029_EXPOSURE_STEP,
					     GC1029_EXPOSURE_DEFAULT);

	gc1029->analogue_gain = v4l2_ctrl_new_std(hdl, &gc1029_ctrl_ops,
						  V4L2_CID_ANALOGUE_GAIN,
						  GC1029_ANA_GAIN_MIN,
						  GC1029_ANA_GAIN_MAX,
						  GC1029_ANA_GAIN_STEP,
						  GC1029_ANA_GAIN_DEFAULT);

	if (hdl->error) {
		ret = hdl->error;
		goto err_free;
	}

	ret = v4l2_fwnode_device_parse(&gc1029->client->dev, &props);
	if (ret)
		goto err_free;

	ret = v4l2_ctrl_new_fwnode_properties(hdl, &gc1029_ctrl_ops, &props);
	if (ret)
		goto err_free;

	gc1029->sd.ctrl_handler = hdl;
	return 0;

err_free:
	v4l2_ctrl_handler_free(hdl);
	return ret;
}

static int gc1029_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct gc1029 *gc1029;
	int ret;

	gc1029 = devm_kzalloc(dev, sizeof(*gc1029), GFP_KERNEL);
	if (!gc1029)
		return -ENOMEM;

	gc1029->client = client;
	gc1029->cur_mode = &gc1029_modes[0];
	mutex_init(&gc1029->mutex);

	gc1029->regmap = devm_cci_regmap_init_i2c(client, 16);
	if (IS_ERR(gc1029->regmap)) {
		ret = PTR_ERR(gc1029->regmap);
		dev_err(dev, "Failed to init CCI regmap: %d\n", ret);
		goto err_mutex;
	}

	gc1029->supplies[0].supply = "avdd";
	gc1029->supplies[1].supply = "dovdd";
	gc1029->supplies[2].supply = "dvdd";
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(gc1029->supplies),
				      gc1029->supplies);
	if (ret) {
		dev_dbg(dev, "Regulators unavailable (%d), assuming INT3472 handles power\n", ret);
		memset(gc1029->supplies, 0, sizeof(gc1029->supplies));
	}

	gc1029->reset_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(gc1029->reset_gpio)) {
		ret = PTR_ERR(gc1029->reset_gpio);
		goto err_mutex;
	}

	gc1029->powerdown_gpio = devm_gpiod_get_optional(dev, "powerdown",
							 GPIOD_OUT_LOW);
	if (IS_ERR(gc1029->powerdown_gpio)) {
		ret = PTR_ERR(gc1029->powerdown_gpio);
		goto err_mutex;
	}

	gc1029->xclk = devm_v4l2_sensor_clk_get(dev, NULL);
	if (IS_ERR(gc1029->xclk)) {
		ret = PTR_ERR(gc1029->xclk);
		goto err_mutex;
	}

	ret = gc1029_check_hwcfg(dev, gc1029);
	if (ret)
		goto err_mutex;

	v4l2_i2c_subdev_init(&gc1029->sd, client, &gc1029_subdev_ops);
	gc1029->sd.internal_ops = &gc1029_internal_ops;
	gc1029->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE | V4L2_SUBDEV_FL_HAS_EVENTS;
	gc1029->sd.state_lock = &gc1029->mutex;

	ret = gc1029_init_controls(gc1029);
	if (ret) {
		dev_err(dev, "Failed to init controls: %d\n", ret);
		goto err_mutex;
	}

	gc1029->pad.flags = MEDIA_PAD_FL_SOURCE;
	gc1029->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	ret = media_entity_pads_init(&gc1029->sd.entity, 1, &gc1029->pad);
	if (ret) {
		dev_err(dev, "Failed to init media entity: %d\n", ret);
		goto err_ctrls;
	}

	ret = v4l2_subdev_init_finalize(&gc1029->sd);
	if (ret) {
		dev_err(dev, "Failed to finalize subdev: %d\n", ret);
		goto err_media;
	}

	pm_runtime_enable(dev);

	ret = pm_runtime_resume_and_get(dev);
	if (ret) {
		dev_err(dev, "Failed to power on sensor: %d\n", ret);
		goto err_pm;
	}

	ret = gc1029_detect(gc1029);
	if (ret)
		goto err_power;

	ret = v4l2_async_register_subdev_sensor(&gc1029->sd);
	if (ret) {
		dev_err(dev, "Failed to register async subdev: %d\n", ret);
		goto err_power;
	}

	pm_runtime_put(dev);

	dev_info(dev, "GC1029 IR probed (SGRBG10 %ux%u@%ufps)\n",
		 gc1029->cur_mode->width, gc1029->cur_mode->height,
		 gc1029->cur_mode->max_fps);
	return 0;

err_power:
	pm_runtime_put_sync(dev);
err_pm:
	pm_runtime_disable(dev);
	pm_runtime_set_suspended(dev);
	v4l2_subdev_cleanup(&gc1029->sd);
err_media:
	media_entity_cleanup(&gc1029->sd.entity);
err_ctrls:
	v4l2_ctrl_handler_free(&gc1029->ctrls);
err_mutex:
	mutex_destroy(&gc1029->mutex);
	return ret;
}

static void gc1029_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct gc1029 *gc1029 = to_gc1029(sd);
	struct device *dev = &client->dev;

	v4l2_async_unregister_subdev(sd);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(&gc1029->ctrls);

	pm_runtime_disable(dev);
	if (!pm_runtime_status_suspended(dev))
		gc1029_power_off(gc1029);
	pm_runtime_set_suspended(dev);

	mutex_destroy(&gc1029->mutex);
}

static const struct acpi_device_id gc1029_acpi_ids[] = {
	{ "GCTI1029" },
	{ }
};
MODULE_DEVICE_TABLE(acpi, gc1029_acpi_ids);

static const struct i2c_device_id gc1029_id[] = {
	{ "gc1029", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, gc1029_id);

static struct i2c_driver gc1029_i2c_driver = {
	.driver = {
		.name = "gc1029",
		.pm = pm_sleep_ptr(&gc1029_pm_ops),
		.acpi_match_table = gc1029_acpi_ids,
	},
	.probe = gc1029_probe,
	.remove = gc1029_remove,
	.id_table = gc1029_id,
};

module_i2c_driver(gc1029_i2c_driver);

MODULE_SOFTDEP("pre: v4l2-fwnode v4l2-cci");
MODULE_DESCRIPTION("GalaxyCore GC1029 IR sensor driver (Intel IPU6)");
MODULE_LICENSE("GPL");
