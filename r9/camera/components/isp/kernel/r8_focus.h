/* SPDX-License-Identifier: GPL-2.0-only */
/* Stages 11 and 12. Adapt r8's daisy_camera.cpp::measure search order to the
 * ISP42 Gr statistics. A deliberately fixed test, not a generic camera
 * driver. Normal integration should keep lens policy in userspace. */
/* First eligible BF sample is two frames before a position decision.
 * Allow three one-frame deferrals per position before aborting the scan. */
#define AF_NSTEP (fast ? 10u : 6u)
#define AF_MAX_STEP (AF_NSTEP + 3u)
static u64 r8_bf_clear_ns;

struct r8_selection {
	u16 positions[7]; /* five unique coarse positions + at most two fine */
	u16 lens, best;
	unsigned int used, index, moved, confirm_frame, start, step;
	u64 high, low, measured, last_move_ns;
	bool verify, ok, contrast;
};
static struct r8_selection r8af = {
	.positions = {393, 262, 328, 459, 524},
	.used = 5, .lens = 393, .best = 393, .start = 20, .step = 10,
};

static u64 focus_strength(unsigned int i)
{
	return (BF_AT(i)[1] & GENMASK_ULL(39, 0)) +
	       (BF_AT(i)[3] & GENMASK_ULL(39, 0));
}

static u64 r8_median(unsigned int end)
{
	u64 x = focus_strength(end-3), y = focus_strength(end-2), z = focus_strength(end-1);

	return x+y+z-min(x,min(y,z))-max(x,max(y,z));
}

/* Only access the already-bound, calibrated r8 sensor. */
static int r8_lens(struct input_path *rear, unsigned int value, unsigned int number)
{
	struct v4l2_ctrl *c;
	int rc;

	if (value < 262 || value > 524)
		return -ERANGE;
	c = v4l2_ctrl_find(rear->sd[3]->ctrl_handler, V4L2_CID_FOCUS_ABSOLUTE);
	if (!c || c->minimum != 262 || c->maximum != 524 || c->step != 1 ||
	    v4l2_ctrl_g_ctrl(c) != r8af.lens)
		return -ENODEV;
	if (value != r8af.lens) {
		rc = v4l2_ctrl_s_ctrl(c, value);
		if (rc || v4l2_ctrl_g_ctrl(c) != value)
			return rc ?: -EIO;
	}
	r8af.lens = value;
	r8af.moved = number;
	r8af.step = AF_NSTEP;
	r8af.last_move_ns = ktime_get_ns();
	return 0;
}

static int r8_update(struct input_path *rear, unsigned int number, bool *abort_scan)
{
	struct r8_selection *r = &r8af;
	u64 score;
	int d, value;

	if (!number || focus.count != number ||
	    focus.repeats || focus.torn || focus.unfilled)
		return -EPROTO;
	if (number < r->start || r->confirm_frame)
		return 0;
	if (number == r->start)
		return r8_lens(rear, r->positions[0], number);
	if (number == r->moved + r->step - 2 &&
	    r8_bf_clear_ns < r->last_move_ns + 120000000ULL) {
		/* Slide the whole three-frame window. At the bound use
		 * the normal AF abort path. Keep camera errors distinct. */
		if (r->step < AF_MAX_STEP)
			r->step++;
		else
			*abort_scan = true;
		return 0;
	}
	if (number != r->moved + r->step)
		return 0;
	score = r8_median(number);
	if (r->verify) {
		r->measured = score;
		r->confirm_frame = number;
		r->ok = r->contrast && 100*score > 75*r->high &&
			100*score < 135*r->high;
		return 0;
	}
	if (r->index >= r->used || r->positions[r->index] != r->lens)
		return -EPROTO;
	if (!r->index || score > r->high) {
		r->high = score;
		r->best = r->lens;
	}
	if (!r->index || score < r->low)
		r->low = score;
	r->index++;
	if (r->index == 5) {
		for (d = -16; d <= 16; d += 32) {
			value = (int)r->best + d;
			if (value >= 262 && value <= 524 && r->used < ARRAY_SIZE(r->positions))
				r->positions[r->used++] = value;
		}
	}
	if (r->index < r->used)
		return r8_lens(rear, r->positions[r->index], number);
	r->contrast = r->high && 100*(r->high-r->low) >= 4*r->high;
	r->verify = true;
	return r8_lens(rear, r->contrast ? r->best : 393, number);
}

