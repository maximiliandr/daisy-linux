/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Hardware sequence adapted to a single Daisy lamp from QPNP downstream
 * (Copyright (c) 2014-2018 The Linux Foundation) and the vince torch work
 * (Copyright (c) 2026 Kostiantyn Andriiuk). See README.md.
 * The tested daisy-q-oss torch_0 code is the ceiling for all ten levels.
 * No strobe photography, second output or arbitrary writes.
 */
#ifndef DAISY_LIGHT_SEQUENCE_H
#define DAISY_LIGHT_SEQUENCE_H


static unsigned int fault, restored, bad_index;
static bool touched;
static const unsigned char idle_table[][2] = {
	{0,2},{1,0},{2,2},{3,1},{4,0x18},{5,1},
	{0x40,0x13},{0x41,0x4f},{0x42,0},{0x43,0},{0x44,0x0f},
	{0x46,0x60},{0x47,0},{0x48,0},{0x4a,3},{0x4b,3},
	{0x4c,0x20},{0x4f,0x40},{0x51,0x80},{0x52,0xa0},
	{0x54,0xad},{0x5a,0xe1},{0x5c,1},{0x5d,1},{0xe4,3},
};

static int check_value(unsigned int idx, unsigned int expected)
{
	unsigned int val;
	int rc = lamp_read(idx, &val);

	if (!rc && idx == 8)
		fault |= val;
	if (!rc && val == expected)
		return 0;
	if (!bad_index)
		bad_index = idx + 1;
	return rc ? rc : -EIO;
}

static int check_idle(void)
{
	unsigned int i;
	int rc = check_value(8, 0);

	if (rc)
		return rc;
	for (i = 0; i < sizeof(idle_table) / sizeof(idle_table[0]); i++) {
		rc = check_value(idle_table[i][0], idle_table[i][1]);
		if (rc)
			return rc;
	}
	return 0;
}

/* Only these six controls and the mode-write latch can be changed. */
static int change(unsigned int idx, unsigned int mask, unsigned int val)
{
	int rc = lamp_bits(idx, mask, val);

	if (rc)
		return rc;
	return check_value(idx, val);
}

static int torch_select(bool enable)
{
	int rc = lamp_latch();

	if (rc)
		return rc;
	return change(0xe4, 3, enable ? 0 : 3);
}

/* Attempt independent disable paths even on a readback or bus error.
 * Never restore the higher idle ceiling while an output might be on. */
static int park(void)
{
	int rc, strobe, enable;

	strobe = change(0x47, 0xc0, 0);
	pause_us(2160, 2300);
	rc = change(0x5c, 0x81, 1);
	rc |= change(0x42, 0x7f, 0);
	if (!strobe)
		rc |= torch_select(false);
	enable = change(0x46, 0xe0, 0x60);
	if (strobe || enable)
		return -EIO;
	if (!rc)
		rc = change(0x41, 0x7f, 0x4f);
	if (!rc)
		rc = check_idle();
	if (!rc)
		restored = 1;
	return rc;
}

static int finish_lamp(void)
{
	int rc = park();

	if (rc) {
		pause_us(1000, 1600);
		park();
	}
	return rc;
}

/* Daisy torch_0: qcom,current 120 mA; qcom,max-current 200 mA.
 * Xiaomi QPNP uses floor(request_mA * 15 / max_mA). Code 9 is a nominal
 * 125 mA at the 12.5 mA step. Do not use this for a camera flash. */
#define LAMP_REQUEST_MA 120U
#define LAMP_MAX_CODE (LAMP_REQUEST_MA * 15U / 200U)
#define LAMP_MAX_LEVEL (LAMP_MAX_CODE + 1U)
#define LAMP_STEP_UA 12500U

static int start_lamp(unsigned int level)
{
	int rc;

	if (!level || level > LAMP_MAX_LEVEL)
		return -ERANGE;
	rc = check_idle();
	if (rc)
		return rc;
	restored = 0;
	touched = true;
	/* Same sequence as the tested first activation at step 10. Program CH0
	 * before enabling the output. Leave all boot protection values alone. */
	rc = torch_select(true);
	if (!rc)
		rc = change(0x42, 0x7f, level - 1);
	if (!rc)
		rc = change(0x41, 0x7f, 0x0f);
	if (!rc)
		rc = change(0x46, 0xe0, 0x80);
	if (!rc)
		rc = change(0x5c, 0x81, 0x81);
	if (!rc)
		rc = check_value(8, 0);
	if (!rc)
		rc = change(0x47, 0xc0, 0x80);
	if (rc)
		finish_lamp();
	return rc;
}

static int verify_on(unsigned int level)
{
	int rc;

	if (!level || level > LAMP_MAX_LEVEL)
		return -ERANGE;
	rc = check_value(8, 0);
	if (!rc)
		rc = check_value(0x47, 0x80);
	if (!rc)
		rc = check_value(0x46, 0x80);
	if (!rc)
		rc = check_value(0x42, level - 1);
	if (!rc)
		rc = check_value(0xe4, 0);
	return rc;
}
/* PMI8950 will read back a new CH0 value while still emitting the previous
 * level. A fresh enable is required, as in Rafał Opiłowski's PR #3. Reuse
 * the checked Daisy off/on sequences with a verified idle state between
 * them. The caller holds gate and keeps the original on-time deadline. */
static int adjust_lamp(unsigned int old, unsigned int next)
{
	int rc;

	if (!next || next > LAMP_MAX_LEVEL)
		return -ERANGE;
	rc = verify_on(old);
	if (rc || old == next)
		return rc;
	rc = finish_lamp();
	if (!rc)
		rc = start_lamp(next);
	if (!rc)
		rc = verify_on(next);
	return rc;
}
#endif
