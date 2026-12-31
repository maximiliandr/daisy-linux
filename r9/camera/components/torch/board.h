/* SPDX-License-Identifier: GPL-2.0-only */
/* Xiaomi Daisy / Linux r8 only. Never acquire a second driver for an
 * existing flash child. The WL block is used only to find its parent. */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/regmap.h>
#include <linux/utsname.h>
#define DAISY_PM "/soc@0/spmi@200f000/pmic@3"
#define FL_BASE 0xd300
static struct device *controller;
static struct regmap *pm_map;

static int lamp_read(unsigned int idx, unsigned int *value)
{
	return regmap_read(pm_map, FL_BASE + idx, value);
}
static void drop_controller(void)
{
	if (controller)
		put_device(controller);
	controller = NULL;
	pm_map = NULL;
}
static int find_controller(void)
{
	struct device_node *node, *child;
	struct platform_device *wled;
	unsigned int val;
	int rc = -ENODEV;
	bool busy = false;

	if (!of_machine_is_compatible("xiaomi,daisy") ||
	    strcmp(utsname()->release, "7.3.11-msm8953-daisy-rc1"))
		return -ENODEV;
	node = of_find_node_by_path(DAISY_PM);
	if (!node || !of_device_is_compatible(node, "qcom,pmi8950"))
		goto out;
	for_each_available_child_of_node(node, child)
		if (!of_property_read_u32(child, "reg", &val) && val == FL_BASE)
			busy = true;
	if (busy) {
		rc = -EBUSY;
		goto out;
	}
	child = of_find_node_by_path(DAISY_PM "/leds@d800");
	wled = child ? of_find_device_by_node(child) : NULL;
	of_node_put(child);
	if (!wled)
		goto out;
	controller = get_device(wled->dev.parent);
	put_device(&wled->dev);
	if (!controller || controller->of_node != node ||
	    strcmp(dev_name(controller), "0-03"))
		goto out;
	pm_map = dev_get_regmap(controller, NULL);
	if (pm_map)
		rc = 0;
out:
	of_node_put(node);
	if (rc)
		drop_controller();
	return rc;
}
