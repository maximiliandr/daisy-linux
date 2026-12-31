/* SPDX-License-Identifier: GPL-2.0-only */
/* Single privileged reader, bounded ring, one session per module load.
 * No camera buffer mappings, no ioctl, no power or register controls. */
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include <linux/capability.h>
#include <linux/cred.h>

#include "r8_focus.h"
static u32 target_count(void);
#include "visibility.h"
#include "apply_light.h"
#define RING 8
#define PACKET_LENGTH (USIZE + (small_sensor ? 0 : BF_BYTES) + DAISY_METER_BYTES)
static struct {
	struct workqueue_struct *work;
	struct work_struct job;
	wait_queue_head_t wait;
	struct mutex reading;
	atomic_t once;
	bool quit, done;
	unsigned int written, read, lost, race, repeated;
	u64 busy;
	int code, prev;
	u8 *pixels;
} session;
static int capture_once(void);

static u32 target_count(void)
{
	/* Leave headroom for scan deadlines. Over 2 years at 60 fps. */
	return span ? span : U32_MAX - 4096;
}

static void work_cam(struct work_struct *w)
{
	if (!READ_ONCE(session.quit))
		session.code = capture_once();
	smp_store_release(&session.done, true);
	wake_up_all(&session.wait);
}

static int open_cam(struct inode *ino, struct file *file)
{
	if (!capable(CAP_SYS_ADMIN) || !uid_eq(current_euid(), GLOBAL_ROOT_UID) ||
	    (file->f_mode & FMODE_WRITE))
		return -EPERM;
	if (atomic_cmpxchg(&session.once, 0, 1))
		return -EBUSY;
	if (nonseekable_open(ino, file))
		return -EIO;
	if (!queue_work(session.work, &session.job))
		return -EBUSY;
	return 0;
}

static int close_cam(struct inode *ino, struct file *file)
{
	WRITE_ONCE(session.quit, true);
	cancel_work_sync(&session.job);
	return 0;
}

static ssize_t receive_frame(struct file *file, char __user *to,
			     size_t count, loff_t *pos)
{
	unsigned int n;
	ssize_t rc;
	long wait;
	bool done;

	if (count != PACKET_LENGTH || !capable(CAP_SYS_ADMIN) ||
	    !uid_eq(current_euid(), GLOBAL_ROOT_UID))
		return -EINVAL;
	if (!mutex_trylock(&session.reading))
		return -EBUSY;
	n = session.read;
	wait = wait_event_interruptible_timeout(session.wait,
				smp_load_acquire(&session.written) != n ||
				smp_load_acquire(&session.done), msecs_to_jiffies(2400));
	done = smp_load_acquire(&session.done);
	if (wait <= 0)
		rc = wait ? wait : -ETIMEDOUT;
	else if (smp_load_acquire(&session.written) == n)
		rc = done ? session.code : -EAGAIN;
	else if (copy_to_user(to, session.pixels + (n % RING) * PACKET_LENGTH,
			      PACKET_LENGTH))
		rc = -EFAULT;
	else {
		smp_store_release(&session.read, n + 1);
		rc = PACKET_LENGTH;
	}
	mutex_unlock(&session.reading);
	return rc;
}

static const struct file_operations capture_ops = {
	.owner = THIS_MODULE,
	.open = open_cam,
	.read = receive_frame,
	.release = close_cam,
};

static struct miscdevice capture_node = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "daisy-camera-isp",
	.fops = &capture_ops,
	.mode = 0600,
};

static int init_node(void)
{
	int rc;

	init_waitqueue_head(&session.wait);
	mutex_init(&session.reading);
	INIT_WORK(&session.job, work_cam);
	session.prev = -1;
	session.pixels = kvzalloc(RING * PACKET_LENGTH, GFP_KERNEL);
	if (!session.pixels)
		return -ENOMEM;
	session.work = alloc_workqueue("daisy_isp", WQ_UNBOUND | WQ_HIGHPRI, 1);
	if (!session.work) {
		kvfree(session.pixels);
		return -ENOMEM;
	}
	rc = misc_register(&capture_node);
	if (rc) {
		destroy_workqueue(session.work);
		kvfree(session.pixels);
	}
	return rc;
}

static void exit_node(void)
{
	misc_deregister(&capture_node);
	WRITE_ONCE(session.quit, true);
	cancel_work_sync(&session.job);
	destroy_workqueue(session.work);
	kvfree(session.pixels);
}

static int share_completed(struct vfe_device *v, struct pixmem *b,
			  struct input_path *rear, unsigned int index)
{
	u32 status = vr(v, 0x268) & 3;
	u32 n = session.written;
	unsigned int slot;
	u8 *dst;
	u64 t = ktime_get_ns();

	if (status != 0 && status != 3)
		return -EPROTO;
	if (status == session.prev)
		session.repeated++;
	session.prev = status;
	slot = status ? 0 : 2; /* write from the inactive pair */
	if (n - smp_load_acquire(&session.read) >= RING) {
		session.lost++;
		return -ENOSPC;
	}
	dst = session.pixels + (n % RING) * PACKET_LENGTH;
	dma_rmb();
	{
		struct light_observation o;
		const u8 *y = b->p[slot].virt + LEAD;
		const u8 *uv = b->p[slot+1].virt + LEAD;

		pixel_cpu(b, slot);
		pixel_cpu(b, slot + 1);
		memcpy(dst, y, YLEN);
		memcpy(dst + YLEN, uv, YLEN/2);
		measure_planes(&o, dst, dst + YLEN, index);
		pixel_dev(b, slot + 1);
		pixel_dev(b, slot);
		if (!small_sensor)
			memcpy(dst + USIZE, BF_AT(index-1), BF_BYTES);
		{
			int rc = set_next_light(v, rear, dst, &o);

			if (rc)
				return rc;
		}
	}
	dma_rmb();
	session.busy += ktime_get_ns() - t;
	if ((vr(v, 0x268) & 3) != status || (vr(v, IRQ0) & BIT(25))) {
		session.race++;
		return -EAGAIN;
	}
	smp_store_release(&session.written, n + 1);
	wake_up_all(&session.wait);
	return 0;
}
