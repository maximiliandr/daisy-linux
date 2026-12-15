// SPDX-License-Identifier: GPL-2.0-only
/* Temporary, fixed Daisy IMX486 endpoint frequency. No MMIO or sensor access.
 * The existing capture driver must be unbound for both apply and restore.
 * A self-reference prevents unloading until the original property is restored.
 */
#include <linux/module.h>
#include <linux/i2c.h>
#include <linux/of.h>
#include <linux/mutex.h>
#include <linux/slab.h>

#define SENSOR "/soc@0/cci@1b0c000/i2c-bus@0/camera-sensor@10"
#define ENDPOINT SENSOR "/port/endpoint"
static struct of_changeset changes;
static struct device_node *endpoint;
static struct property *property;
static bool applied, restored, faulted;
static DEFINE_MUTEX(profile_lock);
module_param(applied, bool, 0444);
module_param(restored, bool, 0444);
module_param(faulted, bool, 0444);

static int unbound_sensor(void)
{
	struct device_node *node = of_find_node_by_path(SENSOR);
	struct i2c_client *client;
	int ret;
	if (!node)
		return -ENODEV;
	client = of_find_i2c_device_by_node(node);
	of_node_put(node);
	if (!client)
		return -ENODEV;
	device_lock(&client->dev);
	ret = client->dev.driver ? -EBUSY : 0;
	device_unlock(&client->dev);
	put_device(&client->dev);
	return ret;
}

static bool frequency_is(u64 expected)
{
 u64 values[3];
 int count=expected==498000000 ? 3 : 1;
 return of_property_count_u64_elems(endpoint,"link-frequencies")==count &&
 !of_property_read_u64_array(endpoint,"link-frequencies",values,count) &&
 values[0]==252000000 && (count==1 || (values[1]==498000000 && values[2]==288000000));
}
static int restore_profile(const char *value, const struct kernel_param *kp)
{
	bool requested, release_pin = false;
	int ret;
	(void)kp;
	ret = kstrtobool(value, &requested);
	if (ret || !requested)
		return ret ? ret : -EINVAL;
	mutex_lock(&profile_lock);
	if (!applied) {
		ret = restored ? 0 : -ENODEV;
		goto out;
	}
	ret = unbound_sensor();
	if (ret)
		goto out;
	if (!frequency_is(498000000)) {
		ret = -ESTALE;
		goto out;
	}
	ret = of_changeset_revert(&changes);
	if (ret || !frequency_is(252000000)) {
		faulted = true;
		ret = ret ? ret : -EIO;
		goto out;
	}
	applied = false;
	restored = true;
	release_pin = true;
	pr_info("daisy_imx486_link_profile: restored exact 252MHz endpoint\n");
out:
	mutex_unlock(&profile_lock);
	if (release_pin)
		module_put(THIS_MODULE);
	return ret;
}
static const struct kernel_param_ops restore_ops = {
	.set = restore_profile,
	.get = param_get_bool,
};
module_param_cb(restore, &restore_ops, &restored, 0600);

static int __init profile_init(void)
{
	int ret;
	if (!of_machine_is_compatible("xiaomi,daisy"))
		return -ENODEV;
	ret = unbound_sensor();
	if (ret)
		return ret;
	endpoint = of_find_node_by_path(ENDPOINT);
	if (!endpoint || !frequency_is(252000000)) {
		ret = -EINVAL;
		goto put;
	}
	property = kzalloc(sizeof(*property), GFP_KERNEL);
	if (!property) {
		ret = -ENOMEM;
		goto put;
	}
	property->name = kstrdup("link-frequencies", GFP_KERNEL);
	property->value = kmalloc(3*sizeof(__be64), GFP_KERNEL);
	property->length = 3*sizeof(__be64);
	if (!property->name || !property->value) {
		ret = -ENOMEM;
		goto free_property;
	}
	((__be64 *)property->value)[0] = cpu_to_be64(252000000ULL);
	((__be64 *)property->value)[1] = cpu_to_be64(498000000ULL);
	((__be64 *)property->value)[2] = cpu_to_be64(288000000ULL);
	of_changeset_init(&changes);
	ret = of_changeset_update_property(&changes, endpoint, property);
	if (ret) {
		of_changeset_destroy(&changes);
		goto free_property;
	}
	ret = of_changeset_apply(&changes);
	if (ret) {
		of_changeset_destroy(&changes);
		/* OF may retain a published property in deadprops even on revert.
		 * Keep its heap-backed name/value valid for the remaining boot. */
		goto put;
	}
	applied = true;
	__module_get(THIS_MODULE);
	if (!frequency_is(498000000))
		faulted = true;
	pr_info("daisy_imx486_link_profile: temporary 252/498/288MHz endpoint; unload requires restore\n");
	return 0;
free_property:
	kfree(property->name);
	kfree(property->value);
	kfree(property);
put:
	of_node_put(endpoint);
	endpoint = NULL;
	return ret;
}

static void __exit profile_exit(void)
{
	/* Normal module unload is impossible while applied holds a reference. */
	if (WARN_ON(applied))
		return;
	of_changeset_destroy(&changes);
	of_node_put(endpoint);
	/* The replaced property remains in OF deadprops until reboot. */
}
module_init(profile_init);
module_exit(profile_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("Daisy lab");
MODULE_DESCRIPTION("Fixed temporary Daisy IMX486 endpoint profile with explicit restore");
MODULE_VERSION("0.4-photo-video60-profile");
