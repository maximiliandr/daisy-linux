// SPDX-License-Identifier: LGPL-2.1-or-later
// Offline labelled data only. No sensor, authentication service or file input.
#include "sigfm.h"
#include "img-info.hpp"
#include <opencv2/features2d.hpp>
#include <opencv2/imgproc.hpp>
#include <array>
#include <memory>
#include <atomic>
#include <cstdio>
#include <pthread.h>
#include <sys/resource.h>

using Info = std::unique_ptr<SigfmImgInfo>;

#include <cmath>
#include <algorithm>
// Bounded score matrix. Query orientations are independent; templates always use 0.
// Only numeric diagnostics cross the pipe. No hardware, filenames or login API.
#include <vector>
#include <thread>
#include <cmath>
constexpr int angles[]{0,-12,12,-6,6,-18,18,-24,24,-30,30};
template<class F> void parallel(int n, F task) {
    std::atomic<int> next{0};
    std::atomic<bool> bad{false};
    auto worker=[&](){
        try{
            for(;;){
                int j=next++;
                if(j>=n||bad)break;
                task(j);
            }
        }catch(...){bad=true;}
    };
    std::vector<std::thread> v;
    try{for(int j=1;j<std::min(n,4);j++)v.emplace_back(worker);}catch(...){}
    worker();
    for(auto& t:v)t.join();
    if(bad)throw 1;
}
// SIGFM algorithm for libfprint

// Copyright (C) 2022 Matthieu CHARETTE
// Copyright (c) 2022 Natasha England-Elbro
// Copyright (c) 2022 Timur Mangliev

// This library is free software; you can redistribute it and/or
// modify it under the terms of the GNU Lesser General Public
// License as published by the Free Software Foundation; either
// version 2.1 of the License, or (at your option) any later version.

// This library is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
// Lesser General Public License for more details.

// You should have received a copy of the GNU Lesser General Public
// License along with this library; if not, write to the Free Software
// Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
//


#include <arm_neon.h>
#include <limits>
#include <tuple>
// With a single orientation per point and minDistance > 2 the competing
// neighbour is the second descriptor. Compute each pair only once.
static constexpr double distance_match=.75;
struct Two {
    int first=INT_MAX,second=INT_MAX,idx=-1;
    inline void push(int d,int j){
        if(d<first){second=first;first=d;idx=j;}
        else if(d<second)second=d;
    }
    inline cv::DMatch result(int j)const{
        float d=std::sqrt(float(first));
        return idx>=0 && second!=INT_MAX && d<distance_match*std::sqrt(float(second))
            ?cv::DMatch(j,idx,d):cv::DMatch(-1,-1,0);
    }
};
static inline int dist128(const unsigned char* a,const unsigned char* b){
    uint32x4_t lo=vdupq_n_u32(0),hi=vdupq_n_u32(0);
    for(int k=0;k<128;k+=16){
        uint8x16_t d=vabdq_u8(vld1q_u8(a+k),vld1q_u8(b+k));
        uint8x8_t l=vget_low_u8(d);
        lo=vpadalq_u16(lo,vmull_u8(l,l));
        hi=vpadalq_u16(hi,vmull_high_u8(d,d));
    }
    return int(vaddvq_u32(vaddq_u32(lo,hi)));
}
static int fastscore(SigfmImgInfo* frame,SigfmImgInfo* enrolled){
 try {
    auto &a=frame->descriptors,&b=enrolled->descriptors;
    std::vector<Two> af(a.rows),bf(b.rows);
    for(int i=0;i<a.rows;i++){
        const auto* p=a.ptr<unsigned char>(i);
        for(int j=0;j<b.rows;j++){
            int d=dist128(p,b.ptr<unsigned char>(j));
            af[i].push(d,j);
            bf[j].push(d,i);
        }
    }
    std::vector<cv::DMatch> forward,backward;
    forward.reserve(a.rows);backward.reserve(b.rows);
    for(int i=0;i<a.rows;i++)forward.push_back(af[i].result(i));
    for(int j=0;j<b.rows;j++)backward.push_back(bf[j].result(j));
  std::vector<cv::DMatch> candidates;
  for(const auto &m:forward) {
   if(m.queryIdx<0) continue;
   const auto &r=backward.at(m.trainIdx);
   if(r.queryIdx<0 || cv::norm(frame->keypoints.at(m.queryIdx).pt-frame->keypoints.at(r.trainIdx).pt)>=2) continue;
   candidates.push_back(m);
  }
  std::sort(candidates.begin(),candidates.end(),[](auto &a,auto &b){
   return std::tie(a.distance,a.queryIdx,a.trainIdx)<std::tie(b.distance,b.queryIdx,b.trainIdx);
  });
  struct Pair { cv::Point2d a,b; };
  std::vector<Pair> matches;
  for(const auto &m:candidates) {
   Pair p{frame->keypoints.at(m.queryIdx).pt,enrolled->keypoints.at(m.trainIdx).pt};
   bool duplicate=false;
   for(const auto &q:matches) if(cv::norm(p.a-q.a)<2 || cv::norm(p.b-q.b)<2) {duplicate=true;break;}
   if(!duplicate) matches.push_back(p);
   if(matches.size()==256) break;
  }

  if(matches.size()<4) return 0;
  int best=0;
  for(size_t i=0;i<matches.size();++i) for(size_t j=i+1;j<matches.size();++j) {
   auto da=matches[j].a-matches[i].a,db=matches[j].b-matches[i].b;
   double denom=da.dot(da);if(denom<64 || db.dot(db)<64) continue;
   double u=da.dot(db)/denom,v=(da.x*db.y-da.y*db.x)/denom;
   double scale=std::hypot(u,v);if(scale<.85 || scale>1.15) continue;
   cv::Point2d translation=matches[i].b-cv::Point2d(u*matches[i].a.x-v*matches[i].a.y,v*matches[i].a.x+u*matches[i].a.y);
   std::vector<cv::Point2f> src,dst;
   for(const auto &p:matches) {
    auto projected=cv::Point2d(u*p.a.x-v*p.a.y,v*p.a.x+u*p.a.y)+translation;
    double error=cv::norm(projected-p.b);
    if(error<=2 && error/scale<=2){src.push_back(p.a);dst.push_back(p.b);}
   }

   if((int)src.size()<=best || src.size()<4) continue;
   std::vector<cv::Point2f> ha,hb;cv::convexHull(src,ha);cv::convexHull(dst,hb);
   if(cv::contourArea(ha)<78*62*.025 || cv::contourArea(hb)<78*62*.025) continue;
   auto a=cv::boundingRect(src),b=cv::boundingRect(dst);
   if(a.width<10 || a.height<10 || b.width<10 || b.height<10) continue;
   best=(int)src.size();
  }
  return best;
 } catch(...) {return -1;}
}



static Info extract(const cv::Mat& img, int angle,int profile) {
    std::vector<cv::Point2f> corners;
    cv::goodFeaturesToTrack(img,corners,240,.008,2.1,cv::Mat(),3);
    std::vector<cv::KeyPoint> pts;
    for (auto p: corners) pts.emplace_back(p,profile==2?2.0f:2.6f,angle);
    auto sift=cv::SIFT::create(0,3,.035,16,1.6);
    cv::Mat descriptors;
    if (!pts.empty()) sift->compute(img,pts,descriptors);
    if(!descriptors.empty()){
        if(descriptors.type()!=CV_32F||descriptors.cols!=128||int(pts.size())!=descriptors.rows)throw 1;
        cv::Mat quant,test;
        descriptors.convertTo(quant,CV_8U);
        quant.convertTo(test,CV_32F);
        if(cv::norm(descriptors,test,cv::NORM_INF)!=0)throw 1;
        for(size_t i=0;i<pts.size();i++)for(size_t j=0;j<i;j++){
            auto d=pts[i].pt-pts[j].pt;
            if(d.dot(d)<4.)throw 1;
        }
        descriptors=quant;
    }
    return Info(new SigfmImgInfo{pts,descriptors});
}


int main() try {
    rlimit lim{0,0}; if(setrlimit(RLIMIT_CORE,&lim))return 1;
    cv::setNumThreads(1);
    int nt=getchar(),nq=getchar(),na=getchar(),profile=getchar();
    if(nt<1||nt>40||nq<1||nq>64||(na!=5&&na!=11)||profile<0||profile>2)return 2;
    std::vector<cv::Mat> raw(nt+nq);
    for(auto& img:raw){
        img.create(62,78,CV_8U);
        if(fread(img.data,1,4836,stdin)!=4836)return 3;
        if(profile==1){
            cv::Mat bg;
            cv::GaussianBlur(img,bg,cv::Size(),4.0);
            cv::addWeighted(img,1.15,bg,-1.15,128.,img);
        }
    }
    if(getchar()!=EOF||ferror(stdin))return 3;
    std::vector<Info> refs(nt);
    parallel(nt,[&](int i){refs[i]=extract(raw[i],0,profile);});
    constexpr int batch=4;
    for(int base=0;base<nq;base+=batch){
        int count=std::min(nq-base,batch);
        std::vector<Info> queries(count*na);
        parallel(count*na,[&](int i){queries[i]=extract(raw[nt+base+i/na],angles[i%na],profile);});
        std::vector<int> scores(count*nt*na);
        parallel(count*nt*na,[&](int i){
            auto& x=queries[(i/na/nt)*na+i%na];
            auto& y=refs[(i/na)%nt];
            int score=(!x||!y||x->descriptors.rows<2||y->descriptors.rows<2)?0:fastscore(x.get(),y.get());
            if(score<0||score>240)throw 1;
            scores[i]=score;
        });
        for(int i=0;i<count*nt*na;++i)
            if(std::printf("%d%c",scores[i],i%na==na-1?'\n':' ')<0)return 5;
    }
    return std::fflush(stdout)?6:0;
}catch(...){return 7;}
