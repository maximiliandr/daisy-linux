// SPDX-License-Identifier: GPL-2.0-only
#include "light_bus.hpp"
#include <cassert>
#include <iostream>
using namespace camera_light;

struct Fake {
    Sample s{0, true, false, true};
    unsigned writes = 0;
    bool rejected = false, missed = false, race = false;
    Sample read() const {return s;}
    Result change(bool on, uint32_t observed) {
        if (race) {
            ++s.serial;
            s.on = true;
        }
        if (observed != s.serial || rejected) return {s, false};
        ++writes;
        ++s.serial;
        s.on = on;
        return {missed ? Sample{} : s, true};
    }
};
int main() {
    const std::string common = "ready=1 asleep=0 blocked=0 on=0 idle=1 serial=";
    auto a=parse(common+"173 rc=0 fault=0 offset=-1 limit=0");
    assert(a.serial==173 && a.valid && !a.on && a.usable);
    for (const char *i: {"","1.2","-1","4294967296","1 serial=2","1 ready=1","1 idle=bad"}) {
        assert(!parse(common+i).valid);
    }
    assert(!parse("ready=1 serial=3 on=1").valid);
    assert(!parse("ready=1 serial=3 on=0 idle=1 blocked=1 asleep=0").usable);
    Fake d;
    Lease l;
    assert(l.apply('~',d)==Light::Off);
    assert(l.apply('+',d)==Light::Owned);
    d.s.serial+=2; // panel off, on
    assert(l.apply('~',d)==Light::Other);
    assert(l.apply('+',d)==Light::Other);
    assert(d.s.on && d.writes==1);
    assert(l.apply('-',d)==Light::Off);
    d.race=true;
    assert(l.apply('+',d)==Light::Other);
    assert(!l.held()&&d.s.on);
    d.race=false;
    d.s.on=false;
    d.rejected=true;
    assert(l.apply('+',d)==Light::Off && !l.held());
    d.rejected=false;
    d.missed=true;
    assert(l.apply('+',d)==Light::Unavailable&&l.held());
    d.missed=false;
    assert(l.apply('~',d)==Light::Off&&!l.held());
    d.s.serial=UINT32_MAX;
    assert(l.apply('+',d)==Light::Owned);
    d.s.on=false;
    d.s.serial+=1;
    assert(l.update(d.read())==Light::Off&&!l.held());
    for (int i=0;i<5000;i++) {
        assert(l.apply('+',d)==Light::Owned);
        assert(l.apply('~',d)==Light::Off);
    }
    for (int mode=0;mode<5;mode++) {
        int p[2];
        assert(!socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,p));
        d.s.on=mode==1;
        std::thread helper([&] {assert(!serve(p[1],d));close(p[1]);});
        auto get=[&]{
            Packet data{};
            assert(recv(p[0],&data,sizeof(data),0)==sizeof(data));
            return Light(data.state);
        };
        assert(get()==(mode==1?Light::Other:Light::Off));
        assert(send(p[0],"+",1,0)==1);
        assert(get()==(mode==1?Light::Other:Light::Owned));
        if (mode==2) assert(send(p[0],"Z",1,0)==1);
        if (mode==3) assert(send(p[0],"++",2,0)==2);
        if (mode==4) {
            assert(send(p[0],"~",1,0)==1);
            assert(get()==Light::Off);
        }
        close(p[0]); // abrupt end
        helper.join();
        assert(d.s.on==(mode==1));
    }
    Shot shot;
    int count=0;
    auto capture=[&](int angle,bool full){++count;assert(angle==270&&full);return true;};
    shot.begin(270,true,100);
    assert(shot.advance(200,Light::Off,false,1,true,false,capture)==Shot::Wait);
    assert(shot.advance(300,Light::Owned,true,20,true,false,capture)==Shot::Wait);
    assert(shot.advance(400,Light::Owned,true,31,true,false,capture)==Shot::Wait);
    assert(count==0);
    assert(shot.advance(500,Light::Owned,true,32,true,false,capture)==Shot::Wait);
    assert(count==1);
    assert(shot.advance(600,Light::Owned,true,32,true,false,capture)==Shot::Wait);
    assert(shot.advance(700,Light::Owned,true,33,false,true,capture)==Shot::Wait);
    assert(shot.advance(900,Light::Owned,true,42,true,false,capture)==Shot::Finished);
    assert(count==1&&!shot.pending());
    shot.begin(270,true,1000);
    assert(shot.advance(1200,Light::Off,true,56,true,false,capture)==Shot::Cancel);
    shot.begin(270,true,1300);
    assert(shot.advance(4000001400ULL,Light::Off,false,60,true,false,capture)==Shot::Cancel);
    assert(count==1&&!shot.pending());
    std::cout<<"LIGHT_LOGIC_PASS cycles=5000 ipc=5 photos="<<count<<'\n';
}
