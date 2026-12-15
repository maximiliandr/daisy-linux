// SPDX-License-Identifier: GPL-2.0-only
/* Daisy DN2. Only a wake indication, never a credential or image.
 * Reuse the pinned detect-only setup and bus relinquish code. */
#include "contact_setup.h"
#include <linux/gpio/driver.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/pm_wakeup.h>
static DECLARE_WAIT_QUEUE_HEAD(changes);
static atomic_t hit = ATOMIC_INIT(0);
static struct gpio_device *bank;
static int irq = -1;
static bool fault;
static unsigned int cycles, contacts;
static int wake_rc, disarm_rc;
static struct wakeup_source *pulse_ws;
module_param(irq, int, 0400);
module_param(cycles, uint, 0400);
module_param(contacts, uint, 0400);
module_param(wake_rc, int, 0400);
module_param(disarm_rc, int, 0400);
module_param(fault, bool, 0400);

static irqreturn_t pulse(int n, void *owner)
{
    if (!atomic_xchg(&hit, 1)) {
        WRITE_ONCE(contacts, READ_ONCE(contacts) + 1);
        __pm_wakeup_event(pulse_ws, 2500);
        wake_up_interruptible_poll(&changes, EPOLLIN | EPOLLRDNORM);
    }
    return IRQ_HANDLED;
}
static __poll_t pending(struct file *file, poll_table *wait)
{
    poll_wait(file, &changes, wait);
    return atomic_read(&hit) ? EPOLLIN | EPOLLRDNORM : 0;
}
static void release_line(void)
{
    disarm_rc = disable_irq_wake(irq);
    if (disarm_rc) fault = true;
    free_irq(irq, &irq);
    gpio_device_put(bank);
    bank = NULL;
}
static int reserve_line(void)
{
    struct gpio_desc *desc;
    int rc = -EBUSY;
    bank = gpio_device_find_by_label("1000000.pinctrl");
    if (IS_ERR_OR_NULL(bank)) return -ENODEV;
    desc = gpio_device_get_desc(bank, 48);
    if (IS_ERR_OR_NULL(desc) || gpiod_get_direction(desc) != 1 ||
        gpiod_cansleep(desc) || gpiod_get_raw_value(desc) != 0) goto drop;
    irq = gpiod_to_irq(desc);
    if (irq <= 0) { rc = -ENXIO; goto drop; }
    rc = request_irq(irq, pulse, IRQF_TRIGGER_RISING, "daisy-contact", &irq);
    if (rc) goto drop;
    wake_rc = enable_irq_wake(irq);
    if (!wake_rc) return 0;
    rc = wake_rc;
    free_irq(irq, &irq);
drop:
    gpio_device_put(bank);
    bank = NULL;
    return rc;
}
static int contact_open(struct inode *inode, struct file *file)
{
    int rc;
    if ((file->f_flags & O_ACCMODE) != O_RDONLY || !uid_eq(current_euid(), GLOBAL_ROOT_UID))
        return -EPERM;
    if (atomic_cmpxchg(&used, 0, 1)) return -EBUSY;
    if (fault) { rc = -EIO; goto failed; }
    irq_before = irq_after = stop_rc = reopen_rc = status_rc = final_close = -ENODATA;
    started = duration_ms = stop_ok = completed = 0;
    atomic_set(&hit, 0);
    rc = reserve_line();
    if (rc) goto failed;
    rc = sensor_open();
    if (rc) goto release;
    ff.deadline_ns = ktime_get_ns() + 3000000000ULL;
    setup_rc = observe_detector();
    close_rc = lease_close();
    if (setup_rc || close_rc) {
        rc = setup_rc ? setup_rc : close_rc;
        if (!setup_rc) finish_detector();
        if (close_rc || (stop_rc != -ENODATA && stop_rc)) fault = true;
        goto release;
    }
    ++cycles;
    return nonseekable_open(inode, file);
release:
    release_line();
failed:
    atomic_set(&used, 0);
    return rc;
}
static int contact_close(struct inode *inode, struct file *file)
{
    release_line();
    finish_detector();
    if (!completed || !stop_ok || reopen_rc || stop_rc || status_rc || final_close)
        fault = true;
    atomic_set(&used, 0);
    return 0;
}
static const struct file_operations ops = {
    .owner = THIS_MODULE, .open = contact_open, .release = contact_close,
    .poll = pending, .llseek = noop_llseek,
};
static struct miscdevice detector = {
    .minor = MISC_DYNAMIC_MINOR, .name = "daisy-contact", .mode = 0600, .fops = &ops,
};
static int __init init_contact(void)
{
    int rc;
    if (!of_machine_is_compatible("xiaomi,daisy")) return -ENODEV;
    pulse_ws = wakeup_source_register(NULL, "daisy-contact");
    if (!pulse_ws) return -ENOMEM;
    rc = misc_register(&detector);
    if (rc) wakeup_source_unregister(pulse_ws);
    return rc;
}
static void __exit exit_contact(void)
{
    misc_deregister(&detector);
    wakeup_source_unregister(pulse_ws);
}
module_init(init_contact);
module_exit(exit_contact);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Daisy-only reusable DN2 contact wake event, no frames");
