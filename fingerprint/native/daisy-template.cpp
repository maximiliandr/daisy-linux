/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Bounded, versioned little-endian wrapper for the experimental SIGFM profile.
 * Does not use upstream SIGFM's native binary deserializer.
 */
#include "daisy-template.h"
#include "sigfm.h"
#include "img-info.hpp"
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <memory>
#include <limits>
static_assert(sizeof(float)==4 && std::numeric_limits<float>::is_iec559);
static uint32_t rd(const uint8_t *p) {return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);}
static void wr(uint8_t *p,uint32_t v) {for(int i=0;i<4;i++)p[i]=uint8_t(v>>(8*i));}
static float rf(const uint8_t *p) {uint32_t u=rd(p);float f;std::memcpy(&f,&u,4);return f;}
static void wf(uint8_t *p,float f) {uint32_t u;std::memcpy(&u,&f,4);wr(p,u);}
int ds_validate(const uint8_t *p,size_t n) {
 if(!p || n<20 || n>DS_MAX_BLOB || rd(p)!=0x31465344 || rd(p+4)!=1 || rd(p+8)!=DS_WIDTH || rd(p+12)!=DS_HEIGHT)return -1;
 uint32_t count=rd(p+16);if(count<4 || count>DS_MAX_POINTS || n!=20+size_t(count)*528)return -1;
 for(uint32_t i=0;i<count;i++) {
  const uint8_t *q=p+20+i*528;float values[132];
  for(int j=0;j<132;j++){values[j]=rf(q+4*j);if(!std::isfinite(values[j]))return -1;}
  if(values[0]<0 || values[0]>=DS_WIDTH || values[1]<0 || values[1]>=DS_HEIGHT || values[2]<=0 || values[2]>256 || values[3]<0 || values[3]>=360)return -1;
  double sum=0;for(int j=4;j<132;j++){if(values[j]<0 || values[j]>512)return -1;sum+=values[j];}
  if(sum<=0)return -1;
 }
 return int(count);
}
static std::unique_ptr<SigfmImgInfo> decode(const uint8_t *p,size_t n) {
 int count=ds_validate(p,n);if(count<0)return {};
 auto info=std::make_unique<SigfmImgInfo>();info->descriptors.create(count,128,CV_32F);
 for(int i=0;i<count;i++) {
  const uint8_t *q=p+20+i*528;
  info->keypoints.emplace_back(rf(q),rf(q+4),rf(q+8),rf(q+12));
  for(int j=0;j<128;j++) info->descriptors.ptr<float>(i)[j]=rf(q+16+j*4);
 }
 return info;
}
int ds_extract(const uint8_t *pixels,size_t length,uint8_t **out,size_t *out_length) {
 if(!out || !out_length)return -1;
 *out=nullptr;*out_length=0;
 if(!pixels || length!=DS_WIDTH*DS_HEIGHT)return -1;
 try {
  std::unique_ptr<SigfmImgInfo> info(sigfm_extract(pixels,DS_WIDTH,DS_HEIGHT));
  size_t count=info->keypoints.size();if(count<4)return 0;if(count>DS_MAX_POINTS)return -1;
  size_t n=20+count*528;auto *p=static_cast<uint8_t*>(std::malloc(n));if(!p)return -1;
  wr(p,0x31465344);wr(p+4,1);wr(p+8,DS_WIDTH);wr(p+12,DS_HEIGHT);wr(p+16,uint32_t(count));
  for(size_t i=0;i<count;i++) {
   uint8_t *q=p+20+i*528;auto k=info->keypoints[i];wf(q,k.pt.x);wf(q+4,k.pt.y);wf(q+8,k.size);wf(q+12,k.angle);
   for(int j=0;j<128;j++)wf(q+16+j*4,info->descriptors.ptr<float>(int(i))[j]);
  }
  if(ds_validate(p,n)<0){std::free(p);return -1;}*out=p;*out_length=n;return int(count);
 }catch(...){return -1;}
}
int ds_match(const uint8_t *a,size_t na,const uint8_t *b,size_t nb) {
 try{auto x=decode(a,na),y=decode(b,nb);if(!x || !y)return -1;return sigfm_match_score(x.get(),y.get());}catch(...){return -1;}
}
