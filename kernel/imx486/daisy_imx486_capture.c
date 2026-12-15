// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2018 Intel Corporation
/*
 * Daisy IMX486 RAW10 V4L2 sensor driver for the Xiaomi Mi A2 Lite.
 * Daisy lab, 2026-12-13. Board checks, power, live controls and three modes.
 *
 * Based on the complete IMX486 donor from sdm660-mainline/linux:
 * a8353824cfea0f2ff4b92cf9ba2a3274dd97f13d, driver by Gianluca Boiano.
 * Donor ancestry: imx376.c -> imx258.c (Intel Corporation), through
 * https://github.com/GH4NG/meizu-m1882-mainline-linux.
 *
 * The five daisy_initialization_* and daisy_mode_* arrays use register
 * pairs recovered from Xiaomi's Daisy V11.0.21.0.QDLMIXM factory image,
 * /vendor/lib/libmmcamera_sakura_imx486_ofilm.so. See README.md for
 * offsets, source checks and the separate status of the register data.
 * The module needs no Android library at build time or runtime.
 */

#include <linux/bits.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <dt-bindings/clock/qcom,gcc-msm8953.h>
#include <dt-bindings/gpio/gpio.h>
#include <media/v4l2-cci.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-fwnode.h>

#define DRIVER_NAME "daisy_imx486_capture"
#define CCI_PATH "/soc@0/cci@1b0c000"
#define BUS_PATH CCI_PATH "/i2c-bus@0"
#define NODE_PATH BUS_PATH "/camera-sensor@10"
#define FRONT_PATH CCI_PATH "/i2c-bus@1/camera-sensor@10"
#define GCC_PATH "/soc@0/clock-controller@1800000"
#define TLMM_PATH "/soc@0/pinctrl@1000000"
#define RPM_PATH "/remoteproc/smd-edge/rpm-requests/regulators"
#define XCLK_RATE 24000000UL
#define IMX486_CHIP_ID 0x0486
#define IMX486_REG_CHIP_ID CCI_REG16(0x0016)
#define IMX486_REG_MODE_SELECT CCI_REG8(0x0100)
#define IMX486_WIDTH 4032U
#define IMX486_HEIGHT 3016U
#define IMX486_NATIVE_WIDTH 4032U
#define IMX486_NATIVE_HEIGHT 3016U
#define IMX486_LINE_LENGTH 4192U
#define IMX486_FRAME_LENGTH 3116U
#define IMX486_EXPOSURE 3106U
#define IMX486_EXPOSURE_MIN 4U
#define IMX486_EXPOSURE_MARGIN 10U
#define IMX486_EXPOSURE_MAX (IMX486_FRAME_LENGTH - IMX486_EXPOSURE_MARGIN)
#define IMX486_ANALOGUE_GAIN_DEFAULT 0U
#define IMX486_ANALOGUE_GAIN_MAX 480U
#define IMX486_REG_GROUP_HOLD CCI_REG8(0x0104)
#define IMX486_REG_EXPOSURE CCI_REG16(0x0202)
#define IMX486_REG_ANALOGUE_GAIN CCI_REG16(0x0204)
#define IMX486_REG_LINE_LENGTH CCI_REG16(0x0342)
#define IMX486_REG_FRAME_LENGTH CCI_REG16(0x0340)
#define IMX486_PIXEL_RATE 392000000ULL
#define IMX486_LINK_FREQ 498000000LL

/* One explicitly created Daisy DT node; no generic sony,imx486 alias. */
static unsigned int resources_held;
static int last_error;
static int cleanup_error;
static bool active_stream;
static bool faulted;
/* Load-time diagnostic switch. Leave off for per-frame automatic controls. */
static bool trace_controls;
module_param(resources_held, uint, 0444);
module_param(last_error, int, 0444);
module_param(cleanup_error, int, 0444);
module_param(active_stream, bool, 0444);
module_param(faulted, bool, 0444);
module_param(trace_controls, bool, 0444);
MODULE_PARM_DESC(trace_controls, "Log bounded live-control register readbacks and monotonic timestamps");

/* Factory initialization_0; 59 ordered byte writes. */
static const struct cci_reg_sequence daisy_initialization_0[] = {
	{ CCI_REG8(0x0136), 0x18 },
	{ CCI_REG8(0x0137), 0x00 },
	{ CCI_REG8(0x3040), 0x02 },
	{ CCI_REG8(0x3041), 0x04 },
	{ CCI_REG8(0x4340), 0x01 },
	{ CCI_REG8(0x4341), 0x02 },
	{ CCI_REG8(0x4342), 0x04 },
	{ CCI_REG8(0x4344), 0x00 },
	{ CCI_REG8(0x4345), 0x2c },
	{ CCI_REG8(0x4346), 0x00 },
	{ CCI_REG8(0x4347), 0x26 },
	{ CCI_REG8(0x434c), 0x00 },
	{ CCI_REG8(0x434d), 0x31 },
	{ CCI_REG8(0x434e), 0x00 },
	{ CCI_REG8(0x434f), 0x2c },
	{ CCI_REG8(0x4350), 0x00 },
	{ CCI_REG8(0x4351), 0x0a },
	{ CCI_REG8(0x4354), 0x00 },
	{ CCI_REG8(0x4355), 0x2a },
	{ CCI_REG8(0x4356), 0x00 },
	{ CCI_REG8(0x4357), 0x1f },
	{ CCI_REG8(0x435c), 0x00 },
	{ CCI_REG8(0x435d), 0x2f },
	{ CCI_REG8(0x435e), 0x00 },
	{ CCI_REG8(0x435f), 0x2a },
	{ CCI_REG8(0x4360), 0x00 },
	{ CCI_REG8(0x4361), 0x0a },
	{ CCI_REG8(0x4600), 0x2a },
	{ CCI_REG8(0x4601), 0x30 },
	{ CCI_REG8(0x4920), 0x0a },
	{ CCI_REG8(0x4926), 0x01 },
	{ CCI_REG8(0x4929), 0x01 },
	{ CCI_REG8(0x4938), 0x01 },
	{ CCI_REG8(0x4959), 0x15 },
	{ CCI_REG8(0x4a38), 0x0a },
	{ CCI_REG8(0x4a39), 0x05 },
	{ CCI_REG8(0x4a3c), 0x0f },
	{ CCI_REG8(0x4a3d), 0x05 },
	{ CCI_REG8(0x4a3e), 0x05 },
	{ CCI_REG8(0x4a40), 0x0f },
	{ CCI_REG8(0x4a4a), 0x01 },
	{ CCI_REG8(0x4a4b), 0x01 },
	{ CCI_REG8(0x4a4c), 0x01 },
	{ CCI_REG8(0x4a4d), 0x01 },
	{ CCI_REG8(0x4a4e), 0x01 },
	{ CCI_REG8(0x4a4f), 0x01 },
	{ CCI_REG8(0x4a50), 0x01 },
	{ CCI_REG8(0x4a51), 0x01 },
	{ CCI_REG8(0x4a76), 0x16 },
	{ CCI_REG8(0x4a77), 0x16 },
	{ CCI_REG8(0x4a78), 0x16 },
	{ CCI_REG8(0x4a79), 0x16 },
	{ CCI_REG8(0x4a7a), 0x16 },
	{ CCI_REG8(0x4a7b), 0x16 },
	{ CCI_REG8(0x4a7c), 0x16 },
	{ CCI_REG8(0x4a7d), 0x16 },
	{ CCI_REG8(0x555e), 0x01 },
	{ CCI_REG8(0x5563), 0x01 },
	{ CCI_REG8(0x70da), 0x02 },
};

/* Factory initialization_1, one byte write. */
static const struct cci_reg_sequence daisy_initialization_1[] = {
	{ CCI_REG8(0x0101), 0x00 },
};

/* Exact factory mode0: 4032x3016, 392MHz VT, 498MHz CSI link.
 * No modified voltage/power sequence. Timing and link metadata match the table.
 */
static const struct cci_reg_sequence daisy_mode_12mp[] = {
	{ CCI_REG8(0x0112), 0x0a },
	{ CCI_REG8(0x0113), 0x0a },
	{ CCI_REG8(0x0114), 0x03 },
	{ CCI_REG8(0x0342), 0x10 },
	{ CCI_REG8(0x0343), 0x60 },
	{ CCI_REG8(0x0340), 0x0c },
	{ CCI_REG8(0x0341), 0x2c },
	{ CCI_REG8(0x0344), 0x00 },
	{ CCI_REG8(0x0345), 0x00 },
	{ CCI_REG8(0x0346), 0x00 },
	{ CCI_REG8(0x0347), 0x00 },
	{ CCI_REG8(0x0348), 0x0f },
	{ CCI_REG8(0x0349), 0xbf },
	{ CCI_REG8(0x034a), 0x0b },
	{ CCI_REG8(0x034b), 0xc7 },
	{ CCI_REG8(0x0220), 0x00 },
	{ CCI_REG8(0x0222), 0x01 },
	{ CCI_REG8(0x0900), 0x00 },
	{ CCI_REG8(0x0901), 0x11 },
	{ CCI_REG8(0x0902), 0x00 },
	{ CCI_REG8(0x3130), 0x01 },
	{ CCI_REG8(0x034c), 0x0f },
	{ CCI_REG8(0x034d), 0xc0 },
	{ CCI_REG8(0x034e), 0x0b },
	{ CCI_REG8(0x034f), 0xc8 },
	{ CCI_REG8(0x0301), 0x06 },
	{ CCI_REG8(0x0303), 0x02 },
	{ CCI_REG8(0x0305), 0x02 },
	{ CCI_REG8(0x0306), 0x00 },
	{ CCI_REG8(0x0307), 0x62 },
	{ CCI_REG8(0x030b), 0x01 },
	{ CCI_REG8(0x030d), 0x02 },
	{ CCI_REG8(0x030e), 0x00 },
	{ CCI_REG8(0x030f), 0x53 },
	{ CCI_REG8(0x0310), 0x01 },
	{ CCI_REG8(0x0700), 0x00 },
	{ CCI_REG8(0x0701), 0x48 },
	{ CCI_REG8(0x0820), 0x0f },
	{ CCI_REG8(0x0821), 0x90 },
	{ CCI_REG8(0x3100), 0x04 },
	{ CCI_REG8(0x7036), 0x00 },
	{ CCI_REG8(0x704e), 0x00 },
	{ CCI_REG8(0x0202), 0x0c },
	{ CCI_REG8(0x0203), 0x22 },
	{ CCI_REG8(0x0224), 0x01 },
	{ CCI_REG8(0x0225), 0xf4 },
	{ CCI_REG8(0x0204), 0x00 },
	{ CCI_REG8(0x0205), 0x00 },
	{ CCI_REG8(0x020e), 0x01 },
	{ CCI_REG8(0x020f), 0x00 },
	{ CCI_REG8(0x0216), 0x00 },
	{ CCI_REG8(0x0217), 0x00 },
	{ CCI_REG8(0x0226), 0x01 },
	{ CCI_REG8(0x0227), 0x00 },
};

static const struct cci_reg_sequence daisy_mode_preview[] = {
	{ CCI_REG8(0x0112), 0x0a },
	{ CCI_REG8(0x0113), 0x0a },
	{ CCI_REG8(0x0114), 0x03 },
	{ CCI_REG8(0x0342), 0x08 },
	{ CCI_REG8(0x0343), 0x30 },
	{ CCI_REG8(0x0340), 0x0a },
	{ CCI_REG8(0x0341), 0x6e },
	{ CCI_REG8(0x0344), 0x00 },
	{ CCI_REG8(0x0345), 0x00 },
	{ CCI_REG8(0x0346), 0x00 },
	{ CCI_REG8(0x0347), 0x00 },
	{ CCI_REG8(0x0348), 0x0f },
	{ CCI_REG8(0x0349), 0xbf },
	{ CCI_REG8(0x034a), 0x0b },
	{ CCI_REG8(0x034b), 0xc7 },
	{ CCI_REG8(0x0220), 0x00 },
	{ CCI_REG8(0x0222), 0x01 },
	{ CCI_REG8(0x0900), 0x01 },
	{ CCI_REG8(0x0901), 0x22 },
	{ CCI_REG8(0x0902), 0x00 },
	{ CCI_REG8(0x3130), 0x01 },
	{ CCI_REG8(0x034c), 0x07 },
	{ CCI_REG8(0x034d), 0xe0 },
	{ CCI_REG8(0x034e), 0x05 },
	{ CCI_REG8(0x034f), 0xe4 },
	{ CCI_REG8(0x0301), 0x06 },
	{ CCI_REG8(0x0303), 0x02 },
	{ CCI_REG8(0x0305), 0x02 },
	{ CCI_REG8(0x0306), 0x00 },
	{ CCI_REG8(0x0307), 0x2a },
	{ CCI_REG8(0x030b), 0x01 },
	{ CCI_REG8(0x030d), 0x02 },
	{ CCI_REG8(0x030e), 0x00 },
	{ CCI_REG8(0x030f), 0x2a },
	{ CCI_REG8(0x0310), 0x01 },
	{ CCI_REG8(0x0700), 0x01 },
	{ CCI_REG8(0x0701), 0x50 },
	{ CCI_REG8(0x0820), 0x07 },
	{ CCI_REG8(0x0821), 0xe0 },
	{ CCI_REG8(0x3100), 0x04 },
	{ CCI_REG8(0x7036), 0x02 },
	{ CCI_REG8(0x704e), 0x02 },
	{ CCI_REG8(0x0202), 0x0a },
	{ CCI_REG8(0x0203), 0x64 },
	{ CCI_REG8(0x0224), 0x01 },
	{ CCI_REG8(0x0225), 0xf4 },
	{ CCI_REG8(0x0204), 0x00 },
	{ CCI_REG8(0x0205), 0x00 },
	{ CCI_REG8(0x020e), 0x01 },
	{ CCI_REG8(0x020f), 0x00 },
	{ CCI_REG8(0x0216), 0x00 },
	{ CCI_REG8(0x0217), 0x00 },
	{ CCI_REG8(0x0226), 0x01 },
	{ CCI_REG8(0x0227), 0x00 },
};
static const struct cci_reg_sequence daisy_mode_60fps[] = {
	{ CCI_REG8(0x0112), 0x0a },
	{ CCI_REG8(0x0113), 0x0a },
	{ CCI_REG8(0x0114), 0x03 },
	{ CCI_REG8(0x0342), 0x08 },
	{ CCI_REG8(0x0343), 0x30 },
	{ CCI_REG8(0x0340), 0x06 },
	{ CCI_REG8(0x0341), 0x16 },
	{ CCI_REG8(0x0344), 0x00 },
	{ CCI_REG8(0x0345), 0x00 },
	{ CCI_REG8(0x0346), 0x00 },
	{ CCI_REG8(0x0347), 0x00 },
	{ CCI_REG8(0x0348), 0x0f },
	{ CCI_REG8(0x0349), 0xbf },
	{ CCI_REG8(0x034a), 0x0b },
	{ CCI_REG8(0x034b), 0xc7 },
	{ CCI_REG8(0x0220), 0x00 },
	{ CCI_REG8(0x0222), 0x01 },
	{ CCI_REG8(0x0900), 0x01 },
	{ CCI_REG8(0x0901), 0x22 },
	{ CCI_REG8(0x0902), 0x00 },
	{ CCI_REG8(0x3130), 0x01 },
	{ CCI_REG8(0x034c), 0x07 },
	{ CCI_REG8(0x034d), 0xe0 },
	{ CCI_REG8(0x034e), 0x05 },
	{ CCI_REG8(0x034f), 0xe4 },
	{ CCI_REG8(0x0301), 0x06 },
	{ CCI_REG8(0x0303), 0x02 },
	{ CCI_REG8(0x0305), 0x02 },
	{ CCI_REG8(0x0306), 0x00 },
	{ CCI_REG8(0x0307), 0x31 },
	{ CCI_REG8(0x030b), 0x01 },
	{ CCI_REG8(0x030d), 0x02 },
	{ CCI_REG8(0x030e), 0x00 },
	{ CCI_REG8(0x030f), 0x30 },
	{ CCI_REG8(0x0310), 0x01 },
	{ CCI_REG8(0x0700), 0x01 },
	{ CCI_REG8(0x0701), 0x30 },
	{ CCI_REG8(0x0820), 0x09 },
	{ CCI_REG8(0x0821), 0x00 },
	{ CCI_REG8(0x3100), 0x04 },
	{ CCI_REG8(0x7036), 0x02 },
	{ CCI_REG8(0x704e), 0x02 },
	{ CCI_REG8(0x0202), 0x06 },
	{ CCI_REG8(0x0203), 0x0c },
	{ CCI_REG8(0x0224), 0x01 },
	{ CCI_REG8(0x0225), 0xf4 },
	{ CCI_REG8(0x0204), 0x00 },
	{ CCI_REG8(0x0205), 0x00 },
	{ CCI_REG8(0x020e), 0x01 },
	{ CCI_REG8(0x020f), 0x00 },
	{ CCI_REG8(0x0216), 0x00 },
	{ CCI_REG8(0x0217), 0x00 },
	{ CCI_REG8(0x0226), 0x01 },
	{ CCI_REG8(0x0227), 0x00 },
};

struct imx486_mode {
 u32 width, height, line_length, frame_length;
 s64 pixel_rate;
 unsigned int link_index, vt_pll, op_pll;
 const struct cci_reg_sequence *registers;
 size_t register_count;
};
static const s64 imx486_link_freqs[] = {252000000, 498000000, 288000000};
static const struct imx486_mode modes[] = {
 {2016,1508,2096,2670,168000000,0,42,42,daisy_mode_preview,ARRAY_SIZE(daisy_mode_preview)},
 {4032,3016,4192,3116,392000000,1,98,83,daisy_mode_12mp,ARRAY_SIZE(daisy_mode_12mp)},
 {2016,1508,2096,1558,196000000,2,49,48,daisy_mode_60fps,ARRAY_SIZE(daisy_mode_60fps)},
};
static const struct imx486_mode *pick_mode(u32 width, u32 height, bool fast)
{
 return width <= modes[0].width && height <= modes[0].height ? &modes[fast ? 2 : 0] : &modes[1];
}

enum rail_id { AVDD, DVDD, DOVDD, VAF, RAIL_COUNT };
enum operation { RESET_ASSERT, RESET_RELEASE, RAIL_ON, CLOCK_ON,
                 CLOCK_OFF, RAIL_OFF };
struct power_step { enum operation op; unsigned int rail; unsigned int ms; };
struct rail_spec {
	const char *name;
	const char *path;
	int min_uv;
	int max_uv;
};
static const struct rail_spec rails[RAIL_COUNT] = {
	[AVDD] = { "avdd", "/vreg-cam-front-avdd", 2800000, 2800000 },
	[DVDD] = { "dvdd", RPM_PATH "/l2", 1100000, 1200000 },
	[DOVDD] = { "dovdd", RPM_PATH "/l6", 1800000, 1800000 },
	[VAF] = { "vaf", RPM_PATH "/l17", 2850000, 2850000 },
};

/* Stock IMX486 order; each delay follows its completed operation. */
static const struct power_step imx_up[] = {
	{ RAIL_ON, DOVDD, 1 }, { RAIL_ON, AVDD, 1 },
	{ RAIL_ON, DVDD, 1 }, { RAIL_ON, VAF, 5 },
	{ RESET_ASSERT, 0, 5 }, { RESET_RELEASE, 0, 10 },
	{ CLOCK_ON, 0, 10 },
};
static const struct power_step imx_down[] = {
	{ CLOCK_OFF, 0, 1 }, { RESET_ASSERT, 0, 5 },
	{ RAIL_OFF, VAF, 5 }, { RAIL_OFF, DVDD, 1 },
	{ RAIL_OFF, AVDD, 1 }, { RAIL_OFF, DOVDD, 1 },
};

/* Daisy/Ofilm calibration and actuator-specific command format. */
#define FOCUS_INFINITY 262
#define FOCUS_MACRO 524
#define FOCUS_DEFAULT 393
#define FOCUS_ADDRESS 0x0c

struct imx486 {
	const struct imx486_mode *mode;
	bool fast_video;
	struct v4l2_ctrl *pixel_rate, *link_freq, *hblank, *vblank;
	struct i2c_client *client;
	struct i2c_client *actuator;
	struct v4l2_ctrl *focus;
	bool focus_initialized, focus_known;
	unsigned int focus_position;
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct regmap *regmap;
	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *exposure;
	struct v4l2_ctrl *analogue_gain;
	/* Persistent cluster storage; exposure is the master control. */
	struct v4l2_ctrl *image_controls[2];
	/* Separate from power poison: a control fault MUST still permit STREAMOFF. */
	int image_control_error;
	/* Stream transitions share the subdev/controls mutex. */
	bool streaming;
	bool registered;
	bool pm_enabled;
	bool poisoned;

	/* Each runtime cycle owns explicit regulator/clock/reset references. */
	struct regulator *supply[RAIL_COUNT];
	bool enabled[RAIL_COUNT];
	struct clk *xclk;
	struct gpio_desc *reset;
	bool clock_exclusive;
	bool clock_enabled;
	bool clock_rate_changed;
	unsigned long old_clock_rate;
	bool reset_asserted;
	bool power_module_ref;
};

static inline struct imx486 *to_imx486(struct v4l2_subdev *sd)
{
	return container_of(sd, struct imx486, sd);
}

static bool path_is(const struct device_node *np, const char *path)
{
	struct device_node *expected;
	bool matches;

	if (!np)
		return false;

	expected = of_find_node_by_path(path);
	matches = np == expected;
	of_node_put(expected);
	return matches;
}

static int check_specifier(struct device_node *np, const char *property,
			   const char *cells, const char *path,
			   unsigned int count, unsigned int a, unsigned int b)
{
	struct of_phandle_args args;
	int ret = of_parse_phandle_with_args(np, property, cells, 0, &args);

	if (ret)
		return ret;
	ret = path_is(args.np, path) && args.args_count == count &&
		args.args[0] == a && (count == 1 || args.args[1] == b) ? 0 : -EINVAL;
	of_node_put(args.np);
	return ret;
}

static int validate_dt(struct i2c_client *client)
{
	struct device_node *np = client->dev.of_node, *provider, *front, *front_avdd;
	struct device_node *parent = NULL, *controller = NULL;
	unsigned int i;
	u32 val;
	char prop[32];
	const char *clock_name;
	int ret = -EINVAL;

	if (!of_device_is_compatible(of_root, "xiaomi,daisy") ||
	    !path_is(np, NODE_PATH) || client->addr != 0x10 || client->flags ||
	    !of_device_is_compatible(np, "xiaomi,daisy-imx486-capture") ||
	    !path_is(client->adapter->dev.of_node, BUS_PATH) ||
	    !i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return -ENODEV;
	if (of_property_count_u32_elems(np, "clocks") != 2 ||
	    of_property_count_u32_elems(np, "reset-gpios") != 3 ||
	    of_property_count_strings(np, "clock-names") != 1 ||
	    of_property_read_string(np, "clock-names", &clock_name) ||
	    strcmp(clock_name, "xclk"))
		return -EINVAL;
	parent = of_get_parent(np);
	controller = of_get_parent(parent);
	if (parent != client->adapter->dev.of_node ||
	    !path_is(controller, CCI_PATH) ||
	    !of_device_is_compatible(controller, "qcom,msm8953-cci") ||
	    of_property_read_u32(parent, "reg", &val) || val != 0)
		goto out;

	ret = check_specifier(np, "clocks", "#clock-cells", GCC_PATH, 1,
			      GCC_CAMSS_MCLK0_CLK, 0);
	if (ret)
		goto out;
	ret = check_specifier(np, "reset-gpios", "#gpio-cells", TLMM_PATH, 2,
			      33, GPIO_ACTIVE_LOW);
	if (ret)
		goto out;

	for (i = 0; i < RAIL_COUNT; i++) {
		snprintf(prop, sizeof(prop), "%s-supply", rails[i].name);
		if (of_property_count_u32_elems(np, prop) != 1) {
			ret = -EINVAL;
			goto out;
		}
		provider = of_parse_phandle(np, prop, 0);
		ret = path_is(provider, rails[i].path) ? 0 : -EINVAL;
		if (!ret && i == AVDD) {
			if (!of_device_is_compatible(provider, "regulator-fixed") ||
			    of_property_read_u32(provider, "regulator-min-microvolt", &val) ||
			    val != 2800000 ||
			    of_property_read_u32(provider, "regulator-max-microvolt", &val) ||
			    val != 2800000)
				ret = -EINVAL;
			/* Share the very same provider already used by the front camera. */
			front = of_find_node_by_path(FRONT_PATH);
			front_avdd = front ? of_parse_phandle(front, "avdd-supply", 0) : NULL;
			if (!front || front_avdd != provider)
				ret = -EINVAL;
			of_node_put(front_avdd);
			of_node_put(front);
		}
		dev_info(&client->dev, "resource=%s provider=%pOF checked=%d\n",
			 rails[i].name, provider, ret);
		of_node_put(provider);
		if (ret)
			goto out;
	}
out:
	of_node_put(controller);
	of_node_put(parent);
	return ret;
}

static int reset_to(struct imx486 *t, bool asserted)
{
	int value;

	/* A failed readback must not leave the previous assertion marked valid. */
	t->reset_asserted = false;
	gpiod_set_value_cansleep(t->reset, asserted);
	value = gpiod_get_value_cansleep(t->reset);
	if (value < 0)
		return value;
	if (value != asserted)
		return -EIO;
	t->reset_asserted = asserted;
	return 0;
}

static int acquire(struct imx486 *t)
{
	struct device *dev = &t->client->dev;
	unsigned int i;
	int ret, uv;
	ret = validate_dt(t->client);
	if (ret)
		return ret;
	for (i = 0; i < RAIL_COUNT; i++) {
		t->supply[i] = regulator_get(dev, rails[i].name);
		if (IS_ERR(t->supply[i])) {
			ret = PTR_ERR(t->supply[i]);
			t->supply[i] = NULL;
			return ret;
		}
	}
	t->xclk = clk_get(dev, "xclk");
	if (IS_ERR(t->xclk)) {
		ret = PTR_ERR(t->xclk);
		t->xclk = NULL;
		return ret;
	}
	ret = clk_rate_exclusive_get(t->xclk);
	if (ret)
		return ret;
	t->clock_exclusive = true;
	t->old_clock_rate = clk_get_rate(t->xclk);
	/* A known previous rate is required for balanced restoration. */
	if (!t->old_clock_rate)
		return -EINVAL;
	dev_info(dev, "xclk_before=%lu requested=%lu\n", t->old_clock_rate, XCLK_RATE);
	t->reset = gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(t->reset)) {
		ret = PTR_ERR(t->reset);
		t->reset = NULL;
		return ret;
	}
	if (!gpiod_is_active_low(t->reset))
		return -EINVAL;
	ret = reset_to(t, true);
	if (ret)
		return ret;

	for (i = 0; i < RAIL_COUNT; i++) {
		/* Fixed shared AVDD needs no new voltage vote. */
		if (i != AVDD) {
			ret = regulator_set_voltage(t->supply[i], rails[i].min_uv,
						    rails[i].max_uv);
			if (ret)
				return ret;
		}
		uv = regulator_get_voltage(t->supply[i]);
		dev_info(dev, "voltage=%s min=%d max=%d readback=%d\n",
			 rails[i].name, rails[i].min_uv, rails[i].max_uv, uv);
		if (uv < 0)
			return uv;
		if (uv < rails[i].min_uv || uv > rails[i].max_uv)
			return -ERANGE;
	}
	return 0;
}

static int do_step(struct imx486 *t, const struct power_step *s, bool *did)
{
	int ret = 0;

	*did = true;
	switch (s->op) {
	case RESET_ASSERT:
	case RESET_RELEASE:
		if (!t->reset) {
			*did = false;
			break;
		}
		ret = reset_to(t, s->op == RESET_ASSERT);
		break;
	case RAIL_ON:
		ret = regulator_enable(t->supply[s->rail]);
		if (!ret)
			t->enabled[s->rail] = true;
		break;
	case RAIL_OFF:
		if (!t->enabled[s->rail]) {
			*did = false;
			break;
		}
		ret = regulator_disable(t->supply[s->rail]);
		if (!ret)
			t->enabled[s->rail] = false;
		break;
	case CLOCK_ON:
		ret = clk_set_rate(t->xclk, XCLK_RATE);
		/* Observe even on failure, so an altered rate is restored. */
		t->clock_rate_changed = clk_get_rate(t->xclk) != t->old_clock_rate;
		if (ret)
			break;
		if (clk_get_rate(t->xclk) != XCLK_RATE) {
			ret = -ERANGE;
			break;
		}
		ret = clk_prepare_enable(t->xclk);
		if (!ret)
			t->clock_enabled = true;
		break;
	case CLOCK_OFF:
		if (!t->clock_enabled) {
			*did = false;
			break;
		}
		clk_disable_unprepare(t->xclk);
		t->clock_enabled = false;
		break;
	}
	/* Keep stock settling delay even if the operation reported an error. */
	if (*did && s->ms)
		usleep_range(s->ms * 1000, s->ms * 1000 + 1000);
	return ret;
}

/*
 * Unwind only our own regulator enable references. Shared rails may remain on
 * for another consumer, which is not an error. A failed disable keeps its
 * consumer/reference; no force-disable or raw GPIO/MMIO fallback is allowed.
 */
static int imx486_release_power(struct imx486 *t)
{
	struct device *dev = &t->client->dev;
	unsigned int i, held = 0;
	int ret, first = 0;
	bool did;

	for (i = 0; i < ARRAY_SIZE(imx_down); i++) {
		ret = do_step(t, &imx_down[i], &did);
		if (ret) {
			if (!first)
				first = ret;
			dev_err(dev, "power-down step %u failed: %d\n", i, ret);
		}
	}

	if (t->xclk && t->clock_rate_changed) {
		ret = clk_set_rate(t->xclk, t->old_clock_rate);
		if (!ret && clk_get_rate(t->xclk) != t->old_clock_rate)
			ret = -EIO;
		if (ret) {
			if (!first)
				first = ret;
			dev_err(dev, "restoring MCLK rate failed: %d\n", ret);
		} else {
			t->clock_rate_changed = false;
		}
	}

	for (i = 0; i < RAIL_COUNT; i++) {
		if (t->enabled[i]) {
			held |= BIT(i);
			continue;
		}
		if (t->supply[i]) {
			/* Release this consumer and its voltage vote when disabled. */
			regulator_put(t->supply[i]);
			t->supply[i] = NULL;
		}
	}
	if (t->xclk) {
		if (t->clock_enabled || t->clock_rate_changed) {
			held |= BIT(4);
		} else {
			if (t->clock_exclusive)
				clk_rate_exclusive_put(t->xclk);
			t->clock_exclusive = false;
			clk_put(t->xclk);
			t->xclk = NULL;
		}
	}
	if (t->reset) {
		if (!t->reset_asserted || held) {
			held |= BIT(5);
		} else {
			gpiod_put(t->reset);
			t->reset = NULL;
		}
	}

	resources_held = held;
	if (held && !first)
		first = -EBUSY;
	cleanup_error = first;
	if (first) {
		t->poisoned = true;
		faulted = true;
		dev_err(dev, "cleanup failed: errno=%d held=0x%x; no automatic retry\n",
			first, held);
	}
	if (held) {
		/* The power-cycle reference was acquired before any resource. */
		dev_err(dev, "resources retained; module remains in use, recover by reboot\n");
	} else if (t->power_module_ref) {
		t->power_module_ref = false;
		module_put(THIS_MODULE);
	}
	return first;
}


/* Actuator and image controls run under the same ctrl/state mutex. STREAMON
 * owns the sensor PM reference throughout live writes; STREAMOFF takes this
 * same mutex before standby/parking/power release. No independent PM lease,
 * raw userspace I2C, delayed work or new power path is introduced.
 * The dummy client exclusively reserves 0x0c, and i2c_transfer serializes on
 * the adapter bus. Failed writes are never retried or treated as a known DAC.
 */
static int imx486_focus_message(struct imx486 *t, u8 *bytes, u16 length)
{
	struct i2c_msg msg = { .addr = FOCUS_ADDRESS, .len = length, .buf = bytes };
	int ret;
	if (!t->actuator || !t->power_module_ref || !t->clock_enabled)
		return -EIO;
	ret = i2c_transfer(t->actuator->adapter, &msg, 1);
	if (ret != 1) {
		t->focus_known = false;
		return ret < 0 ? ret : -EIO;
	}
	return 0;
}

static int imx486_focus_position(struct imx486 *t, unsigned int value, bool park)
{
	u8 bytes[] = { 0x03, value >> 8, value & 0xff };
	int ret;
	u64 begin = ktime_get_ns();
	if (!t->focus_initialized || value > FOCUS_MACRO ||
	    (!park && value < FOCUS_INFINITY))
		return -ERANGE;
	ret = imx486_focus_message(t, bytes, sizeof(bytes));
	if (!ret) {
		t->focus_position = value;
		t->focus_known = true;
	}
	if (!park)
		dev_info(&t->client->dev,
			 "focus command: dac=%u streaming=%d ret=%d start_ns=%llu end_ns=%llu optical_settle_unmeasured=1\n",
			 value, t->streaming, ret, begin, ktime_get_ns());
	return ret;
}

static int imx486_focus_init(struct imx486 *t)
{
	static const u8 table[][2] = {
		{ 0xed, 0xab }, { 0x02, 0x01 }, { 0x02, 0x00 },
		{ 0x06, 0x84 }, { 0x07, 0x01 }, { 0x08, 0x44 },
	};
	unsigned int i;
	int ret;
	u8 bytes[2];
	lockdep_assert_held(t->ctrl_handler.lock);
	for (i = 0; i < ARRAY_SIZE(table); i++) {
		memcpy(bytes, table[i], sizeof(bytes));
		ret = imx486_focus_message(t, bytes, sizeof(bytes));
		if (ret)
			return ret;
		if (i == 2)
			usleep_range(1000, 1200);
	}
	t->focus_initialized = true;
	ret = imx486_focus_position(t, t->focus->val, false);
	if (!ret)
		usleep_range(30000, 31000); /* Initial setup only, before STREAMON. */
	return ret;
}

static int imx486_focus_park(struct imx486 *t)
{
	unsigned int value, decrement, steps = 0;
	int ret = 0;
	if (!t->focus_initialized)
		return 0; /* ID-only probe has never touched the actuator. */
	if (!t->focus_known) {
		ret = -ENODATA;
		goto done;
	}
	value = t->focus_position;
	while (value) {
		if (value > 140) decrement = 140;
		else if (value > 100) decrement = 100;
		else if (value > 60) decrement = 60;
		else decrement = min_t(unsigned int, value, 20);
		value -= decrement;
		if (++steps > DIV_ROUND_UP(FOCUS_MACRO, 20)) {
			ret = -EOVERFLOW;
			break;
		}
		ret = imx486_focus_position(t, value, true);
		if (ret)
			break;
		usleep_range(8000, 8200);
		usleep_range(10000, 12000);
	}
done:
	dev_info(&t->client->dev, "focus park: ret=%d steps=%u known=%d dac=%u\n",
		 ret, steps, t->focus_known, t->focus_position);
	t->focus_initialized = false;
	t->focus_known = false;
	return ret;
}

static int imx486_power_on(struct device *dev)
{
	struct imx486 *t = to_imx486(dev_get_drvdata(dev));
	unsigned int i;
	int ret, unwind;
	bool did;

	if (t->poisoned)
		return -EIO;
	if (t->power_module_ref)
		return -EBUSY;
	/* Prevent normal module removal before cleanup, including partial setup. */
	if (!try_module_get(THIS_MODULE))
		return -ENODEV;
	t->power_module_ref = true;
	cleanup_error = 0;
	ret = acquire(t);
	if (ret)
		goto unwind;

	for (i = 0; i < ARRAY_SIZE(imx_up); i++) {
		ret = do_step(t, &imx_up[i], &did);
		if (ret) {
			dev_err(dev, "power-up step %u failed: %d\n", i, ret);
			goto unwind;
		}
	}
	resources_held = GENMASK(5, 0);
	return 0;

unwind:
	last_error = ret;
	unwind = imx486_release_power(t);
	if (unwind)
		dev_err(dev, "power-up failure %d also had cleanup error %d\n", ret, unwind);
	return ret;
}

static int imx486_power_off(struct device *dev)
{
	struct imx486 *t = to_imx486(dev_get_drvdata(dev));

	if (t->poisoned)
		return cleanup_error ? cleanup_error : -EIO;
	if (!t->power_module_ref)
		return 0;
	/* Always release power even when actuator parking failed. Report both. */
	{
		int park_ret = imx486_focus_park(t);
		int power_ret = imx486_release_power(t);
		if (park_ret) {
			last_error = park_ret;
			faulted = true;
			t->image_control_error = park_ret;
		}
		return power_ret ? power_ret : park_ret;
	}
}

static int imx486_identify(struct imx486 *imx486)
{
	u64 id;
	int ret;

	ret = cci_read(imx486->regmap, IMX486_REG_CHIP_ID, &id, NULL);
	if (ret)
		return ret;
	if (id != IMX486_CHIP_ID) {
		dev_err(&imx486->client->dev, "chip ID mismatch: 0x%04llx\n", id);
		return -ENODEV;
	}
	return 0;
}

/*
 * 0x0104=1/0 is the factory group-on/off pair; 0x0202 and 0x0204 are the factory
 * exposure/gain addresses. A live request always writes both values, including
 * restoration to exposure=2660/gain=0. Only STREAMON immediately after loading
 * the complete factory table may skip that already-established default pair.
 * Limits come from the pinned GPL donor, narrowed to the unchanged mode-2
 * frame length. Raw analogue-gain codes are not ISO values.
 *
 * sd.state_lock == ctrl_handler.lock serializes STREAMON/OFF and clustered
 * S_EXT_CTRLS. STREAMON owns the runtime-PM reference until STREAMOFF finishes;
 * the shared lock therefore prevents a live callback racing power-down. The
 * idle callback performs no I2C and this helper takes no extra PM reference.
 * A failed transfer may still have reached hardware: always attempt the hold
 * release independently of the accumulated error. Do not retry any transfer.
 * Register readback verifies programming, NOT the first affected frame. Frame
 * application delay must be measured from captured buffers in the live test.
 */
static int imx486_apply_image_controls(struct imx486 *imx486,
				      bool factory_defaults_loaded)
{
	const struct imx486_mode *mode = imx486->mode;
	struct device *dev = &imx486->client->dev;
	u32 exposure = imx486->exposure->val;
	u32 gain = imx486->analogue_gain->val;
	u64 read_exposure = 0, read_gain = 0, hold = 0;
	u64 line_length = 0, frame_length = 0;
	u64 started_ns;
	unsigned long xclk;
	int ret = 0, release_ret;

	lockdep_assert_held(imx486->ctrl_handler.lock);
	if (exposure < IMX486_EXPOSURE_MIN || exposure > (mode->frame_length - IMX486_EXPOSURE_MARGIN) ||
	    gain > IMX486_ANALOGUE_GAIN_MAX)
		return -ERANGE;
	if (!imx486->power_module_ref || !imx486->clock_enabled)
		return -EIO;
	/* Preserve every successful factory-default transfer, including its order. */
	if (factory_defaults_loaded && exposure == (mode->frame_length - IMX486_EXPOSURE_MARGIN) &&
	    gain == IMX486_ANALOGUE_GAIN_DEFAULT)
		return 0;

	started_ns = ktime_get_ns();
	cci_write(imx486->regmap, IMX486_REG_GROUP_HOLD, 1, &ret);
	cci_write(imx486->regmap, IMX486_REG_EXPOSURE, exposure, &ret);
	cci_write(imx486->regmap, IMX486_REG_ANALOGUE_GAIN, gain, &ret);
	release_ret = cci_write(imx486->regmap, IMX486_REG_GROUP_HOLD, 0, NULL);
	if (release_ret) {
		dev_err(dev, "image-control group release failed: %d\n", release_ret);
		if (!ret)
			ret = release_ret;
	}
	if (ret)
		return ret;

	/* No direct I2C tool or cached G_CTRL is used for these register readbacks. */
	cci_read(imx486->regmap, IMX486_REG_GROUP_HOLD, &hold, &ret);
	cci_read(imx486->regmap, IMX486_REG_EXPOSURE, &read_exposure, &ret);
	cci_read(imx486->regmap, IMX486_REG_ANALOGUE_GAIN, &read_gain, &ret);
	cci_read(imx486->regmap, IMX486_REG_LINE_LENGTH, &line_length, &ret);
	cci_read(imx486->regmap, IMX486_REG_FRAME_LENGTH, &frame_length, &ret);
	if (ret)
		return ret;
	xclk = clk_get_rate(imx486->xclk);
	if (hold != 0 || read_exposure != exposure || read_gain != gain ||
	    line_length != mode->line_length || frame_length != mode->frame_length ||
	    xclk != XCLK_RATE)
		return -EIO;
	if (imx486->streaming) {
		if (trace_controls)
			dev_info(dev, "live controls programmed: exposure_lines=%u analogue_gain_code=%u group_hold=%llu line_length=%llu frame_length=%llu xclk_hz=%lu start_monotonic_ns=%llu end_monotonic_ns=%llu frame_effect_unmeasured=1\n",
				 exposure, gain, hold, line_length, frame_length, xclk,
				 started_ns, ktime_get_ns());
	} else {
		dev_info(dev, "controls verified: exposure_lines=%u analogue_gain_code=%u line_length=%llu frame_length=%llu xclk_hz=%lu\n",
			 exposure, gain, line_length, frame_length, xclk);
	}
	return 0;
}

/*
 * V4L2 presents the candidate values of both clustered controls together. A
 * single S_EXT_CTRLS carrying exposure+gain results in one group-hold update.
 * Separate userspace ioctls remain separate transactions. No sensor wakeup is
 * needed while idle: the accepted values are cached for the next STREAMON.
 */
static int imx486_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct imx486 *imx486 =
		container_of(ctrl->handler, struct imx486, ctrl_handler);
	int ret;

	lockdep_assert_held(imx486->ctrl_handler.lock);
	switch (ctrl->id) {
	case V4L2_CID_FOCUS_ABSOLUTE:
	case V4L2_CID_EXPOSURE:
	case V4L2_CID_ANALOGUE_GAIN:
		break;
	default:
		return -EINVAL;
	}
	if (imx486->poisoned)
		return cleanup_error ? cleanup_error : -EIO;
	if (imx486->image_control_error)
		return imx486->image_control_error;
	if (!imx486->streaming)
		return 0;
	if (ctrl->id == V4L2_CID_FOCUS_ABSOLUTE)
		ret = imx486_focus_position(imx486, ctrl->val, false);
	else
		ret = imx486_apply_image_controls(imx486, false);
	if (ret) {
		/* Hardware/cache agreement is unknown. Block reuse, allow cleanup. */
		imx486->image_control_error = ret;
		last_error = ret;
		faulted = true;
		dev_err(&imx486->client->dev,
			"live image-control failure: %d; new controls/STREAMON blocked, STREAMOFF required\n",
			ret);
	}
	return ret;
}

static const struct v4l2_ctrl_ops imx486_ctrl_ops = {
	.s_ctrl = imx486_set_ctrl,
};

static int imx486_start_streaming(struct imx486 *imx486)
{
	const struct imx486_mode *mode = imx486->mode;
	int ret = 0;

	/* Hardware reset/power sequence established standby. Preserve stock order. */
	cci_multi_reg_write(imx486->regmap, daisy_initialization_0,
			    ARRAY_SIZE(daisy_initialization_0), &ret);
	cci_multi_reg_write(imx486->regmap, daisy_initialization_1,
			    ARRAY_SIZE(daisy_initialization_1), &ret);
	cci_multi_reg_write(imx486->regmap, mode->registers, mode->register_count, &ret);
	if (ret)
		return ret;
	{
		u64 value;
		cci_read(imx486->regmap, CCI_REG16(0x034c), &value, &ret);
		if (ret || value != mode->width)
			return ret ? ret : -EIO;
		cci_read(imx486->regmap, CCI_REG16(0x034e), &value, &ret);
		if (ret || value != mode->height)
			return ret ? ret : -EIO;
		cci_read(imx486->regmap, CCI_REG16(0x0306), &value, &ret);
		if (ret || value != mode->vt_pll)
			return ret ? ret : -EIO;
		cci_read(imx486->regmap, CCI_REG16(0x030e), &value, &ret);
		if (ret || value != mode->op_pll)
			return ret ? ret : -EIO;
	}
	dev_info(&imx486->client->dev, "mode programmed: %ux%u pixel_rate=%lld link=%lld\n", mode->width, mode->height, mode->pixel_rate, imx486_link_freqs[mode->link_index]);
	ret = imx486_apply_image_controls(imx486, true);
	if (ret)
		return ret;
	ret = imx486_focus_init(imx486);
	if (ret)
		return ret;
	cci_write(imx486->regmap, IMX486_REG_MODE_SELECT, 1, &ret);
	return ret;
}

static int imx486_stop_streaming(struct imx486 *imx486)
{
	return cci_write(imx486->regmap, IMX486_REG_MODE_SELECT, 0, NULL);
}

static int imx486_set_stream(struct v4l2_subdev *sd, int enable)
{
	struct imx486 *imx486 = to_imx486(sd);
	struct device *dev = &imx486->client->dev;
	struct v4l2_subdev_state *state;
	int ret = 0, stop_ret, pm_ret;

	enable = !!enable;
	state = v4l2_subdev_lock_and_get_active_state(sd);
	if (imx486->poisoned) {
		ret = cleanup_error ? cleanup_error : -EIO;
		goto unlock;
	}
	/* A live-control fault never bypasses the normal STREAMOFF power cleanup. */
	if (enable && imx486->image_control_error) {
		ret = imx486->image_control_error;
		goto unlock;
	}
	/* Repeated on/off requests must not change runtime-PM reference counts. */
	if (enable == imx486->streaming)
		goto unlock;

	if (enable) {
		ret = pm_runtime_resume_and_get(dev);
		if (ret < 0)
			goto unlock;
		ret = imx486_start_streaming(imx486);
		if (ret) {
			/* Even a failed stream-on transfer may have reached the sensor. */
			stop_ret = imx486_stop_streaming(imx486);
			if (stop_ret)
				dev_err(dev, "start error %d; standby write also failed: %d\n",
					ret, stop_ret);
			pm_ret = pm_runtime_put_sync_suspend(dev);
			if (pm_ret < 0)
				dev_err(dev, "start error %d; power cleanup failed: %d\n", ret, pm_ret);
			goto unlock;
		}
		imx486->streaming = true;
		active_stream = true;
	} else {
		ret = imx486_stop_streaming(imx486);
		imx486->streaming = false;
		active_stream = false;
		/* Always power down/reset, even if the standby I2C write failed. */
		pm_ret = pm_runtime_put_sync_suspend(dev);
		if (pm_ret < 0) {
			dev_err(dev, "stream-off power cleanup failed: %d\n", pm_ret);
			if (!ret)
				ret = pm_ret;
		}
	}
unlock:
	if (ret)
		last_error = ret;
	v4l2_subdev_unlock_state(state);
	return ret;
}

/* Mode changes are accepted only while the sensor is stopped. */
static void imx486_fill_format(struct v4l2_mbus_framefmt *fmt,
                               const struct imx486_mode *mode)
{
 fmt->width=mode->width; fmt->height=mode->height;
 fmt->code=MEDIA_BUS_FMT_SRGGB10_1X10; fmt->field=V4L2_FIELD_NONE;
 fmt->colorspace=V4L2_COLORSPACE_RAW; fmt->ycbcr_enc=V4L2_YCBCR_ENC_DEFAULT;
 fmt->quantization=V4L2_QUANTIZATION_FULL_RANGE; fmt->xfer_func=V4L2_XFER_FUNC_NONE;
}
static int imx486_init_state(struct v4l2_subdev *sd, struct v4l2_subdev_state *state)
{
 imx486_fill_format(v4l2_subdev_state_get_format(state,0),&modes[0]);
 *v4l2_subdev_state_get_crop(state,0)=(struct v4l2_rect){0,0,IMX486_NATIVE_WIDTH,IMX486_NATIVE_HEIGHT};
 return 0;
}
static int imx486_enum_mbus_code(struct v4l2_subdev *sd,struct v4l2_subdev_state *state,struct v4l2_subdev_mbus_code_enum *code)
{
 if(code->pad || code->index)return -EINVAL;
 code->code=MEDIA_BUS_FMT_SRGGB10_1X10;return 0;
}
static int imx486_enum_frame_size(struct v4l2_subdev *sd,struct v4l2_subdev_state *state,struct v4l2_subdev_frame_size_enum *fse)
{
 if(fse->pad || fse->index>=2 || fse->code!=MEDIA_BUS_FMT_SRGGB10_1X10)return -EINVAL;
 fse->min_width=fse->max_width=modes[fse->index].width;
 fse->min_height=fse->max_height=modes[fse->index].height;return 0;
}
static int imx486_set_pad_format(struct v4l2_subdev *sd,struct v4l2_subdev_state *state,struct v4l2_subdev_format *fmt)
{
 struct imx486 *imx486=to_imx486(sd);
 const struct imx486_mode *mode=pick_mode(fmt->format.width,fmt->format.height,imx486->fast_video);
 int ret=0;
 if(fmt->pad)return -EINVAL;
 if(fmt->which==V4L2_SUBDEV_FORMAT_ACTIVE && imx486->streaming)return -EBUSY;
 imx486_fill_format(&fmt->format,mode);
 if(fmt->which==V4L2_SUBDEV_FORMAT_ACTIVE){
  imx486->mode=mode;
  ret=__v4l2_ctrl_s_ctrl(imx486->link_freq,mode->link_index);
  if(!ret)ret=__v4l2_ctrl_s_ctrl_int64(imx486->pixel_rate,mode->pixel_rate);
  if(!ret)ret=__v4l2_ctrl_modify_range(imx486->hblank,mode->line_length-mode->width,mode->line_length-mode->width,1,mode->line_length-mode->width);
  if(!ret)ret=__v4l2_ctrl_modify_range(imx486->vblank,mode->frame_length-mode->height,mode->frame_length-mode->height,1,mode->frame_length-mode->height);
  if(!ret)ret=__v4l2_ctrl_modify_range(imx486->exposure,IMX486_EXPOSURE_MIN,mode->frame_length-IMX486_EXPOSURE_MARGIN,1,mode->frame_length-IMX486_EXPOSURE_MARGIN);
  if(ret)return ret;
 }
 *v4l2_subdev_state_get_format(state,0)=fmt->format;return 0;
}
static int imx486_get_selection(struct v4l2_subdev *sd,struct v4l2_subdev_state *state,struct v4l2_subdev_selection *sel)
{
 if(sel->pad)return -EINVAL;
 switch(sel->target){
 case V4L2_SEL_TGT_CROP:case V4L2_SEL_TGT_NATIVE_SIZE:case V4L2_SEL_TGT_CROP_DEFAULT:case V4L2_SEL_TGT_CROP_BOUNDS:
  sel->r=(struct v4l2_rect){0,0,IMX486_NATIVE_WIDTH,IMX486_NATIVE_HEIGHT};return 0;
 default:return -EINVAL;
 }
}
static int imx486_get_frame_interval(struct v4l2_subdev *sd,struct v4l2_subdev_state *state,struct v4l2_subdev_frame_interval *fi)
{
 struct imx486 *imx486=to_imx486(sd);
 struct v4l2_mbus_framefmt *fmt=v4l2_subdev_state_get_format(state,0);
 const struct imx486_mode *mode=pick_mode(fmt->width,fmt->height,imx486->fast_video);
 if(fi->pad || fi->stream)return -EINVAL;
 fi->interval.numerator=mode->line_length*mode->frame_length;fi->interval.denominator=mode->pixel_rate;return 0;
}
/* No PLL or timing changes while streaming. Userspace must stop first. */
static int imx486_set_frame_interval(struct v4l2_subdev *sd,struct v4l2_subdev_state *state,struct v4l2_subdev_frame_interval *fi)
{
 struct imx486 *imx486=to_imx486(sd);
 struct v4l2_subdev_format fmt={.pad=0,.which=V4L2_SUBDEV_FORMAT_ACTIVE};
 bool old=imx486->fast_video;int ret;u64 fps;
 if(fi->pad || fi->stream || fi->which!=V4L2_SUBDEV_FORMAT_ACTIVE || !fi->interval.numerator)return -EINVAL;
 if(imx486->streaming)return -EBUSY;
 fps=DIV_ROUND_CLOSEST_ULL(fi->interval.denominator,fi->interval.numerator);
 if(fps!=30 && fps!=60)return -EINVAL;
 fmt.format=*v4l2_subdev_state_get_format(state,0);
 if(fps==60 && fmt.format.width>2016)return -EINVAL;
 imx486->fast_video=fps==60;
 ret=imx486_set_pad_format(sd,state,&fmt);
 if(ret){imx486->fast_video=old;return ret;}
 return imx486_get_frame_interval(sd,state,fi);
}
static int imx486_enum_frame_interval(struct v4l2_subdev *sd,struct v4l2_subdev_state *state,struct v4l2_subdev_frame_interval_enum *fie)
{
 const struct imx486_mode *mode=pick_mode(fie->width,fie->height,fie->index==1);
 if(fie->pad || fie->stream || fie->index>1 || (mode==&modes[1] && fie->index) || fie->code!=MEDIA_BUS_FMT_SRGGB10_1X10 || fie->width!=mode->width || fie->height!=mode->height)return -EINVAL;
 fie->interval.numerator=mode->line_length*mode->frame_length;fie->interval.denominator=mode->pixel_rate;return 0;
}
static const struct v4l2_subdev_video_ops imx486_video_ops = {
	.s_stream = imx486_set_stream,
};
static const struct v4l2_subdev_pad_ops imx486_pad_ops = {
	.enum_mbus_code = imx486_enum_mbus_code,
	.enum_frame_size = imx486_enum_frame_size,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = imx486_set_pad_format,
	.get_selection = imx486_get_selection,
	.get_frame_interval = imx486_get_frame_interval,
	.set_frame_interval = imx486_set_frame_interval,
	.enum_frame_interval = imx486_enum_frame_interval,
};
static const struct v4l2_subdev_ops imx486_subdev_ops = {
	.video = &imx486_video_ops,
	.pad = &imx486_pad_ops,
};
static const struct v4l2_subdev_internal_ops imx486_internal_ops = {
	.init_state = imx486_init_state,
};

static struct v4l2_ctrl *imx486_add_fixed_control(struct v4l2_ctrl_handler *handler,
				     u32 id, s64 value)
{
	struct v4l2_ctrl *ctrl;

	ctrl = v4l2_ctrl_new_std(handler, NULL, id, value, value, 1, value);
	if (ctrl)
		ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	return ctrl;
}

static int imx486_init_controls(struct imx486 *imx486)
{
	const struct imx486_mode *mode=imx486->mode;
	struct v4l2_ctrl_handler *handler = &imx486->ctrl_handler;
	struct v4l2_fwnode_device_properties props;
	struct v4l2_ctrl *ctrl;
	int ret;

	ret = v4l2_ctrl_handler_init(handler, 10);
	if (ret)
		return ret;
	ctrl = v4l2_ctrl_new_int_menu(handler, NULL, V4L2_CID_LINK_FREQ,
				    2, 0, imx486_link_freqs);
	imx486->link_freq=ctrl;
	if (ctrl)
		ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY;
 imx486->pixel_rate=v4l2_ctrl_new_std(handler,NULL,V4L2_CID_PIXEL_RATE,168000000,392000000,1,168000000);
 if(imx486->pixel_rate)imx486->pixel_rate->flags|=V4L2_CTRL_FLAG_READ_ONLY;
 imx486->hblank=imx486_add_fixed_control(handler,V4L2_CID_HBLANK,mode->line_length-mode->width);
 imx486->vblank=imx486_add_fixed_control(handler,V4L2_CID_VBLANK,mode->frame_length-mode->height);
 imx486->exposure=v4l2_ctrl_new_std(handler,&imx486_ctrl_ops,V4L2_CID_EXPOSURE,IMX486_EXPOSURE_MIN,mode->frame_length-IMX486_EXPOSURE_MARGIN,1,mode->frame_length-IMX486_EXPOSURE_MARGIN);
	imx486->analogue_gain = v4l2_ctrl_new_std(handler, &imx486_ctrl_ops,
			V4L2_CID_ANALOGUE_GAIN, 0, IMX486_ANALOGUE_GAIN_MAX,
			1, IMX486_ANALOGUE_GAIN_DEFAULT);
	imx486->focus = v4l2_ctrl_new_std(handler, &imx486_ctrl_ops,
			V4L2_CID_FOCUS_ABSOLUTE, FOCUS_INFINITY, FOCUS_MACRO,
			1, FOCUS_DEFAULT);
	imx486_add_fixed_control(handler, V4L2_CID_HFLIP, 0);
	imx486_add_fixed_control(handler, V4L2_CID_VFLIP, 0);
	/* Digital colour-channel defaults beyond GR are not established here. */
	if (handler->error) {
		ret = handler->error;
		goto free;
	}
	imx486->image_controls[0] = imx486->exposure;
	imx486->image_controls[1] = imx486->analogue_gain;
	v4l2_ctrl_cluster(ARRAY_SIZE(imx486->image_controls), imx486->image_controls);
	ret = v4l2_fwnode_device_parse(&imx486->client->dev, &props);
	if (ret)
		goto free;
	ret = v4l2_ctrl_new_fwnode_properties(handler, NULL, &props);
	if (ret)
		goto free;
	imx486->sd.ctrl_handler = handler;
	return 0;
free:
	v4l2_ctrl_handler_free(handler);
	return ret;
}

static int imx486_check_endpoint(struct device *dev)
{
	struct v4l2_fwnode_endpoint ep = { .bus_type = V4L2_MBUS_CSI2_DPHY };
	struct fwnode_handle *endpoint, *extra;
	int ret;

	endpoint = fwnode_graph_get_next_endpoint(dev_fwnode(dev), NULL);
	if (!endpoint)
		return -EINVAL;
	ret = v4l2_fwnode_endpoint_alloc_parse(endpoint, &ep);
	if (ret) {
		/* alloc_parse owns its partial-allocation failure cleanup. */
		fwnode_handle_put(endpoint);
		return ret;
	}
	/* Reject ambiguous extra endpoints; the iterator releases endpoint. */
	extra = fwnode_graph_get_next_endpoint(dev_fwnode(dev), endpoint);
	if (extra) {
		fwnode_handle_put(extra);
		if (!ret)
			ret = -EINVAL;
	}
	if (ret)
		goto free;
	if (ep.bus.mipi_csi2.num_data_lanes != 4 ||
	    ep.nr_of_link_frequencies != 3 ||
	    ep.link_frequencies[0] != 252000000 ||
	    ep.link_frequencies[1] != 498000000 ||
	    ep.link_frequencies[2] != 288000000)
		ret = -EINVAL;
	/* Lane positions belong to the separately reviewed Daisy CAMSS graph. */
free:
	v4l2_fwnode_endpoint_free(&ep);
	return ret;
}

static int imx486_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct imx486 *imx486;
	int ret, off_ret;

	/* Read-only board/resource validation precedes any GPIO or power change. */
	ret = validate_dt(client);
	if (ret)
		return dev_err_probe(dev, ret, "Daisy resource topology mismatch\n");
	ret = imx486_check_endpoint(dev);
	if (ret)
		return dev_err_probe(dev, ret, "need one 4-lane 252/498MHz D-PHY endpoint\n");
	imx486 = devm_kzalloc(dev, sizeof(*imx486), GFP_KERNEL);
	if (!imx486)
		return -ENOMEM;
	imx486->client = client;
	imx486->mode = &modes[0];
	imx486->regmap = devm_cci_regmap_init_i2c(client, 16);
	if (IS_ERR(imx486->regmap))
		return dev_err_probe(dev, PTR_ERR(imx486->regmap), "CCI regmap init failed\n");
	v4l2_i2c_subdev_init(&imx486->sd, client, &imx486_subdev_ops);

	/* Probe performs ID only, followed by immediate complete power release. */
	ret = imx486_power_on(dev);
	if (!ret) {
		ret = imx486_identify(imx486);
		off_ret = imx486_power_off(dev);
		if (!ret)
			ret = off_ret;
	}
	if (ret) {
		last_error = ret;
		if (imx486->power_module_ref) {
			/*
			 * Keep a failed-cleanup device bound, so devm/private state does
			 * not disappear underneath retained resources. No subdev is
			 * registered and PM stays disabled. Reboot is the recovery.
			 */
			imx486->poisoned = true;
			faulted = true;
			dev_err(dev, "ID probe failed %d with retained resources; diagnostic-only binding\n",
				ret);
			return 0;
		}
		return dev_err_probe(dev, ret, "ID probe or its cleanup failed\n");
	}

	/* Reserve the verified Ofilm actuator only after sensor ID/power cleanup. */
	imx486->actuator = devm_i2c_new_dummy_device(dev, client->adapter, FOCUS_ADDRESS);
	if (IS_ERR(imx486->actuator))
		return dev_err_probe(dev, PTR_ERR(imx486->actuator), "actuator address unavailable\n");
	ret = imx486_init_controls(imx486);
	if (ret)
		return ret;
	imx486->sd.internal_ops = &imx486_internal_ops;
	imx486->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	imx486->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	imx486->pad.flags = MEDIA_PAD_FL_SOURCE;
	ret = media_entity_pads_init(&imx486->sd.entity, 1, &imx486->pad);
	if (ret)
		goto free_controls;
	imx486->sd.state_lock = imx486->ctrl_handler.lock;
	ret = v4l2_subdev_init_finalize(&imx486->sd);
	if (ret)
		goto clean_entity;

	/* The successful probe has physically powered down before PM is enabled. */
	ret = pm_runtime_set_suspended(dev);
	if (ret)
		goto clean_subdev;
	pm_runtime_enable(dev);
	imx486->pm_enabled = true;
	ret = v4l2_async_register_subdev_sensor(&imx486->sd);
	if (ret) {
		pm_runtime_disable(dev);
		imx486->pm_enabled = false;
		goto clean_subdev;
	}
	imx486->registered = true;
	dev_info(dev, "dual factory modes registered: 2016x1508 and4032x3016 RAW10, no capture started\n");
	return 0;

clean_subdev:
	v4l2_subdev_cleanup(&imx486->sd);
clean_entity:
	media_entity_cleanup(&imx486->sd.entity);
free_controls:
	v4l2_ctrl_handler_free(&imx486->ctrl_handler);
	return ret;
}

static void imx486_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct imx486 *imx486 = to_imx486(sd);

	/*
	 * Normal rmmod cannot reach this while power_module_ref is held. Bind/
	 * unbind sysfs attributes are suppressed. Forced unloading is unsupported.
	 */
	if (imx486->registered)
		v4l2_async_unregister_subdev(sd);
	if (imx486->pm_enabled) {
		pm_runtime_disable(&client->dev);
		imx486->pm_enabled = false;
	}
	if (WARN_ON(imx486->power_module_ref || resources_held)) {
		dev_err(&client->dev, "unexpected device removal with retained resources\n");
		return;
	}
	if (imx486->registered) {
		v4l2_subdev_cleanup(sd);
		media_entity_cleanup(&sd->entity);
		v4l2_ctrl_handler_free(&imx486->ctrl_handler);
		imx486->registered = false;
	}
}

static const struct dev_pm_ops imx486_pm_ops = {
	SET_RUNTIME_PM_OPS(imx486_power_off, imx486_power_on, NULL)
};
static const struct of_device_id imx486_dt_ids[] = {
	{ .compatible = "xiaomi,daisy-imx486-capture" },
	{ }
};
/* Deliberately no MODULE_DEVICE_TABLE/autoload alias for this lab candidate. */
static struct i2c_driver imx486_i2c_driver = {
	.driver = {
		.name = DRIVER_NAME,
		.pm = &imx486_pm_ops,
		.of_match_table = imx486_dt_ids,
		.suppress_bind_attrs = true,
	},
	.probe = imx486_probe,
	.remove = imx486_remove,
};
module_i2c_driver(imx486_i2c_driver);

MODULE_AUTHOR("Gianluca Boiano");
MODULE_AUTHOR("Yeh, Andy");
MODULE_AUTHOR("Chiang, Alan");
MODULE_AUTHOR("Chen, Jason");
MODULE_AUTHOR("Daisy lab adaptation");
MODULE_DESCRIPTION("Daisy IMX486 RAW10 preview, full-resolution and 60 fps modes");
MODULE_LICENSE("GPL");
MODULE_VERSION("0.9-photo-video60-candidate");
