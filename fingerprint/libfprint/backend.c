/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Experimental live backend. Explicit environment activation only, not for PAM.
 * Presence thresholds require fresh finger validation; no automatic enrollment.
 */
#define FP_COMPONENT "daisy_goodix_live"
#include "fpi-device.h"
#include "daisy-template.h"
#include "daisy_goodix_abi.h"
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
typedef struct {FpDevice parent;int fd;guint tick,stages,touch,last_touch;
 gboolean present,inflight;gint64 deadline,next;GBytes *pending;GPtrArray *templates;
 GBytes *candidate;guint stable_pairs;guint down_count,up_count;guint16 background[5120];guint sequence;} DaisyLive;
typedef FpDeviceClass DaisyLiveClass;
GType fpi_device_daisy_goodix_live_get_type(void);
G_DEFINE_TYPE(DaisyLive,fpi_device_daisy_goodix_live,FP_TYPE_DEVICE)
static const FpIdEntry ids[]={{.virtual_envvar="FP_DAISY_GOODIX_LIVE"},{.virtual_envvar=NULL}};
static void clear_action(DaisyLive *self) {
 g_clear_handle_id(&self->tick,g_source_remove);g_clear_pointer(&self->pending,g_bytes_unref);
 g_clear_pointer(&self->templates,g_ptr_array_unref);
 g_clear_pointer(&self->candidate,g_bytes_unref);self->stable_pairs=0;
 if(self->fd>=0){ioctl(self->fd,DG_CANCEL);close(self->fd);self->fd=-1;}
 self->present=FALSE;self->inflight=FALSE;self->down_count=self->up_count=0;
 fpi_device_report_finger_status(FP_DEVICE(self),FP_FINGER_STATUS_NONE);
}
static void fail(DaisyLive *self,GError *error){clear_action(self);fpi_device_action_error(FP_DEVICE(self),error);}
static GError *bad_event(void){return g_error_new_literal(G_IO_ERROR,G_IO_ERROR_INVALID_DATA,"Invalid Goodix frame or template");}
static GVariant *bank_variant(DaisyLive *self) {
 GVariantBuilder b;g_variant_builder_init(&b,G_VARIANT_TYPE("aay"));
 for(guint i=0;i<self->templates->len;i++) {
  gsize n;const void *p=g_bytes_get_data(g_ptr_array_index(self->templates,i),&n);
  g_variant_builder_add_value(&b,g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE,p,n,1));
 }
 return g_variant_new("(s@aay)",DS_PROFILE,g_variant_builder_end(&b));
}
static int best_score(FpPrint *print,GBytes *probe) {
 g_autoptr(GVariant) data=NULL;g_autoptr(GVariant) bank=NULL;const char *profile=NULL;
 g_object_get(print,"fpi-data",&data,NULL);
 if(!data || !g_variant_is_of_type(data,G_VARIANT_TYPE("(saay)")))return -1;
 g_variant_get(data,"(&s@aay)",&profile,&bank);
 if(strcmp(profile,DS_PROFILE) || g_variant_n_children(bank)==0 || g_variant_n_children(bank)>21)return -1;
 gsize np;const uint8_t *p=g_bytes_get_data(probe,&np);int best=0;
 for(gsize i=0;i<g_variant_n_children(bank);i++) {
  g_autoptr(GVariant) t=g_variant_get_child_value(bank,i);gsize nt;
  const uint8_t *q=g_variant_get_fixed_array(t,&nt,1);int score=ds_match(p,np,q,nt);
  if(score<0)return -1;
  g_print("{\"event\":\"score\",\"slot\":%u,\"value\":%d}\n",(unsigned)i+1,score);
  if(score>best)best=score;
 }
 return best;
}
static void release_touch(DaisyLive *self) {
 FpDevice *dev=FP_DEVICE(self);self->present=FALSE;self->last_touch=self->touch;self->down_count=self->up_count=0;
 g_clear_pointer(&self->candidate,g_bytes_unref);self->stable_pairs=0;
 fpi_device_report_finger_status(dev,FP_FINGER_STATUS_NEEDED);
 if(!self->pending) {
  GError *retry=fpi_device_retry_new(FP_DEVICE_RETRY_GENERAL);
  if(fpi_device_get_current_action(dev)==FPI_DEVICE_ACTION_ENROLL)fpi_device_enroll_progress(dev,self->stages,NULL,retry);
  else {fpi_device_verify_report(dev,FPI_MATCH_ERROR,NULL,retry);clear_action(self);fpi_device_verify_complete(dev,NULL);}
  return;
 }
 if(fpi_device_get_current_action(dev)==FPI_DEVICE_ACTION_ENROLL) {
  FpPrint *print;fpi_device_get_enroll_data(dev,&print);
  /* Compare only distinct presses. Both directions must support an enrollment link. */
  for(guint i=0;i<self->templates->len;i++) {
   gsize n,m;
   const guint8 *a=g_bytes_get_data(g_ptr_array_index(self->templates,i),&n);
   const guint8 *b=g_bytes_get_data(self->pending,&m);
   int ab=ds_match(a,n,b,m),ba=ds_match(b,m,a,n);
   if(ab<0 || ba<0){fail(self,bad_event());return;}
   g_print("{\"event\":\"pair\",\"a\":%u,\"b\":%u,\"value\":%d}\n",i+1,self->stages+1,MIN(ab,ba));
  }
  g_ptr_array_add(self->templates,g_steal_pointer(&self->pending));self->stages++;
  if(self->stages==1)fpi_print_set_type(print,FPI_PRINT_RAW);
  g_object_set(print,"fpi-data",bank_variant(self),NULL);
  fpi_device_enroll_progress(dev,self->stages,print,NULL);
  if(self->stages==(guint)fp_device_get_nr_enroll_stages(dev)) {
   g_object_ref(print);clear_action(self);fpi_device_enroll_complete(dev,print,NULL);
  }
 } else {
  FpPrint *print;fpi_device_get_verify_data(dev,&print);int score=best_score(print,self->pending);
  if(score<0){fail(self,bad_event());return;}
  /* Research-only diagnostic filter; deliberately not used by a system service. */
  fpi_device_verify_report(dev,score>=6?FPI_MATCH_SUCCESS:FPI_MATCH_FAIL,NULL,NULL);
  clear_action(self);fpi_device_verify_complete(dev,NULL);
 }
}

static int order(const void *a,const void *b){return *(const int*)a-*(const int*)b;}
static gboolean process(DaisyLive *self,const struct dg_packet *packet) {
 int pixels[5120],difference[4836],sorted[4836];guint8 normalized[4836];
 for(int col=0;col<80;col++)for(int k=0;k<96;k+=6){
  const guint8 *b=packet->raw+col*132+k;int row=(k/6)*4;
  pixels[row*80+col]=b[1]|((b[0]&15)<<8);
  pixels[(row+1)*80+col]=(b[0]>>4)|(b[3]<<4);
  pixels[(row+2)*80+col]=b[2]|((b[5]&15)<<8);
  pixels[(row+3)*80+col]=(b[5]>>4)|(b[4]<<4);
 }
 int n=0;
 for(int y=1;y<63;y++)for(int x=1;x<79;x++)difference[n++]=self->background[y*80+x]-pixels[y*80+x];
 memcpy(sorted,difference,sizeof(sorted));qsort(sorted,4836,sizeof(int),order);
 // Exact linear percentile indices for4836 samples at2% and98%.
 double low=sorted[96]*0.3+sorted[97]*0.7,high=sorted[4738]*0.7+sorted[4739]*0.3;
 gboolean contact=high-low>=150,absent=high-low<75;
 if(!self->present){
  self->down_count=contact?self->down_count+1:0;
  if(self->down_count<2)return TRUE;
  self->present=TRUE;self->touch++;self->up_count=0;
  fpi_device_report_finger_status(FP_DEVICE(self),FP_FINGER_STATUS_PRESENT);
 }
 if(absent){
  if(++self->up_count>=2)release_touch(self);
  return TRUE;
 }
 self->up_count=0;
 if(contact && !self->pending){
  for(int i=0;i<4836;i++){double v=(difference[i]-low)*255/(high-low);normalized[i]=v<=0?0:v>=255?255:(guint8)v;}
  guint8 *out=NULL;size_t len=0;int count=ds_extract(normalized,4836,&out,&len);
  if(count<0)return FALSE;
  if(count>0) {
   GBytes *current=g_bytes_new_with_free_func(out,len,free,out);int score=0;
   if(self->candidate) {
    gsize previous_size;const guint8 *previous=g_bytes_get_data(self->candidate,&previous_size);
    score=ds_match(previous,previous_size,out,len);
    if(score<0){g_bytes_unref(current);return FALSE;}
   }
   self->stable_pairs=score>=8?self->stable_pairs+1:0;
   g_clear_pointer(&self->candidate,g_bytes_unref);self->candidate=current;
   /* Two agreeing consecutive pairs => three frames after contact settled.
    * This is capture stability, not the identity match threshold (still6). */
   if(self->stable_pairs>=2) {
    const char *folder=g_getenv("DAISY_SELECTED_DIR");
    if(folder && folder[0]){
     static const char header[]="P5\n78 62\n255\n";
     guint8 gray[sizeof(header)-1+sizeof(normalized)];
     memcpy(gray,header,sizeof(header)-1);
     memcpy(gray+sizeof(header)-1,normalized,sizeof(normalized));
     g_autofree char *filename=g_strdup_printf("%s/frame-%u.pgm",folder,self->stages+1);
     gboolean ok=g_file_set_contents_full(filename,(const char*)gray,sizeof(gray),G_FILE_SET_CONTENTS_CONSISTENT,0600,NULL);
     memset(gray,0,sizeof(gray));
     if(!ok)return FALSE;
     g_print("{\"event\":\"sample\",\"stage\":%u,\"sequence\":%u,\"features\":%d,\"stability\":%d,\"contrast\":%d}\n",
       self->stages+1,self->sequence,count,score,(int)(high-low));
    }
    self->pending=g_steal_pointer(&self->candidate);
    g_print("{\"event\":\"captured\"}\n");
   }
  } else {
   g_clear_pointer(&self->candidate,g_bytes_unref);self->stable_pairs=0;
  }
 }
 return TRUE;
}
static gboolean tick(gpointer data){
 DaisyLive *self=data;gint64 now=g_get_monotonic_time();
 if(now>self->deadline){self->tick=0;fail(self,g_error_new_literal(G_IO_ERROR,G_IO_ERROR_TIMED_OUT,"Goodix operation deadline"));return G_SOURCE_REMOVE;}
 if(self->inflight){
  struct dg_packet packet;ssize_t n=read(self->fd,&packet,sizeof(packet));
  if(n<0 && errno==EAGAIN)return G_SOURCE_CONTINUE;
  self->inflight=FALSE;
  if(n!=sizeof(packet) || GUINT32_FROM_LE(packet.magic)!=DG_MAGIC || GUINT32_FROM_LE(packet.version)!=1 ||
     GUINT32_FROM_LE(packet.sequence)!=++self->sequence || GINT32_FROM_LE(packet.status)!=0 ||
     GUINT32_FROM_LE(packet.length)!=DG_RAW_SIZE || GUINT32_FROM_LE(packet.flags)!=3 || packet.reserved){
   self->tick=0;fail(self,bad_event());return G_SOURCE_REMOVE;
  }
  if(!process(self,&packet)){self->tick=0;fail(self,bad_event());return G_SOURCE_REMOVE;}
  memset(&packet,0,sizeof(packet));
  if(self->fd<0)return G_SOURCE_REMOVE;
  self->next=now+160000;
 }
 if(now>=self->next){
  if(ioctl(self->fd,DG_CAPTURE)<0){self->tick=0;fail(self,g_error_new(G_IO_ERROR,g_io_error_from_errno(errno),"Goodix capture: %s",g_strerror(errno)));return G_SOURCE_REMOVE;}
  self->inflight=TRUE;
 }
 return G_SOURCE_CONTINUE;
}
static void start(FpDevice *dev){
 DaisyLive *self=(DaisyLive*)dev;clear_action(self);self->stages=0;self->touch=0;self->last_touch=0;self->sequence=0;
 self->templates=g_ptr_array_new_with_free_func((GDestroyNotify)g_bytes_unref);
 self->fd=open("/dev/daisy-goodix",O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
 struct stat st;
 if(self->fd<0 || fstat(self->fd,&st)<0 || !S_ISCHR(st.st_mode) || st.st_uid!=0){fail(self,g_error_new_literal(G_IO_ERROR,G_IO_ERROR_FAILED,"Cannot open Daisy capture device"));return;}
 self->deadline=g_get_monotonic_time()+90000000;self->next=0;
 fpi_device_report_finger_status(dev,FP_FINGER_STATUS_NEEDED);self->tick=g_timeout_add(10,tick,self);
}
static void dev_open(FpDevice *dev){
 DaisyLive *self=(DaisyLive*)dev;guint32 header[4];guint16 background[5120];struct stat st;
 int fd=open(fpi_device_get_virtual_env(dev),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);gboolean ok=FALSE;
 if(fd>=0 && fstat(fd,&st)==0 && S_ISREG(st.st_mode) && st.st_uid==getuid() && !(st.st_mode&077) && st.st_size==10256){
  if(read(fd,header,16)==16 && read(fd,background,10240)==10240 &&
     GUINT32_FROM_LE(header[0])==0x31424644 && GUINT32_FROM_LE(header[1])==1 && GUINT32_FROM_LE(header[2])==80 && GUINT32_FROM_LE(header[3])==64){
   ok=TRUE;for(int i=0;i<5120;i++){self->background[i]=GUINT16_FROM_LE(background[i]);if(self->background[i]>4095)ok=FALSE;}
  }
 }
 if(fd>=0)close(fd);
 fpi_device_open_complete(dev,ok?NULL:bad_event());
}
static void dev_close(FpDevice *dev){DaisyLive *self=(DaisyLive*)dev;clear_action(self);memset(self->background,0,sizeof(self->background));fpi_device_close_complete(dev,NULL);}
static void cancel(FpDevice *dev){fail((DaisyLive*)dev,g_error_new_literal(G_IO_ERROR,G_IO_ERROR_CANCELLED,"Goodix cancelled"));}
static void finalize(GObject *obj){DaisyLive *self=(DaisyLive*)obj;clear_action(self);G_OBJECT_CLASS(fpi_device_daisy_goodix_live_parent_class)->finalize(obj);}
static void fpi_device_daisy_goodix_live_init(DaisyLive *self){self->fd=-1;}
static void fpi_device_daisy_goodix_live_class_init(DaisyLiveClass *klass){
 FpDeviceClass *d=FP_DEVICE_CLASS(klass);G_OBJECT_CLASS(klass)->finalize=finalize;
 d->id=FP_COMPONENT;d->full_name="Daisy Goodix experimental live SIGFM";d->type=FP_DEVICE_TYPE_VIRTUAL;d->id_table=ids;
 d->nr_enroll_stages=7;d->scan_type=FP_SCAN_TYPE_PRESS;d->temp_hot_seconds=-1;
 d->open=dev_open;d->close=dev_close;d->enroll=start;d->verify=start;d->cancel=cancel;
 fpi_device_class_auto_initialize_features(d);
}
