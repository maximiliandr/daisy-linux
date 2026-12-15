// SPDX-License-Identifier: LGPL-2.1-or-later
// Private one-way live stream to gate.py. No decision or access to the bank.
// Reuses the Daisy live ABI, decoding and stable pair matcher from backend.c.
#include "daisy-template.h"
#include "daisy_goodix_abi.h"
#include <opencv2/core.hpp>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <errno.h>
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <memory>
#include <time.h>
static_assert(sizeof(dg_packet)==10616 && DS_WIDTH*DS_HEIGHT==4836);
static uint16_t bg[5120];
using Desc=std::unique_ptr<uint8_t,decltype(&free)>;
static int64_t stamp(){
    timespec t{};
    if(clock_gettime(CLOCK_BOOTTIME,&t))_exit(3);
    return t.tv_sec*1000000000LL+t.tv_nsec;
}
static void emit(char code,const uint8_t* image=nullptr) {
    // Only the anonymous stdout pipe created by the gate may receive an image.
    uint8_t event[9+4836];event[0]=code;
    auto t=stamp();memcpy(event+1,&t,8);
    if(image)memcpy(event+9,image,4836);
    size_t left=image?sizeof(event):9;
    for(auto p=event;left;){
        ssize_t n=write(1,p,left);
        if(n<=0)_exit(4);
        left-=n;p+=n;
    }
}
// Same image-quality test as service.clarity() on the normalized 78x62.
// A weak stable image is not the end of the contact. No bank, no matching here.
static bool clear_image(const uint8_t* a){
    int active=0,cell=0;
    double coherence[42];
    for(int y=1;y<61;y+=10)for(int x=4;x<74;x+=10){
        int sum=0,sq=0,xx=0,xy=0,yy=0;
        for(int v=y;v<y+10;v++)for(int i=v*78+x;i<v*78+x+10;i++){
            int n=a[i],dx=int(a[i+1])-a[i-1],dy=int(a[i+78])-a[i-78];
            sum+=n;sq+=n*n;xx+=dx*dx;yy+=dy*dy;xy+=dx*dy;
        }
        active+=sq*100-sum*sum>6250000;
        coherence[cell++]=std::hypot(double(xx-yy),2.*xy)/std::max(1,xx+yy);
    }
    std::sort(coherence,coherence+42);
    return active>=36 && std::nearbyint(50.*(coherence[20]+coherence[21]))>=76;
}

struct Contact {
    bool down=false,done=false,weak_stable=false;
    int pairs=0;
    int64_t start=0;
    Desc prev{nullptr,free};size_t len=0;
    void reset(){prev.reset();len=0;pairs=0;}
    bool step(const dg_packet &p){
        int pixels[5120],diff[4836],order[4836];uint8_t norm[4836];
        for(int x=0;x<80;x++)for(int k=0;k<96;k+=6){
            const auto b=p.raw+x*132+k;int i=k/6*320+x;
            pixels[i]=b[1]|((b[0]&15)<<8);
            pixels[i+80]=(b[0]>>4)|(b[3]<<4);
            pixels[i+160]=b[2]|((b[5]&15)<<8);
            pixels[i+240]=(b[5]>>4)|(b[4]<<4);
        }
        int n=0;
        for(int y=1;y<63;y++)for(int x=1;x<79;x++)diff[n++]=bg[y*80+x]-pixels[y*80+x];
        memcpy(order,diff,sizeof(order));std::sort(order,order+n);
        double lo=.3*order[96]+.7*order[97],hi=.7*order[4738]+.3*order[4739];
        if(hi-lo<75){
            if(down){
                if(!done && weak_stable){emit('Q');done=true;}
                emit(done?'U':'S');down=done=weak_stable=false;reset();
            }
            return true;
        }
        if(done)return true;
        if(down && stamp()-start>1900000000LL){
            emit(weak_stable?'Q':'B');done=true;reset();return true;
        }
        if(hi-lo<150){reset();return true;}
        if(!down){down=true;start=stamp();emit('D');}
        for(int i=0;i<n;i++)norm[i]=std::clamp((diff[i]-lo)*255/(hi-lo),0.,255.);
        const bool sharp=clear_image(norm);
        if(weak_stable&&!sharp&&stamp()-start>950000000LL){
            emit('Q');done=true;reset();return true;
        }
        uint8_t *raw=nullptr;size_t bytes=0;
        int nfeat=ds_extract(norm,sizeof(norm),&raw,&bytes);
        Desc feat(raw,free);
        if(nfeat<0)return false;
        if(!nfeat){reset();return true;}
        if(!feat || bytes>DS_MAX_BLOB)return false;
        int s=prev?ds_match(prev.get(),len,feat.get(),bytes):0;
        if(s<0)return false;
        pairs=s>=8?pairs+1:0;prev=std::move(feat);len=bytes;
        // Never issue two decisions while a finger stays on the reader.
        if(pairs>=2 && stamp()-start>=140000000LL){
            if(!sharp){weak_stable=true;return true;}
            emit('F',norm);done=true;reset();
        }
        return true;
    }
};
static bool background(){
    int f=open("/run/daisy-fingerprint/store/background.bin",O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
    if(f<0)return false;
    struct stat st{};uint32_t h[4];
    bool good=!fstat(f,&st)&&S_ISREG(st.st_mode)&&!st.st_uid&&!(st.st_mode&077)&&st.st_size==10256&&
        read(f,h,sizeof(h))==sizeof(h)&&h[0]==0x31424644&&h[1]==1&&h[2]==80&&h[3]==64&&
        read(f,bg,sizeof(bg))==sizeof(bg)&&*std::max_element(bg,bg+5120)<=4095;
    close(f);return good;
}
static bool stream(int fd){
    Contact c;uint32_t seq=0;
    emit('R');
    while(true){
        if(ioctl(fd,DG_CAPTURE)<0)return false;
        pollfd pf[]={{0,POLLIN,0},{fd,POLLIN,0}};
        if(poll(pf,2,3200)<=0)return false;
        if(pf[0].revents){ioctl(fd,DG_CANCEL);return true;}
        dg_packet p{};
        if(pf[1].revents!=POLLIN && pf[1].revents!=(POLLIN|POLLRDNORM))return false;
        if(read(fd,&p,sizeof(p))!=sizeof(p)||p.magic!=DG_MAGIC||p.version!=1||p.sequence!=++seq||
           p.status||p.flags!=3||p.length!=DG_RAW_SIZE||p.reserved||(p.hwid>>8)!=0x220f||!c.step(p))return false;
        if(seq%5==0)emit('P');
        int delay=!c.down?85:c.done?(stamp()-c.start<2400000000LL?16:80):35;
        int rc=poll(pf,1,delay);
        if(rc<0)return false;
        if(rc)return true;
    }
}
int main(int argc,char** argv) try {
    rlimit lim{0,0};if(setrlimit(RLIMIT_CORE,&lim))return 2;
    cv::setNumThreads(1);
    // Standalone health check uses synthetic texture, no sensor or disk samples.
    if(argc==2 && !strcmp(argv[1],"--check")){
        uint8_t img[4836];for(int i=0;i<4836;i++)img[i]=(i*i/17+i*23+i/78*11)%251;
        uint8_t* out=nullptr;size_t len=0;
        int n=ds_extract(img,sizeof(img),&out,&len);Desc desc(out,free);
        return (n>0 && desc && ds_match(out,len,out,len)>=8)?0:7;
    }
    struct stat st{};
    if(argc!=1||getuid()!=0||fstat(0,&st)||!S_ISFIFO(st.st_mode)||
       fstat(1,&st)||!S_ISFIFO(st.st_mode)||!background())return 2;
    int fd=open("/dev/daisy-goodix",O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
    if(fd<0||fstat(fd,&st)||!S_ISCHR(st.st_mode)||st.st_uid||(st.st_mode&077))return 3;
    bool ok=stream(fd);
    return !close(fd)&&ok?0:4;
} catch(...) {return 6;}
