/* SPDX-License-Identifier: GPL-2.0-only */
/* One active sensor. ISPIF0 or ISPIF1's sink is
 * linked by media-ctl. Its source is NEVER connected to an RDI in this test.
 * No raw MMIO to ISPIF, CSID, CSIPHY or the sensor. */
#include <media/v4l2-ctrls.h>
#define INPUT_W (small_sensor ? 1296U : 2016U)
#define INPUT_H (small_sensor ? 972U : 1508U)
struct input_path {
	struct ispif_line *line;
	struct v4l2_subdev *sd[4];
	int npowered, started, stop_err;
	u8 vf;
	enum ispif_intf intf;
};

static bool correct_fmt(const struct v4l2_mbus_framefmt *fmt)
{
	return fmt && fmt->width == INPUT_W && fmt->height == INPUT_H &&
	       fmt->code == (small_sensor ? MEDIA_BUS_FMT_SGRBG10_1X10 : MEDIA_BUS_FMT_SRGGB10_1X10);
}

static int input_check(struct camss *c, struct input_path *p)
{
	struct ispif_line *line;
	struct v4l2_subdev *sensor;
	struct media_pad *pad;
	struct v4l2_subdev_state *state;
	bool valid;
	unsigned int id = secondary ? 1 : 0;
	unsigned int phy = secondary ? 1 : small_sensor ? 2 : 0;
	int i;

	if (!c->ispif || !c->ispif->line || c->ispif->line_num <= id ||
	    !c->csid || !c->csiphy || c->ispif->power_count ||
	    c->res->csiphy_num <= phy || c->res->csid_num <= id)
		return -ENODEV;
	line = &c->ispif->line[id];
	if (line->csid_id != id || line->id != id || line->ispif != c->ispif ||
	    media_pad_remote_pad_first(&line->pads[1]) ||
	    media_pad_remote_pad_first(&line->pads[0]) != &c->csid[id].pads[1] ||
	    media_pad_remote_pad_first(&c->csid[id].pads[0]) != &c->csiphy[phy].pads[1] ||
	    c->csid[id].phy.en_vc != 1 || c->csid[id].testgen.enabled ||
	    c->csid[id].phy.csiphy_id != phy || c->csiphy[phy].cfg.csid_id != id ||
	    !c->csiphy[phy].cfg.csi2 || c->csid[id].phy.lane_cnt != (small_sensor ? 2 : 4))
		return -ENOLINK;
	for (i = 0; i < 2; i++)
		if (!correct_fmt(&line->fmt[i]) || !correct_fmt(&c->csid[id].fmt[i]) ||
		    !correct_fmt(&c->csiphy[phy].fmt[i]))
			return -EINVAL;
	pad = media_pad_remote_pad_first(&c->csiphy[phy].pads[0]);
	if (!pad || pad->index || !is_media_entity_v4l2_subdev(pad->entity) ||
	    pad->entity->function != MEDIA_ENT_F_CAM_SENSOR ||
	    strcmp(pad->entity->name, secondary ? "daisy_s5k5e8 4-002d" : small_sensor ? "ov5675 4-0010" : "daisy_imx486_capture 3-0010"))
		return -ENODEV;
	sensor = media_entity_to_v4l2_subdev(pad->entity);
	p->sd[0] = &line->subdev;
	p->sd[1] = &c->csid[id].subdev;
	p->sd[2] = &c->csiphy[phy].subdev;
	p->sd[3] = sensor;
	for (i = 0; i < ARRAY_SIZE(p->sd); i++)
		if (p->sd[i]->entity.use_count || !v4l2_subdev_has_op(p->sd[i], video, s_stream))
			return -EBUSY;
	if (secondary) {
		struct v4l2_subdev_format fmt = { .which = V4L2_SUBDEV_FORMAT_ACTIVE };
		valid = !bars && !v4l2_subdev_call(sensor, pad, get_fmt, NULL, &fmt) &&
				correct_fmt(&fmt.format);
	} else if (small_sensor) {
		struct v4l2_subdev_format fmt = { .which = V4L2_SUBDEV_FORMAT_ACTIVE };
		struct v4l2_ctrl *test = v4l2_ctrl_find(sensor->ctrl_handler, V4L2_CID_TEST_PATTERN);

		/* This OV5675 driver keeps ACTIVE format in its own mutex. */
		valid = test && v4l2_ctrl_g_ctrl(test) == (bars ? 1 : 0) &&
			!v4l2_subdev_call(sensor, pad, get_fmt, NULL, &fmt) &&
			correct_fmt(&fmt.format);
	} else {
		state = v4l2_subdev_lock_and_get_active_state(sensor);
		if (!state)
			return -EINVAL;
		valid = correct_fmt(v4l2_subdev_state_get_format(state, 0));
		if (valid) {
			struct v4l2_subdev_frame_interval fi = {
				.which = V4L2_SUBDEV_FORMAT_ACTIVE,
			};

			/* The matched IMX486 uses ctrl_handler.lock as sd.state_lock.
			 * Do not call the locking control API in this section.
			 * Its pad getter reads only the already-locked state. */
			valid = !v4l2_subdev_call(sensor, pad, get_frame_interval,
						  state, &fi) &&
				fi.interval.numerator == (fast ? 3265568U : 5596320U) &&
				fi.interval.denominator == (fast ? 196000000U : 168000000U);
		}
		v4l2_subdev_unlock_state(state);
	}
	if (!valid)
		return -EINVAL;
	p->line = line;
	p->vf = line->vfe_id;
	p->intf = line->interface;
	return 0;
}

static int input_power(struct input_path *p)
{
	int i, r;

	p->line->vfe_id = secondary ? 1 : 0;
	p->line->interface = PIX0;
	for (i = 0; i < ARRAY_SIZE(p->sd); i++) {
		r = v4l2_subdev_call(p->sd[i], core, s_power, 1);
		if (r < 0 && r != -ENOIOCTLCMD)
			return r;
		p->npowered++;
	}
	return 0;
}

static void input_release(struct input_path *p)
{
	while (p->npowered) {
		struct v4l2_subdev *sd = p->sd[--p->npowered];

		v4l2_subdev_call(sd, core, s_power, 0);
	}
	p->line->vfe_id = p->vf;
	p->line->interface = p->intf;
}

static int input_start(struct input_path *p)
{
	int i, r;
	for (i = 0; i < ARRAY_SIZE(p->sd); i++) {
		r = v4l2_subdev_call(p->sd[i], video, s_stream, 1);
		if (r)
			return r;
		p->started++;
	}
	return 0;
}

static void input_stop(struct input_path *p)
{
	int i, r;
	for (i = 0; i < p->started; i++) {
		r = v4l2_subdev_call(p->sd[i], video, s_stream, 0);
		if (r && !p->stop_err)
			p->stop_err = r;
	}
}
