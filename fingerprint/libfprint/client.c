/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Private research client: public libfprint API, no PAM or unlock actions.
 */
#include <fprint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <glib-unix.h>
static GMainLoop *loop;
static GCancellable *cancel;
static const char *mode, *path;
static int stages, retries, present_count, result_code=1;
static guint timer;
static void failure(const char *where,GError *e) {
 g_print("{\"event\":\"error\",\"where\":\"%s\",\"code\":%d}\n",where,e?e->code:-1);
 if(e)g_printerr("%s: %s\n",where,e->message);
}
static gboolean cancel_idle(gpointer p){g_cancellable_cancel(cancel);return G_SOURCE_REMOVE;}
static gboolean deadline(gpointer p){timer=0;g_cancellable_cancel(cancel);return G_SOURCE_REMOVE;}
static void finger_status(GObject *o,GParamSpec *ps,gpointer data) {
 unsigned flags=fp_device_get_finger_status(FP_DEVICE(o));
 if(flags&FP_FINGER_STATUS_PRESENT)present_count++;
 g_print("{\"event\":\"finger\",\"flags\":%u,\"present\":%s}\n",flags,(flags&FP_FINGER_STATUS_PRESENT)?"true":"false");
}
static gboolean save_print(FpPrint *p) {
 GError *e=NULL;guchar *bytes=NULL;gsize size=0;
 if(!fp_print_serialize(p,&bytes,&size,&e)){failure("serialize",e);g_clear_error(&e);return FALSE;}
 int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);gboolean ok=fd>=0;
 gsize offset=0;
 while(ok && offset<size){ssize_t n=write(fd,bytes+offset,size-offset);if(n<0 && errno==EINTR)continue;if(n<=0)ok=FALSE;else offset+=n;}
 if(fd>=0){if(fsync(fd)<0)ok=FALSE;if(close(fd)<0)ok=FALSE;}
 g_autoptr(FpPrint) restored=fp_print_deserialize(bytes,size,&e);
 ok=ok && restored && fp_print_equal(p,restored);g_clear_error(&e);g_free(bytes);
 if(ok)g_print("{\"event\":\"saved\",\"bytes\":%zu,\"roundtrip\":true}\n",size);
 return ok;
}
static void progress(FpDevice *d,gint stage,FpPrint *p,gpointer data,GError *e) {
 if(e)retries++;else stages=stage;
 g_print("{\"event\":\"progress\",\"stage\":%d,\"retry\":%s}\n",stage,e?"true":"false");
 if(!strcmp(mode,"probe") && stages==1)g_idle_add(cancel_idle,NULL);
}
static void enrolled(GObject *o,GAsyncResult *r,gpointer data) {
 GError *e=NULL;FpPrint *p=fp_device_enroll_finish(FP_DEVICE(o),r,&e);
 if(!strcmp(mode,"probe"))result_code=!(stages==1 && present_count==1 && g_error_matches(e,G_IO_ERROR,G_IO_ERROR_CANCELLED));
 else if(!strcmp(mode,"empty"))result_code=!(stages==0 && present_count==0 && g_error_matches(e,G_IO_ERROR,G_IO_ERROR_CANCELLED));
 else result_code=!(p && !e && stages==7 && save_print(p));
 if(result_code)failure("enroll",e);
 g_clear_object(&p);g_clear_error(&e);g_main_loop_quit(loop);
}
static void verified(GObject *o,GAsyncResult *r,gpointer data) {
 GError *e=NULL;gboolean match=FALSE;FpPrint *scan=NULL;
 gboolean ok=fp_device_verify_finish(FP_DEVICE(o),r,&match,&scan,&e);
 result_code=!ok;
 if(e)failure("verify",e);
 if(e && e->domain==FP_DEVICE_RETRY)g_print("{\"event\":\"retry\"}\n");
 g_print("{\"event\":\"verify\",\"ok\":%s,\"match\":%s}\n",ok?"true":"false",match?"true":"false");
 g_clear_object(&scan);g_clear_error(&e);g_main_loop_quit(loop);
}
int main(int argc,char **argv) {
 setvbuf(stdout,NULL,_IONBF,0);umask(0077);
 if(argc!=4)return 2;
 const FpFinger fingers[]={FP_FINGER_LEFT_THUMB,FP_FINGER_LEFT_INDEX,FP_FINGER_LEFT_MIDDLE,
  FP_FINGER_LEFT_RING,FP_FINGER_LEFT_LITTLE,FP_FINGER_RIGHT_THUMB,FP_FINGER_RIGHT_INDEX,
  FP_FINGER_RIGHT_MIDDLE,FP_FINGER_RIGHT_RING,FP_FINGER_RIGHT_LITTLE};
 if(strlen(argv[3])!=1 || argv[3][0]<'0' || argv[3][0]>'9')return 2;
 FpFinger selected=fingers[argv[3][0]-'0'];
 mode=argv[1];path=argv[2];
 if(strcmp(mode,"enroll")&&strcmp(mode,"probe")&&strcmp(mode,"verify")&&strcmp(mode,"empty"))return 2;
 g_autoptr(FpContext)ctx=fp_context_new();GPtrArray *devs=fp_context_get_devices(ctx);
 if(devs->len!=1)return 3;
 FpDevice *dev=g_ptr_array_index(devs,0);
 if(strcmp(fp_device_get_driver(dev),"daisy_goodix_live"))return 3;
 GError *e=NULL;if(!fp_device_open_sync(dev,NULL,&e)){failure("open",e);g_clear_error(&e);return 4;}
 g_autoptr(FpPrint)p=NULL;
 if(!strcmp(mode,"verify")) {
  char *data=NULL;gsize size=0;
  if(!g_file_get_contents(path,&data,&size,&e)){failure("load",e);return 5;}
  p=fp_print_deserialize((guchar*)data,size,&e);g_free(data);
  if(!p||!fp_print_compatible(p,dev)||fp_print_get_finger(p)!=selected||g_strcmp0(fp_print_get_username(p),"daisy-research-owner")){failure("deserialize",e);return 5;}
 } else {p=g_object_ref_sink(fp_print_new(dev));fp_print_set_finger(p,selected);fp_print_set_username(p,"daisy-research-owner");}
 g_signal_connect(dev,"notify::finger-status",G_CALLBACK(finger_status),NULL);
 cancel=g_cancellable_new();loop=g_main_loop_new(NULL,FALSE);
 g_unix_signal_add(SIGTERM,cancel_idle,NULL);
 timer=g_timeout_add(!strcmp(mode,"empty")?2000:85000,deadline,NULL);
 if(!strcmp(mode,"verify"))fp_device_verify(dev,p,cancel,NULL,NULL,NULL,verified,NULL);
 else fp_device_enroll(dev,p,cancel,progress,NULL,NULL,enrolled,NULL);
 g_print("{\"event\":\"ready\",\"mode\":\"%s\"}\n",mode);g_main_loop_run(loop);
 if(timer)g_source_remove(timer);
 if(!fp_device_close_sync(dev,NULL,&e)){failure("close",e);result_code=1;g_clear_error(&e);}
 gboolean free_resources=access("/sys/bus/platform/devices/spi_qup",F_OK)!=0;
 if(!free_resources)result_code=1;
 g_print("{\"event\":\"finished\",\"pass\":%s,\"stages\":%d,\"retries\":%d,\"present_count\":%d,\"resources_free\":%s}\n",result_code?"false":"true",stages,retries,present_count,free_resources?"true":"false");
 g_main_loop_unref(loop);g_object_unref(cancel);return result_code;
}
