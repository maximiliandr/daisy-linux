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

#include "sigfm.h"
#include "binary.hpp"
#include "img-info.hpp"

#include "opencv2/core/persistence.hpp"
#include "opencv2/core/types.hpp"
#include "opencv2/features2d.hpp"
#include "opencv2/imgcodecs.hpp"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>

#include <opencv2/imgproc.hpp>
#include <set>
#include <cstring>
#include <cmath>
#include <memory>
#include <vector>

namespace bin {

template<>
struct serializer<SigfmImgInfo> : public std::true_type {
    static void serialize(const SigfmImgInfo& info, stream& out)
    {
        out << info.keypoints << info.descriptors;
    }
};

template<>
struct deserializer<SigfmImgInfo> : public std::true_type {
    static SigfmImgInfo deserialize(stream& in)
    {
        SigfmImgInfo info;
        in >> info.keypoints >> info.descriptors;
        return info;
    }
};
} // namespace bin

namespace {
constexpr auto distance_match = 0.75;
constexpr auto length_match = 0.05;
constexpr auto angle_match = 0.05;
constexpr auto min_match = 5;
struct match {
    cv::Point2i p1;
    cv::Point2i p2;
    match(cv::Point2i ip1, cv::Point2i ip2) : p1{ip1}, p2{ip2} {}
    match() : p1{cv::Point2i(0, 0)}, p2{cv::Point2i(0, 0)} {}
    bool operator==(const match& right) const
    {
        return std::tie(this->p1, this->p2) == std::tie(right.p1, right.p2);
    }
    bool operator<(const match& right) const
    {
        return (this->p1.y < right.p1.y) ||
               ((this->p1.y == right.p1.y) && this->p1.x < right.p1.x);
    }
};
struct angle {
    double cos;
    double sin;
    match corr_matches[2];
    angle(double cos_, double sin_, match m1, match m2)
        : cos{cos_}, sin{sin_}, corr_matches{m1, m2}
    {
    }
};
} // namespace

SigfmImgInfo* sigfm_copy_info(SigfmImgInfo* info) { return new SigfmImgInfo{*info}; }

int sigfm_keypoints_count(SigfmImgInfo* info) { return info->keypoints.size(); }
unsigned char* sigfm_serialize_binary(SigfmImgInfo* info, int* outlen)
{
    bin::stream s;
    s << *info;
    *outlen = s.size();
    return s.copy_buffer();
}

SigfmImgInfo* sigfm_deserialize_binary(const unsigned char* bytes, int len)
{
    try {
        bin::stream s{bytes, bytes + len};
        auto info = std::make_unique<SigfmImgInfo>();
        s >> *info;
        return info.release();
    }
    catch (const std::exception&) {
        return nullptr;
    }
}

SigfmImgInfo* sigfm_extract(const SigfmPix* pix, int width, int height)
{
    cv::Mat img;
    img.create(height, width, CV_8UC1);
    std::memcpy(img.data, pix, width * height);
    const auto roi = cv::Mat::ones(cv::Size{img.size[1], img.size[0]}, CV_8UC1);
    std::vector<cv::KeyPoint> pts;

    cv::Mat descs;
    cv::SIFT::create()->detectAndCompute(img, roi, pts, descs);
    std::vector<cv::KeyPoint> extra_pts; cv::Mat extra_descs;
    cv::SIFT::create(0,6,0.04,10,1.6)->detectAndCompute(img, roi, extra_pts, extra_descs);
    pts.insert(pts.end(),extra_pts.begin(),extra_pts.end());
    if(!extra_descs.empty()) descs.push_back(extra_descs);

    auto* info = new SigfmImgInfo{pts, descs};
    return info;
}

// Experimental matcher: SIFT unchanged, replace vector-pair vote count with
// unique reciprocal correspondences supporting one similarity transform.
// Score is a UNIQUE POINT COUNT, not the legacy SIGFM score. Not calibrated
// for authentication. Geometry constants are for the 78x62 development input.
int sigfm_match_score(SigfmImgInfo* frame, SigfmImgInfo* enrolled)
{
 try {
  if (!frame || !enrolled || frame->descriptors.rows<2 || enrolled->descriptors.rows<2) return 0;
  auto bfm=cv::BFMatcher::create();
  // The competing nearest neighbour must be a different spatial point,
  // not another orientation of the same SIFT point.
  auto nearest=[&](SigfmImgInfo *a,SigfmImgInfo *b) {
   std::vector<std::vector<cv::DMatch>> knn;
   bfm->knnMatch(a->descriptors,b->descriptors,knn,std::min(16,b->descriptors.rows));
   std::vector<cv::DMatch> accepted(a->keypoints.size(),cv::DMatch(-1,-1,0));
   for(const auto &m:knn) {
    if(m.size()<2) continue;
    auto best=b->keypoints.at(m[0].trainIdx).pt;
    for(size_t k=1;k<m.size();++k) {
     if(cv::norm(best-b->keypoints.at(m[k].trainIdx).pt)<2) continue;
     if(m[0].distance<distance_match*m[k].distance) accepted.at(m[0].queryIdx)=m[0];
     break;
    }
   }
   return accepted;
  };
  auto forward=nearest(frame,enrolled),backward=nearest(enrolled,frame);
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

void sigfm_free_info(SigfmImgInfo* info) { delete info; }
