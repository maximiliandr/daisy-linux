/* SPDX-License-Identifier: GPL-2.0-only */
/* Fixed startup values derived from QDLMIXM IMX486 Ofilm and both OV5675
 * modules. Rear blue is the previously tested trim (278), not the untrimmed
 * 3A preset. Common data at 0x2878, gamma at 0x57d8. Only program DMI with
 * CAMIF stopped. Live gains are bounded outputs of the meter policy.
 */
#include "meter.h"

static struct photo_state light;

static void set_white(struct vfe_device *v, unsigned int red, unsigned int blue)
{
	vw(v, 0x518, red | (blue << 15));
	vw(v, 0x51c, DIV_ROUND_CLOSEST(16384U, red) |
	   (DIV_ROUND_CLOSEST(16384U, blue) << 15));
	vw(v, 0x580, 128U | (blue << 9) | (red << 18));
}

static void select_table(struct vfe_device *v, u32 index)
{
	vw(v, 0x910, 0x100 | index);
	vw(v, 0x914, 0);
}

/* Shadow lift in the existing 64-segment hardware gamma curve. Monotone,
 * endpoints unchanged. No additional pixel pass on CPU. Build all three
 * channel tables only while CAMIF is stopped. */
static unsigned int gamma_knee(unsigned int y)
{
	if (!fast && !secondary)
		return y;
	return y + DIV_ROUND_CLOSEST(3U*y*(256U-y)*(256U-y), 4U*256U*256U);
}

static void tone_start(struct vfe_device *v)
{
	/* 12-bit knees in sensor order R, Gr, Gb, B. */
	static const u16 knots[3][8] = {
		{254, 734, 1214, 1694, 2174, 2654, 3134, 3614},
		{256, 735, 1215, 1695, 2175, 2655, 3135, 3615},
		{255, 735, 1215, 1695, 2175, 2655, 3135, 3615},
	};
	static const u8 rear_order[] = {0, 0, 1, 1}; /* register order R, Gb, B, Gr */
	static const u8 ov_order[] = {0, 0, 2, 0};
	static const u8 ov_dmi[] = {0, 0, 0, 2};
	const u8 *order = small_sensor ? ov_order : rear_order;
	static const u16 sony_gamma[65] = {
		0, 13, 26, 40, 52, 63, 74, 84, 93, 102, 109, 117, 124,
		130, 136, 142, 147, 152, 157, 161, 165, 169, 173, 176, 180,
		183, 186, 189, 192, 194, 197, 200, 202, 204, 207, 209, 211,
		213, 215, 217, 219, 221, 222, 224, 226, 227, 229, 231, 232,
		234, 235, 237, 238, 240, 241, 242, 244, 245, 247, 248, 249,
		251, 252, 254, 256
	};
	static const u16 ov_gamma[65] = {
		0, 12, 25, 41, 58, 76, 90, 101, 110, 117, 125, 133, 141,
		147, 152, 157, 162, 166, 170, 174, 178, 182, 185, 188, 190,
		193, 196, 198, 200, 203, 205, 207, 209, 211, 213, 214, 216,
		217, 219, 220, 221, 223, 224, 226, 227, 229, 230, 232, 234,
		235, 236, 238, 239, 241, 242, 243, 245, 246, 247, 249, 250,
		251, 252, 254, 256
	};
	const u16 *gamma = small_sensor ? ov_gamma : sony_gamma;
	int i, ch;

	vw(v, 0x37c, 0);
	for (ch = 0; ch < 4; ch++) {
		const u16 *k = knots[order[ch]];

		for (i = 0; i < 4; i++)
			vw(v, 0x380 + 16 * ch + 4 * i, (k[2*i] << 16) | k[2*i+1]);
	}
	select_table(v, 1);
	for (i = 0; i < 9; i++)
		for (ch = 0; ch < 4; ch++) {
			const u16 *k = knots[small_sensor ? ov_dmi[ch] : (ch & 1)];
			u32 base = i ? k[i-1] - k[0] : 0;
			u32 slope = i ? 512 : 0;

			if (i == 8)
				slope = DIV_ROUND_CLOSEST((4095 - base)*512u,
							  (4095u - k[7]));
			vw(v, 0x91c, (slope << 12) | base);
		}
	select_table(v, 0);
	for (ch = 0; ch < 3; ch++) {
		select_table(v, 9 + 2 * ch);
		for (i = 0; i < 64; i++) {
			u32 a = gamma_knee(gamma[i]);
			u32 b = gamma_knee(gamma[i+1]);
			vw(v, 0x91c, a | ((b - a) << 8));
		}
		select_table(v, 0);
	}
	vw(v, 0x638, 0);
	set_white(v, light.red, light.blue);
}
