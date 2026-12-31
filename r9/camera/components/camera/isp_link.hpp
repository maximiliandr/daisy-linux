// SPDX-License-Identifier: GPL-2.0-only
// Private one-way NV12 feed. The UI cannot ask for custom sensor settings.
#pragma once
#include <array>
#include <cstring>
#include <cstdlib>
#include <string>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <cerrno>
#include <cstdint>
#include <vector>

namespace daisy_isp {
inline void require(bool ok, const char *s) {
    if (!ok) throw std::runtime_error(s);
}
inline int number(const char *key, int fallback = -1) {
    const char *s = std::getenv(key);
    if (!s || !*s) return fallback;
    char *tail = nullptr;
    long n = std::strtol(s, &tail, 10);
    require(!*tail && n >= 0 && n < 1 << 20, "ISP argument");
    return int(n);
}
struct Mode {
    int id = 40;
    bool front() const { return id == 41 || id == 43; }
    bool secondary() const { return id==47; }
    bool fixed() const { return front() || secondary(); }
    bool on() const { return (id >= 42 && id <= 45) || id == 47; }
    bool fast() const { return id == 45; }
    int width() const { return !on() ? 0 : id == 44 ? 1920 : 1280; }
    int height() const { return width() / 4 * 3; }
    int videoHeight() const { return width() / 16 * 9; }
    size_t length() const { return width()*height()*3/2 + (fixed()?32:64); }
};
inline bool allowed(int n) {
    const char *s = std::getenv("DAISY_CAPTURE_LIST");
    if (!s) return n==40 || n==41;
    return n>=40 && n<=47 && n!=46 && ("," + std::string(s) + ",").find(","+std::to_string(n)+",")!=std::string::npos;
}
// A full-width, centred 16:9 window. Both Y and UV offsets are even.
// No RGB round trip or resizing before the hardware encoder.
inline void crop(const uint8_t *p, int w, int h, std::vector<uint8_t> &out) {
    require((w==1280||w==1920) && h==w*3/4, "ISP dimensions");
    const int dh=w/16*9;
    const int top=(h-dh)/2;
    require(top%2==0, "ISP chroma alignment");
    out.resize(size_t(w)*dh*3/2);
    std::memcpy(out.data(), p + top*w, dh*w);
    std::memcpy(out.data()+dh*w, p + h*w + (top/2)*w, (dh/2)*w);
}
struct Event { uint32_t slot, seq; uint64_t stamp; };
static_assert(sizeof(Event)==16);
struct Frame {
    const uint8_t *p;
    uint32_t seq;
    uint64_t stamp;
    uint16_t flags, pos;
};
// Rear ISP frames carry the driver's visibility.h bits. A decision can be
// negative. Only a positive lock belongs in the in-focus indication.
enum class Focus { Waiting, Scanning, Locked, LowDetail, Failed };
struct StillFocus {
    static constexpr unsigned Visible=0x100, Scanning=0x200, Locked=0x400,
                              Aborted=0x800, Decided=0x2000;
    Focus state=Focus::Waiting;
    bool pending=false;
    uint64_t start=0, lastReturn=0;

    // Called only on the ISP thread. Never stall the producer or recording.
    constexpr bool frame(unsigned seq, unsigned flags, uint64_t now, bool pressed) {
        if (pressed) {
            start=now;
            pending=true;
        }
        if (flags & Locked) state=Focus::Locked;
        else if (flags & Scanning) state=Focus::Scanning;
        else if (flags & (Aborted | Decided)) {
            // A failed scan may park the lens back at its retained position.
            lastReturn=now;
            state=Focus::Failed;
        } else if (seq<20) state=Focus::Waiting;
        else if (!(flags & Visible)) state=Focus::LowDetail;
        else if (state!=Focus::Failed) state=Focus::Waiting;

        if (!pending) return false;
        // Warm-up through frame 20 and a complete 8 x 7/30 (or 14/60)
        // search fit inside the hard limit. A dark wall should not cost a scan.
        const auto elapsed=now-start;
        if (state!=Focus::Locked && elapsed<2900000000ULL) {
            if (state==Focus::Scanning || seq<20) return false;
            if (lastReturn && now-lastReturn<150000000ULL) return false;
            if (state==Focus::Waiting && elapsed<1600000000ULL) return false;
            if (state==Focus::LowDetail && elapsed<320000000ULL) return false;
        }
        pending=false;
        return true;
    }
};
class Link {
    int sock=-1;
    bool active=false;
    // Each pause queues a separate fence. A quick second pause may arrive
    // before the first restart has drained the previous generation.
    unsigned pauseFences=0;
    const uint8_t *map=nullptr;
    size_t bytes=0;
    uint32_t last=0;
    bool sendByte(uint8_t c) {
        ssize_t n;
        do n = ::send(sock,&c,1,MSG_NOSIGNAL|MSG_DONTWAIT); while (n<0 && errno==EINTR);
        return n==1;
    }
public:
    Mode mode;
    Link()=default;
    Link(const Link&)=delete;
    ~Link() {
        if (sock>=0) ::close(sock);
        if (map) ::munmap(const_cast<uint8_t*>(map),bytes);
    }
    void init(int id) {
        mode.id=id;
        require(allowed(id), "ISP mode unavailable");
        if(!mode.on()) return;
        int s=number("DAISY_ISP_SOCKET"),ro=number("DAISY_ISP_MEMORY");
        require(s>=3 && ro>=3 && s!=ro, "ISP descriptors");
        require(!fcntl(s,F_SETFD,FD_CLOEXEC)&&!fcntl(ro,F_SETFD,FD_CLOEXEC), "ISP cloexec");
        int type=0;
        socklen_t size=sizeof(type);
        struct stat st{};
        bytes=mode.length()*4;
        require(!getsockopt(s,SOL_SOCKET,SO_TYPE,&type,&size) && type==SOCK_SEQPACKET &&
                !fstat(ro,&st) && S_ISREG(st.st_mode) && size_t(st.st_size)==bytes &&
                (fcntl(ro,F_GETFL)&O_ACCMODE)==O_RDONLY, "ISP descriptor type");
        auto data=::mmap(nullptr,bytes,PROT_READ,MAP_SHARED,ro,0);
        ::close(ro);
        require(data!=MAP_FAILED,"ISP mapping");
        map=static_cast<const uint8_t*>(data);
        sock=s;
    }
    void start() {
        require(!active && sock>=0 && sendByte('R'), "ISP start");
        active=true;
        last=0;
    }
    void pause() noexcept {
        if(active) {
            if(!sendByte('P')) ::shutdown(sock, SHUT_RDWR);
            ++pauseFences;
            active=false;
        }
    }
    template<typename Use> void next(Use use) {
        struct pollfd pfd{sock,POLLIN,0};
        int r=::poll(&pfd,1,30);
        if (!r || (r<0 && errno==EINTR)) return;
        require(r>0 && (pfd.revents&POLLIN), "ISP closed");
        Event e{};
        ssize_t got=::recv(sock,&e,sizeof(e),MSG_TRUNC);
        if (got<0 && errno==EINTR) return;
        require(got==sizeof(e), "ISP packet");
        if (pauseFences) {
            if (e.slot==UINT32_MAX) --pauseFences;
            return; // discard previous run's buffered messages, never old pixels
        }
        require(e.slot<4 && e.seq>last && e.stamp, "ISP sequence");
        auto p=map+mode.length()*e.slot;
        uint16_t m[16];
        std::memcpy(m,p+mode.length()-sizeof(m),sizeof(m));
        require(m[0]==uint16_t(e.seq), "ISP stale frame");
        use(Frame{p,e.seq,e.stamp,m[13],m[15]});
        require(sendByte(uint8_t(e.slot)),"ISP ack");
        last=e.seq;
    }
};
} // namespace daisy_isp
