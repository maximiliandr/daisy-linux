// SPDX-License-Identifier: GPL-2.0-only
/*
 * Continuous NV12 path for the open Daisy camera on one matched r8 build.
 * VFE0 only. No clock override, physical mapping, or user register
 * interface. CAMSS owns power and reset. The hardware must be idle.
 * See MiCode daisy-q-oss msm_isp40.c (testgen, camif, update_camif_state).
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of_platform.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/delay.h>
#include <linux/pm_runtime.h>
#include <linux/utsname.h>
#include "camss.h"

#define CHIP 0x10090000U
#define CAMSS_R8 "7.3.11-msm8953-daisy-rc1"
#define HWVER 0x000
#define MODCFG 0x018
#define CORE 0x01c
#define ACK 0x024
#define MASK0 0x028
#define MASK1 0x02c
#define CLR0 0x030
#define CLR1 0x034
#define IRQ0 0x038
#define IRQ1 0x03c
#define VIOL 0x048
#define BUSCFG 0x050
#define IOCFG 0x054
#define MASTER(n) (0x06c + 0x24 * (n))
#define CAMCMD 0x2f4
#define CAMCFG 0x2f8
#define STATUS_CAM 0x31c
#define UPDATE 0x378
#define TG_CMD 0x93c
#define CLOCK_EN_TG 0x974
#define TW 640U
#define TH 480U

/* No user-specified geometry, clocks or register programming. */
static unsigned int width = 640;
static bool front, secondary, fast;
#define small_sensor (front || secondary)
static unsigned int span;
module_param(width, uint, 0400);
module_param(front, bool, 0400);
module_param(secondary, bool, 0400);
module_param(fast, bool, 0400);
module_param(span, uint, 0400);
static unsigned int stage;
static const bool bars;
#define OW (width)
#define OH ((width / 4) * 3)
#define SENSOR_LIMIT (fast ? 935U : 2405U)
static char outcome[900];
module_param_string(result, outcome, sizeof(outcome), 0400);

static inline u32 vr(struct vfe_device *v, u32 off)
{
	return readl(v->base + off);
}

static inline void vw(struct vfe_device *v, u32 off, u32 value)
{
	writel(value, v->base + off);
}

static void ack_status(struct vfe_device *v, u32 a, u32 b)
{
	vw(v, CLR0, a);
	vw(v, CLR1, b);
	vw(v, ACK, 1);
}

static bool masters_idle(struct vfe_device *v)
{
	int i;

	for (i = 0; i < 7; i++)
		if (vr(v, MASTER(i)) & 1)
			return false;
	return true;
}

#include "rear.h"
#include "pipe.h"
#include "burst.h"

/* RDI-only r8 does not initialise a PIX video node. Consume PIX events
 * by polling while its dedicated IRQ is synchronously disabled. */
static int run_pix(struct vfe_device *v, struct input_path *rear)
{
	u32 a = 0, b = 0, x, y, errors = 0, last, seq = 0, done = 0;
	u32 mask0 = vr(v, MASK0), mask1 = vr(v, MASK1);
	u32 prev_clk = vr(v, CLOCK_EN_TG);
	ktime_t deadline;
	long reset;
	struct pixmem mem = {};
	struct device *d = v->camss->dev;
	int rc = 0, halt = -1;
	bool write_pix = stage >= 2;
	s64 first = 0, final = 0;
	u64 last_bf_clear_ns = 0;
	u32 goal = rear ? target_count() : 3;
	u32 outs = 0, ping, wm0, wm1;

	if (!masters_idle(v) || (vr(v, BUSCFG) & 1) || vr(v, MODCFG))
		return -EBUSY;
	if (write_pix) {
		rc = prep_pix(d, &mem);
		if (rc) {
			free_pix(d, &mem);
			return rc == -ERANGE && stage < 7 ? 0 : rc;
		}
	}
	disable_irq(v->irq);
	vw(v, MASK0, 0);
	vw(v, MASK1, 0);
	ack_status(v, ~0U, ~0U);
	if (rear) {
		vw(v, CORE, small_sensor ? 1 : 0); /* CAMIF, GRBG or RGGB */
		vw(v, 0x300, (INPUT_H << 16) | INPUT_W);
		vw(v, 0x304, INPUT_W - 1);
		vw(v, 0x308, INPUT_H - 1);
		vw(v, 0x314, ~0U);
		vw(v, 0x2e8, vr(v, 0x2e8) | 3);
	} else {
		vw(v, CLOCK_EN_TG, prev_clk | BIT(31));
		vw(v, CORE, BIT(16));                 /* internal testgen, RGGB */
		vw(v, 0x300, (TH << 16) | TW);
		vw(v, 0x304, TW - 1);
		vw(v, 0x308, TH - 1);
		vw(v, 0x314, ~0U);
		vw(v, 0x940, BIT(16) | 4);           /* RAW10, 4 frames */
		vw(v, 0x944, ((TH - 1) << 16) | (TW - 1));
		vw(v, 0x958, 256);
		vw(v, 0x95c, BIT(16) | 64);
		vw(v, 0x968, 0);                     /* eight colour bars */
		vw(v, 0x318, 0x140000);
	}
	if (write_pix)
		program_pix(v, &mem);
	vw(v, CAMCFG, write_pix ? BIT(6) : 0);
	vw(v, MASK0, write_pix ? 0x17 | FRAME_IRQ | (stage >= 9 ? BF_EVENT : 0) : 0x17);
	vw(v, MASK1, write_pix ? BUS_ERR : 0x81);
	vw(v, UPDATE, 1);
	if (!rear)
		vw(v, TG_CMD, 1);
	vw(v, CAMCMD, 4);
	vw(v, CAMCMD, 1);
	if (rear)
		rc = input_start(rear);
	/* Only detect a stalled device. No fixed recording time. */
	deadline = ktime_add_ms(ktime_get(), 1800);
	do {
		u64 before_poll;

		if (rc || (stage >= 7 && READ_ONCE(session.quit)))
			break;
		before_poll = stage >= 11 ? ktime_get_ns() : 0;
		x = vr(v, IRQ0);
		y = vr(v, IRQ1);
		/* A BF event could already be pending when we wake. Only
		 * a poll without that event gives a lower time bound. */
		if (stage >= 11) {
			if (x & BF_EVENT) {
				r8_bf_clear_ns = last_bf_clear_ns;
				last_bf_clear_ns = 0;
			} else
				last_bf_clear_ns = before_poll;
		}
		a |= x;
		b |= y;
		if (x & 1)
			seq++;
		if (x & 2)
			done++;
		if (x & BIT(25)) {
			if (!outs)
				first = ktime_get_ns();
			final = ktime_get_ns();
			deadline = ktime_add_ms(ktime_get(), 1200);
			outs++;
		}
		if (stage >= 9 && (x & BF_EVENT) && !(y & BUS_ERR))
			bf_collect(v, &mem);
		if (x || y)
			ack_status(v, x, y);
		if (stage >= 10) {
			if (outs > session.written+1 || focus.count > session.written+1)
				rc = -EPROTO;
			else if (outs == session.written+1 && focus.count == outs && !(y & BUS_ERR))
				rc = share_completed(v, &mem, rear, outs);
		} else if (stage >= 7 && (x & BIT(25)) && !(y & BUS_ERR)) {
			rc = share_completed(v, &mem, rear, outs);
		}
		if (rc || (y & BUS_ERR) || (stage >= 10 ? session.written >= goal :
					    (write_pix ? outs >= goal : done >= 4)))
			break;
		if (rear)
			usleep_range(850, 1300);
		else
			usleep_range(40, 85);
	} while (ktime_before(ktime_get(), deadline));
	if (!rc && session.written != goal && !READ_ONCE(session.quit))
		rc = -ETIMEDOUT;
	last = vr(v, STATUS_CAM);
	errors = vr(v, VIOL);
	ping = vr(v, 0x268);
	wm0 = vr(v, MASTER(0));
	wm1 = vr(v, MASTER(1));
	vw(v, MASK0, 0);
	vw(v, MASK1, 0);
	vw(v, CAMCMD, 6);
	if (rear)
		input_stop(rear);
	else
		vw(v, TG_CMD, 2);
	vw(v, CAMCFG, 0);
	if (write_pix) {
		halt = halt_pix(v);
		vw(v, MASK1, 0);
	}
	vw(v, CLOCK_EN_TG, prev_clk);
	ack_status(v, ~0U, ~0U);
	vr(v, IRQ0);
	reinit_completion(&v->reset_complete);
	vw(v, MASK0, BIT(31));
	enable_irq(v->irq);
	v->res->hw_ops->global_reset(v);
	reset = wait_for_completion_timeout(&v->reset_complete, msecs_to_jiffies(150));
	vw(v, MASK0, mask0);
	vw(v, MASK1, mask1);
	scnprintf(outcome, sizeof(outcome),
		  "stage=%u hw=%08x sof=%u eof=%u irq0=%08x irq1=%08x violation=%08x cam=%08x reset=%d idle=%d",
		  stage, vr(v, HWVER), seq, done, a, b, errors, last,
		  !!reset, masters_idle(v));
	if (write_pix) {
		int pos = strlen(outcome);

		scnprintf(outcome+pos, sizeof(outcome)-pos,
			  " outs=%u ping=%x wm=%x/%x halt=%d", outs,ping,wm0,wm1,halt);
		if (rear) {
			pos = strlen(outcome);
			scnprintf(outcome+pos, sizeof(outcome)-pos,
				  " path=%d stream=%d stop=%d span_us=%lld",
				  rear->started, rc, rear->stop_err,
				  div_s64(final - first, 1000));
		}
		if (!reset && !halt) {
			/* A device still owning memory must never see a freed buffer. */
			pr_err("Daisy VFE: no bus halt/reset, quarantining buffers until reboot\n");
			return -EIO;
		}
		examine_data(&mem, !rc && (!rear || (!rear->stop_err && (outs >= goal || READ_ONCE(session.quit)))) &&
			     reset && halt && !(b & BUS_ERR) && !errors &&
			     (outs || (a & 0x300) == 0x300));
		if (stage >= 11)
			guarded_result();
		if (stage >= 9 && !bf_finish(&mem))
			rc = -EIO;
		free_pix(d, &mem);
		if (stage >= 7) {
			pos = strlen(outcome);
			scnprintf(outcome+pos, sizeof(outcome)-pos,
				  " copied=%u lost=%u race=%u repeated=%u copy_us=%llu",
				  session.written, session.lost, session.race,
				  session.repeated, div_u64(session.busy, 1000));
			if (rc || !halt || !reset || !masters_idle(v) || rear->stop_err ||
			    errors || (b & BUS_ERR) || session.lost || session.race ||
			    session.repeated || !strstr(outcome, "guard_bad=0") ||
			    (outs > 2 && !strstr(outcome, "head=f tail=f")) ||
			    (!READ_ONCE(session.quit) && (outs != goal || session.written != goal)))
				return -EIO;
		}
	}
	return reset ? 0 : -EIO;
}

static int once(struct camss *cam)
{
	struct input_path path = {};
	struct vfe_device *v;
	struct v4l2_subdev *sd;
	int i, r;

	if (!cam || !cam->res || !cam->vfe || cam->res->version != CAMSS_8x53 ||
	    cam->res->vfe_num != 2 || !mutex_trylock(&cam->media_dev.graph_mutex))
		return -EBUSY;
	r = -EBUSY;
	for (i = 0; i < 2; i++) {
		v = &cam->vfe[i];
		if (v->camss != cam || v->id != i || v->res->line_num != 3 ||
		    !v->base || !v->irq || v->stream_count || v->power_count ||
		    v->enable_count || v->was_streaming)
			goto unlock;
	}
	v = &cam->vfe[secondary ? 1 : 0];
	sd = &v->line[0].subdev;
	if (v4l2_get_subdevdata(sd) != &v->line[0] || sd->entity.use_count)
		goto unlock;
	if (stage >= 5) {
		r = input_check(cam, &path);
		if (r)
			goto unlock;
	}
	r = v4l2_subdev_call(sd, core, s_power, 1);
	if (r)
		goto unlock;
	if (v->enable_count != 1 || v->power_count != 1) {
		r = -EIO; /* vfe_get already unwound the power request */
		goto unlock;
	}
	scnprintf(outcome, sizeof(outcome), "stage=%u hw=%08x idle=%d bus=%08x modules=%08x",
		  stage, vr(v, HWVER), masters_idle(v), vr(v, BUSCFG), vr(v, MODCFG));
	if (stage && vr(v, HWVER) == CHIP) {
		if (stage >= 5) {
			r = input_power(&path);
			if (!r)
				r = run_pix(v, &path);
			input_release(&path);
		} else
			r = run_pix(v, NULL);
	}
	v4l2_subdev_call(sd, core, s_power, 0);
unlock:
	mutex_unlock(&cam->media_dev.graph_mutex);
	return r;
}

static int capture_once(void)
{
	struct device_node *node;
	struct platform_device *pdev;
	struct resource *res;
	struct camss *cam;
	int r = -ENODEV;

	if (strcmp(utsname()->release, CAMSS_R8) ||
	    !of_machine_is_compatible("xiaomi,daisy"))
		return -EINVAL;
	node = of_find_compatible_node(NULL, NULL, "qcom,msm8953-camss");
	if (!node)
		return -ENODEV;
	pdev = of_find_device_by_node(node);
	of_node_put(node);
	if (!pdev)
		return -ENODEV;
	device_lock(&pdev->dev);
	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, secondary ? "vfe1" : "vfe0");
	if (!res || res->start != (secondary ? 0x1b14000 : 0x1b10000) || resource_size(res) < (stage >= 9 ? 0xbb8 : 0x980) ||
	    !pdev->dev.driver || strcmp(pdev->dev.driver->name, "qcom-camss") ||
	    !try_module_get(pdev->dev.driver->owner))
		goto put;
	cam = platform_get_drvdata(pdev);
	if (cam && cam->dev == &pdev->dev && pm_runtime_suspended(&pdev->dev))
		r = once(cam);
	module_put(pdev->dev.driver->owner);
put:
	device_unlock(&pdev->dev);
	put_device(&pdev->dev);
	scnprintf(outcome + strlen(outcome), sizeof(outcome) - strlen(outcome),
		  " width=%u fast=%d close=%d rc=%d", width, fast, READ_ONCE(session.quit), r);
	pr_info("Daisy camera VFE %s\n", outcome);
	return r;
}
static int __init probe_init(void)
{
	if (strcmp(utsname()->release, CAMSS_R8) ||
	    !of_machine_is_compatible("xiaomi,daisy"))
		return -ENODEV;
	if ((width != 640 && width != 1280 && width != 1920) ||
	    (front && secondary) || (small_sensor && (fast || width > 1280)) || (span && (span < 4 || span > 18000)))
		return -EINVAL;
	stage = small_sensor ? 8 : 13;
	return init_node();
}
static void __exit probe_exit(void)
{
	exit_node();
}
module_init(probe_init);
module_exit(probe_exit);
MODULE_DESCRIPTION("Daisy r8 VFE0 single session camera");
MODULE_LICENSE("GPL");
