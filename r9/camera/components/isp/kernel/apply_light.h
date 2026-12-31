/* SPDX-License-Identifier: GPL-2.0-only */
/* Only called for the exact sensor modes verified by input_check(). */
static int send_light(struct input_path *path, const struct photo_state *old)
{
	struct v4l2_ctrl_handler *handler = path->sd[3]->ctrl_handler;
	struct v4l2_ctrl *exp = v4l2_ctrl_find(handler, V4L2_CID_EXPOSURE);
	struct v4l2_ctrl *gain = v4l2_ctrl_find(handler, V4L2_CID_ANALOGUE_GAIN);
	int rc = 0;

	if (!exp || !gain || light.exp < (secondary ? 48 : 16) ||
	    light.exp > (secondary ? 960 : small_sensor ? 1800 : SENSOR_LIMIT) ||
	    light.gain < (secondary ? 32 : small_sensor ? 128 : 0) ||
	    light.gain > (secondary ? 128 : small_sensor ? 1024 : (fast ? 480 : 448)))
		return -ERANGE;
	/* When trading exposure for gain, do the reducing change first. */
	if (light.gain < old->gain)
		rc = v4l2_ctrl_s_ctrl(gain, light.gain);
	if (!rc && light.exp != old->exp)
		rc = v4l2_ctrl_s_ctrl(exp, light.exp);
	if (!rc && light.gain > old->gain)
		rc = v4l2_ctrl_s_ctrl(gain, light.gain);
	if (!rc && (v4l2_ctrl_g_ctrl(exp) != light.exp ||
		    v4l2_ctrl_g_ctrl(gain) != light.gain))
		rc = -EIO;
	return rc;
}

/* Read both planes while the inactive pair is CPU owned. The next stage may
 * wait for I2C, so give the buffers back before changing any controls. */
struct light_observation {
	struct photo_state prev;
	struct photo_report report;
	unsigned int visible;
};

static void measure_planes(struct light_observation *o, const u8 *y, const u8 *uv,
			   u32 frame)
{
	bool freeze = !small_sensor && gate_af.scanning;

	o->prev = light;
	o->report = meter_next(&light, small_sensor, bars, freeze, frame, y, uv);
	o->visible = small_sensor ? 0 : af_visibility(y);
}

static int set_next_light(struct vfe_device *v, struct input_path *path, u8 *dst,
			  const struct light_observation *o)
{
	struct photo_state prev = o->prev;
	struct photo_report r = o->report;
	int rc;

	BUILD_BUG_ON(sizeof(r) != DAISY_METER_BYTES);
	if (r.flags & M_EXPOSURE) {
		rc = send_light(path, &prev);
		if (rc)
			return rc;
	}
	if (r.flags & M_WHITE) {
		if (light.red < 99 || light.red > 300 || light.blue < 99 || light.blue > 342)
			return -ERANGE;
		set_white(v, light.red, light.blue);
		vw(v, UPDATE, 1);
	}
	if (!small_sensor) {
		rc = guarded_search(path, o->visible, &r, target_count());
		if (rc)
			return rc;
	}
	memcpy(dst + USIZE + (stage >= 11 ? BF_BYTES : 0), &r, sizeof(r));
	return 0;
}
