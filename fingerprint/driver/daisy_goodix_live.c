// SPDX-License-Identifier: GPL-2.0-only
/* Daisy GF3258DN2 bounded repeatable capture, experimental v0.1.
 * One exclusive owner; no autoload, generic register I/O or OTP export.
 * Each capture stops and acknowledges the sensor before publishing a frame.
 * Synchronous SPI is never freed while active. Cancel is between transfers.
 */
#include <linux/clk.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/err.h>
#include <linux/init.h>
#include <linux/ioport.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pinctrl/consumer.h>
#include <linux/pm_opp.h>
#include <linux/slab.h>
#include <linux/spi/spi.h>
#include <linux/string.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/suspend.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include "daisy_goodix_abi.h"
static atomic_t cancel_capture=ATOMIC_INIT(0);
#include "live_protocol.h"
#include "controller_lease.h"
static DEFINE_MUTEX(lifecycle);
static DEFINE_MUTEX(state_lock);
static DECLARE_WAIT_QUEUE_HEAD(frame_wait);
static struct work_struct capture_work;
static bool opened, busy, ready, faulted, suspended;
static u32 sequence;
static struct dg_packet *packet;
static int close_status;

static void capture(struct work_struct *work)
{
 int rc;
 u64 start=ktime_get_ns();
 ff.messages=0;ff.polls=0;ff.otp_bytes=0;ff.frame_bytes=0;
 ff.cleanup=false;ff.started=false;ff.crc_ok=false;ff.stop_observed=false;
 ff.stop_command_rc=ff.stop_ack_rc=ff.stop_read_rc=0;
 ff.deadline_ns=start+5000000000ULL;
 rc=ff_protocol();
 mutex_lock(&state_lock);
 memset(packet,0,sizeof(*packet));
 packet->magic=cpu_to_le32(DG_MAGIC);packet->version=cpu_to_le32(1);
 packet->sequence=cpu_to_le32(sequence);packet->status=cpu_to_le32(rc);
 packet->timestamp_ns=cpu_to_le64(ktime_get_ns());
 packet->elapsed_ns=cpu_to_le64(ktime_get_ns()-start);
 packet->messages=cpu_to_le32(ff.messages);packet->hwid=cpu_to_le32(ff.hwid);
 if (!rc) {
  packet->length=cpu_to_le32(FF_FRAME);
  memcpy(packet->raw,ff.frame,FF_FRAME);
 }
 packet->flags=cpu_to_le32((ff.stop_observed?1:0)|(ff.crc_ok?2:0));
 if (ff.frame) memzero_explicit(ff.frame,FF_FRAME);
 if (ff.rx) memzero_explicit(ff.rx,FF_WIRE);
 if (rc && rc!=-ECANCELED) faulted=true;
 if (ff.mutated && !ff.stop_observed) faulted=true;
 busy=false;ready=true;
 mutex_unlock(&state_lock);
 wake_up_interruptible(&frame_wait);
}
static int dg_open(struct inode *inode,struct file *file)
{
 int rc;
 if (file->f_flags&O_PATH) return -EINVAL;
 mutex_lock(&lifecycle);
 if (opened || suspended) {rc=-EBUSY;goto out;}
 rc=sensor_open();if(rc)goto out;
 packet=kzalloc(sizeof(*packet),GFP_KERNEL);
 if(!packet){lease_close();rc=-ENOMEM;goto out;}
 opened=true;faulted=false;ready=false;busy=false;sequence=0;
 atomic_set(&cancel_capture,0);
 rc=nonseekable_open(inode,file);
out:
 mutex_unlock(&lifecycle);return rc;
}
static long dg_ioctl(struct file *file,unsigned int cmd,unsigned long arg)
{
 int rc=0;
 if (cmd==DG_CANCEL) {atomic_set(&cancel_capture,1);return 0;}
 if (cmd!=DG_CAPTURE) return -ENOTTY;
 mutex_lock(&lifecycle);mutex_lock(&state_lock);
 if(suspended || !lease.pdev)rc=-EHOSTDOWN;
 else if(faulted)rc=-EIO;
 else if(busy || ready)rc=-EBUSY;
 else {
  atomic_set(&cancel_capture,0);sequence++;busy=true;
  schedule_work(&capture_work);
 }
 mutex_unlock(&state_lock);mutex_unlock(&lifecycle);return rc;
}
static ssize_t dg_read(struct file *file,char __user *dst,size_t size,loff_t *offset)
{
 ssize_t rc;
 if(size<sizeof(*packet))return -EMSGSIZE;
 for (;;) {
  mutex_lock(&state_lock);
  if(ready)break;
  if(suspended || !lease.pdev){mutex_unlock(&state_lock);return -EHOSTDOWN;}
  if(faulted){mutex_unlock(&state_lock);return -EIO;}
  mutex_unlock(&state_lock);
  if(file->f_flags&O_NONBLOCK)return -EAGAIN;
  rc=wait_event_interruptible(frame_wait,READ_ONCE(ready)||READ_ONCE(suspended)||READ_ONCE(faulted));
  if(rc)return rc;
 }
 rc=copy_to_user(dst,packet,sizeof(*packet))?-EFAULT:sizeof(*packet);
 if(rc>0){ready=false;memzero_explicit(packet,sizeof(*packet));}
 mutex_unlock(&state_lock);return rc;
}
static __poll_t dg_poll(struct file *file,poll_table *wait)
{
 __poll_t mask=0;
 poll_wait(file,&frame_wait,wait);mutex_lock(&state_lock);
 if(ready)mask|=EPOLLIN|EPOLLRDNORM;
 if(suspended || faulted)mask|=EPOLLERR;
 mutex_unlock(&state_lock);return mask;
}
static int dg_release(struct inode *inode,struct file *file)
{
 mutex_lock(&lifecycle);atomic_set(&cancel_capture,1);
 flush_work(&capture_work);
 mutex_lock(&state_lock);
 close_status=lease_close();
 kfree_sensitive(packet);packet=NULL;
 opened=false;busy=false;ready=false;faulted=false;
 mutex_unlock(&state_lock);mutex_unlock(&lifecycle);
 pr_info("DAISY_GOODIX_LIVE close rc=%d resources_held=0\n",close_status);
 return 0;
}
static int dg_pm(struct notifier_block *nb,unsigned long event,void *unused)
{
 if(event==PM_SUSPEND_PREPARE || event==PM_HIBERNATION_PREPARE) {
  mutex_lock(&lifecycle);WRITE_ONCE(suspended,true);
  atomic_set(&cancel_capture,1);flush_work(&capture_work);
  mutex_lock(&state_lock);
  close_status=lease_close();faulted=opened;
  if(packet)memzero_explicit(packet,sizeof(*packet));ready=false;
  mutex_unlock(&state_lock);mutex_unlock(&lifecycle);wake_up_interruptible(&frame_wait);
 } else if(event==PM_POST_SUSPEND || event==PM_POST_HIBERNATION || event==PM_POST_RESTORE) {
  WRITE_ONCE(suspended,false);
 }
 return NOTIFY_OK;
}
static struct notifier_block pm_notifier={.notifier_call=dg_pm};
static const struct file_operations dg_ops={
 .owner=THIS_MODULE,.open=dg_open,.release=dg_release,.read=dg_read,
 .poll=dg_poll,.unlocked_ioctl=dg_ioctl,.compat_ioctl=dg_ioctl,.llseek=NULL,
};
static struct miscdevice dg_misc={.minor=MISC_DYNAMIC_MINOR,.name="daisy-goodix",
 .fops=&dg_ops,.mode=0600};
static int __init dg_init(void)
{
 int rc;
 if(!of_machine_is_compatible("xiaomi,daisy"))return -ENODEV;
 INIT_WORK(&capture_work,capture);
 rc=register_pm_notifier(&pm_notifier);if(rc)return rc;
 rc=misc_register(&dg_misc);if(rc)unregister_pm_notifier(&pm_notifier);
 return rc;
}
static void __exit dg_exit(void)
{
 misc_deregister(&dg_misc);unregister_pm_notifier(&pm_notifier);
 cancel_work_sync(&capture_work);
}
module_init(dg_init);module_exit(dg_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Daisy GF3258DN2 exclusive bounded repeatable capture");
MODULE_VERSION("0.1");
