// SPDX-License-Identifier: GPL-2.0-only
/* Scoped r8 auxiliary camera experiment. Match only our own overlay. */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pinctrl/consumer.h>
#include <linux/regulator/consumer.h>
#include "dt.inc"
static char result[500]="state=waiting";
module_param_string(result, result, sizeof(result), 0400);
static int overlay_id;

struct aux {
    struct i2c_client *c;
    struct clk *clk;
    struct gpio_desc *rst;
    struct regulator *av, *dv, *io;
    unsigned long oldrate;
    int na;
    bool clock_high, rate_change, constrained;
    int cleanup;
};
static void remember(struct aux *a, int err)
{
    if (err && !a->cleanup)
        a->cleanup=err;
}
static void power_off(struct aux *a)
{
    gpiod_set_value_cansleep(a->rst,1);
    usleep_range(1000,1400);
    if (a->clock_high) {
        clk_disable_unprepare(a->clk);
        a->clock_high=false;
    }
    if (a->rate_change) {
        remember(a,clk_set_rate(a->clk,a->oldrate));
        a->rate_change=false;
    }
    if (a->na>=3) remember(a,regulator_disable(a->io));
    if (a->na>=2) remember(a,regulator_disable(a->dv));
    if (a->na>=1) remember(a,regulator_disable(a->av));
    a->na=0;

}
/* The stock power sequence uses a 1.2 V digital supply. Do not change
   enabled rails. The shared 1.8 V I/O supply is only reference counted. */
static int power_up(struct aux *a)
{
    int ret;
    struct regulator *rails[]={a->av,a->dv,a->io};
    const int volts[]={2800000,1200000,1800000};
    if ((regulator_is_enabled(a->dv)!=0 && regulator_get_voltage(a->dv)!=1200000) ||
        (regulator_is_enabled(a->av)!=0 && regulator_get_voltage(a->av)!=2800000))
        return -EBUSY;
    gpiod_set_value_cansleep(a->rst,1);
    usleep_range(1500,2100);
    if (!a->constrained || regulator_get_voltage(a->dv)!=1200000)
        return -ERANGE;
    while (a->na<3) {
        int i=a->na;
        ret=regulator_enable(rails[i]);
        if (ret) return ret;
        a->na++;
        usleep_range(5000,6000);
        if (regulator_get_voltage(rails[i])!=volts[i])
            return -ERANGE;
    }
    a->oldrate=clk_get_rate(a->clk);
    if (!a->oldrate || clk_round_rate(a->clk,24000000)!=24000000)
        return -ERANGE;
    ret=clk_set_rate(a->clk,24000000);
    if (ret) return ret;
    a->rate_change=true;
    ret=clk_prepare_enable(a->clk);
    if (ret) return ret;
    a->clock_high=true;
    if (clk_get_rate(a->clk)!=24000000) return -ERANGE;
    usleep_range(10000,11000);
    gpiod_set_value_cansleep(a->rst,0);
    usleep_range(12000,13000);
    return 0;
}
static int id_read(struct aux *a,int *value)
{
    u8 reg[2]={0,0},data[2]={};
    struct i2c_msg msgs[]={
        {.addr=0x2d,.len=2,.buf=reg},
        {.addr=0x2d,.flags=I2C_M_RD,.len=2,.buf=data}
    };
    int r=i2c_transfer(a->c->adapter,msgs,ARRAY_SIZE(msgs));
    if (r!=2) return r<0?r:-EIO;
    *value=(data[0]<<8)|data[1];
    return 0;
}
static int setup(struct aux *a)
{
    struct device *d=&a->c->dev;
    a->rst=devm_gpiod_get(d,"reset",GPIOD_OUT_HIGH);
    if (IS_ERR(a->rst)) return PTR_ERR(a->rst);
    if (!gpiod_is_active_low(a->rst)) return -EINVAL;
    a->clk=devm_clk_get(d,"xclk");
    if (IS_ERR(a->clk)) return PTR_ERR(a->clk);
    a->av=devm_regulator_get(d,"avdd");
    if (IS_ERR(a->av)) return PTR_ERR(a->av);
    a->dv=devm_regulator_get(d,"dvdd");
    if (IS_ERR(a->dv)) return PTR_ERR(a->dv);
    a->io=devm_regulator_get(d,"dovdd");
    if (IS_ERR(a->io)) return PTR_ERR(a->io);
    return 0;
}

// SPDX-License-Identifier: GPL-2.0-only
/* Single-camera ISP path based on the Daisy R4 stereo test.
 * No V4L2 devnode, arbitrary register access, OTP programming, or flash.
 * A root-only latch registers this read-only subdevice for a bounded trial.
 * Registration takes a reference to this driver. Disconnect before rmmod.
 */
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/utsname.h>
#include <media/v4l2-ctrls.h>
#include "camss.h"
struct setting {u16 reg; u8 value,delay;};
#include "tables.inc"
static struct depth {
    struct aux b;
    struct v4l2_subdev sd;
    struct media_pad pad;
    struct v4l2_ctrl_handler ctl;
    struct csiphy_csi2_cfg cfg;
    struct csiphy_lane lanes[2];
    struct platform_device *pd;
    struct module *owner;
    u8 save_csid,save_combo;
    bool enabled;
    int nstream,fail,stop;
    unsigned int wrote;
    unsigned int id;
    int before_uv,common_uv;
} *sensor;
static DEFINE_MUTEX(user_lock);
static const s64 freq[]={418000000};
static const struct setting level[]={ {0x0204,0,0},{0x0205,32,0},{0x0202,1,0},{0x0203,64,0} };
/* Increase blanking only. Fixed PLL, integration time and CSI lanes.
 * Measured frame rates give 1062 * 30.414 / 30.014 = 1076.15. */
static const struct setting matchreg[]={ {0x0340,0x04,0},{0x0341,0x34,0} };
static bool match_fps;
static unsigned int wait_us;
module_param(match_fps, bool, 0400);
module_param(wait_us, uint, 0400);
static int write_set(struct depth *s,const struct setting *q,unsigned int n)
{
    int k;
    for(k=0;k<n;++k) {
        u8 b[]={q[k].reg>>8,q[k].reg & 255,q[k].value};
        int ret=i2c_master_send(s->b.c,b,sizeof(b));
        if (ret!=sizeof(b)) return ret<0 ? ret : -EIO;
        s->wrote++;
        if (q[k].delay) usleep_range(1200,1600);
    }
    return 0;
}
#define SEND(s,m) write_set(s,m,ARRAY_SIZE(m))
static void summary(struct depth *s,const char *what)
{
    scnprintf(result,sizeof(result),"state=%s rc=%d id=%04x cleanup=%d streams=%d stop=%d wrote=%u running=%d before_uv=%d common_uv=%d",
        what,s->fail,s->id,s->b.cleanup,s->nstream,s->stop,s->wrote,s->enabled,s->before_uv,s->common_uv);
}
/* Private controls for exposure, analog gain and blanking.
 * Clamp to 1062..1158. A single write to the low byte avoids an
 * intermediate invalid frame length. Never shorten below stock timing. */
/* Write a safe intermediate low byte only when the old low byte
 * would leave [48,960] with the new MSB. This sensor's frame length
 * never falls below 1062 lines. No changes to PLL, data lanes or power. */
static inline int bridge_low(unsigned int prev, unsigned int next)
{
    unsigned int mixed=(next&0xff00)|(prev&255);
    return (mixed<48 || mixed>960) ? 112 : -1;
}

static int update_blank(struct v4l2_ctrl *ctrl)
{
    struct depth *s=container_of(ctrl->handler,struct depth,ctl);
    unsigned int len=972+ctrl->val;
/* SPDX-License-Identifier: GPL-2.0-only */
    if (ctrl->id==V4L2_CID_EXPOSURE && s->enabled && match_fps) {
        unsigned int v=ctrl->val, prev=ctrl->cur.val;
        int mid,rc;
        if (v<48 || v>960 || prev<48 || prev>960) return -ERANGE;
        mid=bridge_low(prev,v);
        if (mid>=0) {
            const struct setting bridge[]={{0x0203,mid,0}};
            rc=SEND(s,bridge);
            if (rc) return rc;
        }
        if ((prev>>8)!=(v>>8)) {
            const struct setting msb[]={{0x0202,v>>8,0}};
            rc=SEND(s,msb);
            if (rc) return rc;
        }
        {
            const struct setting lsb[]={{0x0203,v&255,0}};
            return SEND(s,lsb);
        }
    }

    if (ctrl->id==V4L2_CID_ANALOGUE_GAIN && s->enabled && match_fps) {
        /* 0x0204 remains zero. Only the low byte is needed within 1x..4x. */
        const struct setting gain[]={{0x0205,ctrl->val,0}};
        if (ctrl->val<32 || ctrl->val>128) return -ERANGE;
        return SEND(s,gain);
    }
    if (ctrl->id!=V4L2_CID_VBLANK || !s->enabled || !match_fps ||
        len<1062 || len>1158) return -ERANGE;
    {
        const struct setting adjust[]={{0x0341,len & 255,0}};
        return SEND(s,adjust);
    }
}
static const struct v4l2_ctrl_ops hand={.s_ctrl=update_blank};
static int s_stream(struct v4l2_subdev *sd,int val)
{
    struct depth *s=container_of(sd,struct depth,sd);
    struct aux *b=&s->b;
    int r=0,x=0,y=0;
    if (!val) {
        if (!s->enabled) return 0;
        s->stop=SEND(s,offreg);
        msleep(38);
        power_off(b);
        s->enabled=false;
        summary(s,"idle");
        return s->stop ?: b->cleanup;
    }
    if (!s->pd || s->enabled || s->nstream || b->cleanup || s->fail)
        return -EBUSY;
    r=power_up(b);
    if (!r) r=id_read(b,&x);
    if (!r) r=id_read(b,&y);
    s->id=x;
    if (!r && (x!=0x5e80 || y!=x)) r=-ENODEV;
    if (!r) r=SEND(s,startreg);
    if (!r) r=SEND(s,mode);
    if (!r) r=SEND(s,level);
    if (!r && match_fps) r=SEND(s,matchreg);
    if (!r && wait_us) usleep_range(wait_us,wait_us+100);
    if (!r) r=SEND(s,onreg);
    if (r) {
        if (s->wrote) SEND(s,offreg);
        power_off(b);
        s->fail=r;
        summary(s,"error");
        return r;
    }
    s->enabled=true;
    s->nstream++;
    summary(s,"live");
    return 0;
}
static int get_fmt(struct v4l2_subdev *sd,struct v4l2_subdev_state *unused,
                   struct v4l2_subdev_format *fmt)
{
    if (fmt->pad) return -EINVAL;
    fmt->format=(struct v4l2_mbus_framefmt){
        .code=MEDIA_BUS_FMT_SGRBG10_1X10,.width=1296,.height=972,
        .field=V4L2_FIELD_NONE,.colorspace=V4L2_COLORSPACE_RAW};
    return 0;
}
static const struct v4l2_subdev_pad_ops pads={.get_fmt=get_fmt};
static const struct v4l2_subdev_video_ops video={.s_stream=s_stream};
static const struct v4l2_subdev_ops ops={.pad=&pads,.video=&video};
static int attach(struct depth *s)
{
    struct device_node *np;
    struct platform_device *pd;
    struct camss *c;
    struct csiphy_device *ph;
    int err=-ENODEV;
    if (s->pd || s->nstream || s->fail) return -EBUSY;
    np=of_find_compatible_node(NULL,NULL,"qcom,msm8953-camss");
    if (!np) return -ENODEV;
    pd=of_find_device_by_node(np);
    of_node_put(np);
    if (!pd) return -ENODEV;
    device_lock(&pd->dev);
    if (!pd->dev.driver || strcmp(pd->dev.driver->name,"qcom-camss") ||
        !try_module_get(pd->dev.driver->owner)) goto release;
    c=platform_get_drvdata(pd);
    if (!c || c->dev!=&pd->dev || !c->res || c->res->version!=CAMSS_8x53 ||
        c->res->csiphy_num!=3 || !c->csiphy || !pm_runtime_suspended(&pd->dev) ||
        c->v4l2_dev.ctrl_handler || c->v4l2_dev.mdev!=&c->media_dev) goto put;
    ph=&c->csiphy[1];
    if (ph->camss!=c || ph->id!=1 || ph->cfg.csi2 || ph->subdev.entity.use_count ||
        media_pad_remote_pad_first(&ph->pads[0]) || media_pad_remote_pad_first(&ph->pads[1])) {
        err=-EBUSY;
        goto put;
    }
    s->save_combo=ph->cfg.combo_mode;
    s->save_csid=ph->cfg.csid_id;
    s->sd.host_priv=ph;
    err=v4l2_device_register_subdev(&c->v4l2_dev,&s->sd);
    if (err) goto put;
    err=media_create_pad_link(&s->sd.entity,0,&ph->subdev.entity,0,
         MEDIA_LNK_FL_ENABLED|MEDIA_LNK_FL_IMMUTABLE);
    if (err) {v4l2_device_unregister_subdev(&s->sd);goto put;}
    mutex_lock(&c->media_dev.graph_mutex);
    ph->cfg.csi2=&s->cfg;
    s->pd=pd;
    s->owner=pd->dev.driver->owner;
    mutex_unlock(&c->media_dev.graph_mutex);
    device_unlock(&pd->dev);
    summary(s,"attached");
    return 0;
put:
    module_put(pd->dev.driver->owner);
release:
    device_unlock(&pd->dev);
    put_device(&pd->dev);
    return err;
}
/* Dropping the final vote to [0, INT_MAX] selects the regulator's
 * 975 mV floor even when off. Restore the actual dormant setting before
 * releasing this consumer. Enabled operation still requires exactly 1.2 V. */
static int restore_dv(struct depth *s)
{
    int ret;
    if (regulator_is_enabled(s->b.dv)!=0) return -EBUSY;
    ret=regulator_set_voltage(s->b.dv,s->before_uv,s->before_uv);
    if (ret) return ret;
    return regulator_get_voltage(s->b.dv)==s->before_uv ? 0 : -ERANGE;
}
static int detach(struct depth *s)
{
    struct platform_device *pd=s->pd;
    struct camss *c;
    struct csiphy_device *ph;
    if (!pd) return 0;
    device_lock(&pd->dev);
    c=platform_get_drvdata(pd);
    if (!c || c->dev!=&pd->dev) {device_unlock(&pd->dev);return -ENODEV;}
    ph=&c->csiphy[1];
    mutex_lock(&c->media_dev.graph_mutex);
    if (ph->cfg.csi2!=&s->cfg || s->enabled || ph->subdev.entity.use_count ||
        s->sd.entity.use_count || media_pad_remote_pad_first(&ph->pads[1])) {
        mutex_unlock(&c->media_dev.graph_mutex);
        device_unlock(&pd->dev);
        return -EBUSY;
    }
    ph->cfg.csi2=NULL;
    ph->cfg.csid_id=s->save_csid;
    ph->cfg.combo_mode=s->save_combo;
    s->pd=NULL;
    mutex_unlock(&c->media_dev.graph_mutex);
    if (s->b.constrained && regulator_is_enabled(s->b.dv)==0) {
        remember(&s->b,restore_dv(s));
        s->b.constrained=false;
    } else remember(&s->b,-EBUSY);
    v4l2_device_unregister_subdev(&s->sd);
    device_unlock(&pd->dev);
    module_put(s->owner);
    put_device(&pd->dev);
    summary(s,"detached");
    return 0;
}
static int set_link(const char *val,const struct kernel_param *kp)
{
    int r;
    if (!sysfs_streq(val,"0") && !sysfs_streq(val,"1")) return -EINVAL;
    mutex_lock(&user_lock);
    r=sensor ? (*val=='1'?attach(sensor):detach(sensor)) : -ENODEV;
    mutex_unlock(&user_lock);
    return r;
}
static const struct kernel_param_ops switch_ops={.set=set_link};
module_param_cb(connection,&switch_ops,NULL,0200);
static int bind_sensor(struct i2c_client *c)
{
    struct depth *s;
    struct v4l2_ctrl *f;
    int r;
    if (c->addr!=0x2d || c->adapter->nr!=4 || strcmp(c->adapter->name,"Qualcomm-CCI"))
        return -ENODEV;
    s=devm_kzalloc(&c->dev,sizeof(*s),GFP_KERNEL);
    if (!s) return -ENOMEM;
    s->b.c=c;
    i2c_set_clientdata(c,s);
    r=setup(&s->b);
    if (r) goto sleep;
    s->before_uv=regulator_get_voltage(s->b.dv);
    if (regulator_is_enabled(s->b.dv)!=0 || regulator_is_enabled(s->b.av)!=0 ||
        (s->before_uv!=975000 && s->before_uv!=1100000 && s->before_uv!=1200000)) {
        r=-EBUSY;
        goto sleep;
    }
    r=regulator_set_voltage(s->b.dv,1200000,1200000);
    if (r) goto sleep;
    s->b.constrained=true;
    s->common_uv=regulator_get_voltage(s->b.dv);
    if (s->common_uv!=1200000) {r=-ERANGE; goto sleep;}
    v4l2_subdev_init(&s->sd,&ops);
    s->sd.dev=&c->dev;
    s->sd.owner=THIS_MODULE;
    strscpy(s->sd.name,"daisy_s5k5e8 4-002d",sizeof(s->sd.name));
    s->sd.entity.function=MEDIA_ENT_F_CAM_SENSOR;
    s->pad.flags=MEDIA_PAD_FL_SOURCE;
    s->lanes[0].pos=0; s->lanes[1].pos=1;
    s->cfg.lane_cfg.num_data=2;
    s->cfg.lane_cfg.data=s->lanes;
    r=media_entity_pads_init(&s->sd.entity,1,&s->pad);
    if (r) goto sleep;
    v4l2_ctrl_handler_init(&s->ctl,5);
    if (match_fps) {
        v4l2_ctrl_new_std(&s->ctl,&hand,V4L2_CID_EXPOSURE,48,960,1,320);
        v4l2_ctrl_new_std(&s->ctl,&hand,V4L2_CID_ANALOGUE_GAIN,32,128,1,32);
    }
    if (match_fps)
        v4l2_ctrl_new_std(&s->ctl,&hand,V4L2_CID_VBLANK,90,186,1,104);
    f=v4l2_ctrl_new_int_menu(&s->ctl,NULL,V4L2_CID_LINK_FREQ,0,0,freq);
    if (f) f->flags|=V4L2_CTRL_FLAG_READ_ONLY;
    v4l2_ctrl_new_std(&s->ctl,NULL,V4L2_CID_PIXEL_RATE,167200000,167200000,1,167200000);
    if (s->ctl.error) {
        r=s->ctl.error;
        v4l2_ctrl_handler_free(&s->ctl);
        media_entity_cleanup(&s->sd.entity);
        goto sleep;
    }
    s->sd.ctrl_handler=&s->ctl;
    mutex_lock(&user_lock);
    sensor=s;
    summary(s,"ready");
    mutex_unlock(&user_lock);
    return 0;
sleep:
    if (s->b.constrained) restore_dv(s);
    if (!IS_ERR_OR_NULL(s->b.rst)) gpiod_direction_input(s->b.rst);
    pinctrl_pm_select_sleep_state(&c->dev);
    scnprintf(result,sizeof(result),"state=setup rc=%d prior_uv=%d",r,s->before_uv);
    return r;
}
static void unbind_sensor(struct i2c_client *c)
{
    struct depth *s=i2c_get_clientdata(c);
    mutex_lock(&user_lock);
    if (s->enabled) s_stream(&s->sd,0);
    if (s->pd) detach(s);
    if (s->b.constrained && regulator_is_enabled(s->b.dv)==0)
        restore_dv(s);
    sensor=NULL;
    mutex_unlock(&user_lock);
    v4l2_ctrl_handler_free(&s->ctl);
    media_entity_cleanup(&s->sd.entity);
    gpiod_direction_input(s->b.rst);
    pinctrl_pm_select_sleep_state(&c->dev);
}
static const struct of_device_id match_aux[]={{.compatible="daisy,r8-aux"},{}};
static struct i2c_driver depth_driver={
    .driver={.name="daisy_depth",.of_match_table=match_aux,.probe_type=PROBE_FORCE_SYNCHRONOUS,
             .suppress_bind_attrs=true},
    .probe=bind_sensor,.remove=unbind_sensor
};
static int __init depth_init(void)
{
    int r;
    if (strcmp(utsname()->release,"7.3.9-msm8953-daisy-rc1") ||
        !of_machine_is_compatible("xiaomi,daisy")) return -ENODEV;
    if (wait_us>33300 || (wait_us && !match_fps)) return -EINVAL;
    r=i2c_add_driver(&depth_driver);
    if (r) return r;
    r=of_overlay_fdt_apply(aux_dtb,sizeof(aux_dtb),&overlay_id,NULL);
    if (r) {
        if (overlay_id>0) of_overlay_remove(&overlay_id);
        i2c_del_driver(&depth_driver);
    }
    return r;
}
static void __exit depth_exit(void)
{
    i2c_del_driver(&depth_driver);
    if (overlay_id>0 && of_overlay_remove(&overlay_id))
        pr_err("daisy_depth: overlay removal failed\n");
}
module_init(depth_init);
module_exit(depth_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Daisy temporary depth-sensor subdevice (r8)");
