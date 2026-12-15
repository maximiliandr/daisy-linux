// SPDX-License-Identifier: LGPL-2.1-or-later
// Private stdin/stdout only. Bank immutable for one run. Same descriptors,
// all rotations and scores as the pinned single-call implementation.
#define main pinned_score_main
#include "pinned.cpp"
#undef main
#include <unistd.h>
#include <sys/prctl.h>
#include <signal.h>
static void read_image(cv::Mat& img){
    img.create(62,78,CV_8U);
    if(fread(img.data,1,4836,stdin)!=4836)throw 1;
}
int main() try {
    rlimit lim{0,0};
    if(setrlimit(RLIMIT_CORE,&lim)||prctl(PR_SET_DUMPABLE,0)||prctl(PR_SET_PDEATHSIG,SIGTERM))return 1;
    alarm(12);
    cv::setNumThreads(1);
    int nt=getchar(),nq=getchar(),na=getchar(),profile=getchar();
    if(nt<1||nt>40||nq<1||nq>64||na!=5||profile!=0)return 2;
    std::vector<cv::Mat> imgs(nt);
    for(auto& m:imgs)read_image(m);
    std::vector<Info> refs(nt);
    parallel(nt,[&](int i){refs[i]=extract(imgs[i],0,0);});
    for(auto& m:imgs)m.setTo(0);
    imgs.clear();
    if(puts("READY")<0||fflush(stdout))return 3;
    for(int q=0;q<nq;q++){
        alarm(12);
        cv::Mat img;
        read_image(img);
        std::vector<Info> test(na);
        parallel(na,[&](int j){test[j]=extract(img,angles[j],0);});
        img.setTo(0);
        std::vector<int> scores(nt*na);
        parallel(nt*na,[&](int j){
            auto& x=test[j%na];auto& y=refs[j/na];
            int s=(x->descriptors.rows<2||y->descriptors.rows<2)?0:fastscore(x.get(),y.get());
            if(s<0||s>240)throw 1;
            scores[j]=s;
        });
        for(auto& f:test)f->descriptors.setTo(0);
        if(printf("%d",q)<0)return 4;
        for(int s:scores)if(printf(" %d",s)<0)return 4;
        if(puts("")<0||fflush(stdout))return 4;
    }
    for(auto& f:refs)f->descriptors.setTo(0);
    if(getchar()!=EOF||ferror(stdin))return 5;
    return 0;
}catch(...){return 6;}
