// SPDX-License-Identifier: GPL-2.0-only
/* Xiaomi Mi A2 Lite R9. Only CH0, never above the tested torch_0 code.
 * Standard LED brightness 0 turns it off, 1..10 select current levels. */
#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/leds.h>
#include <linux/mutex.h>
#include <linux/reboot.h>
#include <linux/suspend.h>
#include <linux/workqueue.h>
#include "board.h"

static int lamp_bits(unsigned int idx, unsigned int mask, unsigned int val)
{
	return regmap_update_bits(pm_map, FL_BASE + idx, mask, val);
}
static int lamp_latch(void)
{
	return regmap_write(pm_map, FL_BASE + 0xd0, 0xa5);
}
#define pause_us(lo, hi) usleep_range(lo, hi)
#include "sequence.h"

/* Off by default. An explicit timeout is only for a bounded bench run. */
static unsigned int limit_ms;
module_param(limit_ms, uint, 0444);
MODULE_PARM_DESC(limit_ms, "Optional bench timeout in ms (0=manual, 200..30000=timed)");
static DEFINE_MUTEX(gate);
static bool ready, asleep, online, broken;
static unsigned int level;
static unsigned int starts, stops, expired, serial, polls, level_changes;
static int last_err;
static ktime_t since, deadline;
static s64 elapsed_ms;
static void watchdog(struct work_struct *work);
static DECLARE_DELAYED_WORK(tick, watchdog);

static void fail_lamp(int rc)
{
	if (!rc)
		return;
	broken = true;
	last_err = rc;
	pr_err_ratelimited("daisy_lamp: disabled after rc=%d offset=%d status=%u idle=%u\n",
			   rc, (int)bad_index - 1, fault, restored);
}

static int stop_locked(void)
{
	int rc = 0;

	if (online || (touched && !restored)) {
		rc = finish_lamp();
		if (online) {
			elapsed_ms = ktime_ms_delta(ktime_get_boottime(), since);
			stops++;
		}
		WRITE_ONCE(online, false);
		WRITE_ONCE(level, 0);
		fail_lamp(rc);
	}
	return rc;
}

static void arm_locked(void)
{
	s64 left = limit_ms ? ktime_ms_delta(deadline, ktime_get_boottime()) : 50;
	unsigned int ms = clamp_t(s64, left, 1, 50);

	mod_delayed_work(system_percpu_wq, &tick, msecs_to_jiffies(ms));
}

static void watchdog(struct work_struct *work)
{
	int rc;
	mutex_lock(&gate);
	if (!ready || !online)
		goto out;
	rc = verify_on(level);
	polls++;
	if (rc || asleep || (limit_ms && !ktime_before(ktime_get_boottime(), deadline))) {
		if (!rc && !asleep)
			expired++;
		serial++;
		stop_locked();
		fail_lamp(rc);
	} else {
		arm_locked();
	}
out:
	mutex_unlock(&gate);
}

static int set_lamp(struct led_classdev *cdev, enum led_brightness v)
{
	int rc = 0;

	mutex_lock(&gate);
	serial++;
	if (!v) {
		rc = stop_locked();
		goto out;
	}
	if (!ready || asleep || broken) {
		rc = broken ? -EIO : -EBUSY;
		goto out;
	}
	if ((unsigned int)v > LAMP_MAX_LEVEL) {
		rc = -EINVAL;
		goto out;
	}
	if (online) {
		if (level == v)
			goto out;
		rc = adjust_lamp(level, v);
		if (rc) {
			stop_locked();
			fail_lamp(rc);
		} else {
			level_changes++;
			WRITE_ONCE(level, v);
		}
		goto out;
	}
	since = ktime_get_boottime();
	if (limit_ms)
		deadline = ktime_add_ms(since, limit_ms);
	rc = start_lamp(v);
	if (rc) {
		fail_lamp(rc);
		goto out;
	}
	starts++;
	WRITE_ONCE(level, v);
	WRITE_ONCE(online, true);
	arm_locked();
out:
	mutex_unlock(&gate);
	return rc;
}

static enum led_brightness get_lamp(struct led_classdev *cdev)
{
	/* This kernel reads via brightness_show in task context with led_access
	 * held. The blocking worker takes gate only. Acknowledge its actual
	 * result instead of reporting the previous step to Phosh via logind.
	 * At registration led_init_core has not yet initialized this work. */
	if (smp_load_acquire(&ready))
		flush_work(&cdev->set_brightness_work);
	return READ_ONCE(level);
}

static struct led_classdev led = {
	.name = "daisy:white:torch",
	.max_brightness = LAMP_MAX_LEVEL,
	.brightness_set_blocking = set_lamp,
	.brightness_get = get_lamp,
};

static int report(char *buf, const struct kernel_param *kp)
{
	int rc;
	mutex_lock(&gate);
	rc = scnprintf(buf, PAGE_SIZE,
		"ready=%u on=%u asleep=%u blocked=%u rc=%d fault=%u offset=%d idle=%u serial=%u starts=%u stops=%u timeouts=%u polls=%u ms=%lld limit=%u ceiling_request_ma=%u max_code=%u level=%u nominal_ua=%u changes=%u\n",
		ready, online, asleep, broken, last_err, fault, (int)bad_index - 1,
		restored, serial, starts, stops, expired, polls,
		online ? ktime_ms_delta(ktime_get_boottime(), since) : elapsed_ms, limit_ms,
		LAMP_REQUEST_MA, LAMP_MAX_CODE, level, level * LAMP_STEP_UA, level_changes);
	mutex_unlock(&gate);
	return rc;
}
static const struct kernel_param_ops report_ops = { .get = report };
module_param_cb(status, &report_ops, NULL, 0444);

static void quiesce(bool permanent)
{
	mutex_lock(&gate);
	asleep = true;
	if (permanent)
		WRITE_ONCE(ready, false);
	stop_locked();
	mutex_unlock(&gate);
	cancel_delayed_work_sync(&tick);
}

static int on_pm(struct notifier_block *n, unsigned long action, void *data)
{
	switch (action) {
	case PM_SUSPEND_PREPARE:
	case PM_HIBERNATION_PREPARE:
	case PM_RESTORE_PREPARE:
		quiesce(false);
		break;
	case PM_POST_SUSPEND:
	case PM_POST_HIBERNATION:
	case PM_POST_RESTORE:
		mutex_lock(&gate);
		asleep = false;
		mutex_unlock(&gate);
		break;
	default:
		return NOTIFY_DONE;
	}
	return NOTIFY_OK;
}

static int on_shutdown(struct notifier_block *n, unsigned long action, void *data)
{
	quiesce(true);
	return NOTIFY_OK;
}

static struct notifier_block pm_nb = { .notifier_call = on_pm };
static struct notifier_block reboot_nb = { .notifier_call = on_shutdown };

static int __init daisy_lamp_init(void)
{
	int rc;

	if (limit_ms && (limit_ms < 200 || limit_ms > 30000))
		return -ERANGE;
	rc = find_controller();
	if (rc)
		return rc;
	rc = check_idle();
	if (rc)
		goto put;
	restored = 1;
	rc = register_pm_notifier(&pm_nb);
	if (rc)
		goto put;
	rc = register_reboot_notifier(&reboot_nb);
	if (rc)
		goto unpm;
	rc = led_classdev_register(controller, &led);
	if (rc)
		goto unboot;
	mutex_lock(&gate);
	smp_store_release(&ready, true);
	mutex_unlock(&gate);
	return 0;
unboot:
	unregister_reboot_notifier(&reboot_nb);
unpm:
	unregister_pm_notifier(&pm_nb);
put:
	drop_controller();
	return rc;
}

static void __exit daisy_lamp_exit(void)
{
	quiesce(true);
	led_classdev_unregister(&led);
	unregister_reboot_notifier(&reboot_nb);
	unregister_pm_notifier(&pm_nb);
	drop_controller();
}
module_init(daisy_lamp_init);
module_exit(daisy_lamp_exit);
MODULE_DESCRIPTION("Daisy R9 PMI8950 single-channel torch (10 levels, OEM ceiling)");
MODULE_LICENSE("GPL");
