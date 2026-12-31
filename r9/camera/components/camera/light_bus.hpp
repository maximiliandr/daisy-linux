// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "light_logic.hpp"
#include <dbus/dbus.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <poll.h>
#include <spawn.h>
#include <unistd.h>
#include <atomic>
#include <climits>
#include <memory>
#include <fstream>
#include <csignal>
#include <chrono>
#include <cstring>
#include <cerrno>
#include <thread>
extern char **environ;

namespace camera_light {
using namespace std::chrono_literals;
using Message = std::unique_ptr<DBusMessage, decltype(&dbus_message_unref)>;

// Private connection, not shared with SDL. Only one fixed LED can be addressed.
class Device {
    DBusConnection *bus = nullptr;
    static constexpr char service[] = "org.freedesktop.login1";
    static constexpr char target[] = "daisy:white:torch";
    static constexpr char session[] = "org.freedesktop.login1.Session";
    static Message ptr(DBusMessage *m) { return Message(m, dbus_message_unref); }
    static Message request(const char *path, const char *iface, const char *method) {
        return ptr(dbus_message_new_method_call(service, path, iface, method));
    }
    Message transmit(DBusMessage *m) {
        if (!bus || !m) return ptr(nullptr);
        return ptr(dbus_connection_send_with_reply_and_block(bus, m, 500, nullptr));
    }
    Message property(const char *path, const char *iface, const char *name, DBusMessageIter &value) {
        auto m = request(path, DBUS_INTERFACE_PROPERTIES, "Get");
        if (!m || !dbus_message_append_args(m.get(), DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &name,
                                            DBUS_TYPE_INVALID)) return ptr(nullptr);
        auto response = transmit(m.get());
        DBusMessageIter v;
        if (!response || !dbus_message_iter_init(response.get(), &v) ||
            dbus_message_iter_get_arg_type(&v) != DBUS_TYPE_VARIANT) return ptr(nullptr);
        dbus_message_iter_recurse(&v, &value);
        return response;
    }
    bool flag(const char *path, const char *name, bool expected) {
        DBusMessageIter v;
        auto response = property(path, session, name, v);
        if (!response || dbus_message_iter_get_arg_type(&v) != DBUS_TYPE_BOOLEAN) return false;
        dbus_bool_t b = false;
        dbus_message_iter_get_basic(&v, &b);
        return bool(b) == expected;
    }
    std::string localSession(bool enabling) {
        if (getuid() != geteuid() || getuid() == 0) return {};
        if (!bus) {
            bus = dbus_bus_get_private(DBUS_BUS_SYSTEM, nullptr);
            if (!bus) return {};
            dbus_connection_set_exit_on_disconnect(bus, false);
        }
        DBusMessageIter v, pair;
        auto seat = property("/org/freedesktop/login1/seat/seat0", "org.freedesktop.login1.Seat",
                             "ActiveSession", v);
        if (!seat || dbus_message_iter_get_arg_type(&v) != DBUS_TYPE_STRUCT) return {};
        dbus_message_iter_recurse(&v, &pair);
        if (!dbus_message_iter_next(&pair) || dbus_message_iter_get_arg_type(&pair) != DBUS_TYPE_OBJECT_PATH)
            return {};
        const char *path = nullptr;
        dbus_message_iter_get_basic(&pair, &path);
        if (!path || std::string(path).rfind("/org/freedesktop/login1/session/", 0) != 0) return {};
        auto user = property(path, session, "User", v);
        if (!user || dbus_message_iter_get_arg_type(&v) != DBUS_TYPE_STRUCT) return {};
        dbus_message_iter_recurse(&v, &pair);
        if (dbus_message_iter_get_arg_type(&pair) != DBUS_TYPE_UINT32) return {};
        dbus_uint32_t uid = 0;
        dbus_message_iter_get_basic(&pair, &uid);
        if (uid != getuid()) return {};
        auto type = property(path, session, "Type", v);
        if (!type || dbus_message_iter_get_arg_type(&v) != DBUS_TYPE_STRING) return {};
        const char *kind = nullptr;
        dbus_message_iter_get_basic(&v, &kind);
        if (!kind || std::strcmp(kind, "wayland") || !flag(path, "Active", true) ||
            !flag(path, "Remote", false) || (enabling && !flag(path, "LockedHint", false))) return {};
        return path;
    }
    std::string last;
    uint32_t torchLevel = 0;
public:
    Device() = default;
    Device(const Device &) = delete;
    ~Device() {
        if (bus) {
            dbus_connection_close(bus);
            dbus_connection_unref(bus);
        }
    }
    bool available() {
        int max = 0;
        std::ifstream("/sys/class/leds/daisy:white:torch/max_brightness") >> max;
        if ((max != 1 && max != 10) || !read().valid || localSession(false).empty())return false;
        // The tenth step has the same current code as R8's only step.
        // Do not disturb an existing user-selected level from the panel.
        torchLevel = static_cast<uint32_t>(max);
        return true;
    }
    Sample read() {
        std::ifstream stream("/sys/module/daisy_lamp/parameters/status");
        std::string line;
        if (!std::getline(stream, line)) return {};
        return parse(line);
    }
    Result change(bool turnOn, uint32_t serial) {
        auto path = turnOn || last.empty() ? localSession(turnOn) : last;
        if (path.empty()) return {read(), false};
        const char *subsystem = "leds", *name = target;
        if (turnOn && !torchLevel) return {read(), false};
        dbus_uint32_t level = turnOn ? torchLevel : 0U;
        auto m = request(path.c_str(), session, "SetBrightness");
        if (!m || !dbus_message_append_args(m.get(), DBUS_TYPE_STRING, &subsystem,
                DBUS_TYPE_STRING, &name, DBUS_TYPE_UINT32, &level, DBUS_TYPE_INVALID))
            return {read(), false};
        auto s = read();
        if (!s.valid || s.serial != serial || (turnOn && !s.usable)) return {s, false};
        last = path;
        // An absent reply isn't proof the write failed. Consult the driver's
        // monotonic sequence, including on loss of the client window.
        (void)transmit(m.get());
        for (int i = 0; i < 50; ++i) {
            s = read();
            if (s.valid && s.serial != serial) break;
            std::this_thread::sleep_for(5ms);
        }
        return {s, true};
    }
};

struct Packet { char state, reply; };
inline volatile std::sig_atomic_t finishing = 0;
inline void finish(int) { finishing = 1; }

template<class D>
int serve(int fd, D &device) {
    Lease lease;
    Light previous = Light::Unavailable;
    auto inform = [&](Light current, char ack) {
        if (current == previous && !ack) return true;
        Packet p{char(current), ack};
        previous = current;
        return send(fd, &p, sizeof(p), MSG_NOSIGNAL | MSG_DONTWAIT) == ssize_t(sizeof(p));
    };
    if (!inform(lease.update(device.read()), '?')) return 1;
    int rc = 0;
    try {
        while (!finishing) {
            pollfd f{fd, POLLIN, 0};
            int n = poll(&f, 1, 300);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 || f.revents & (POLLHUP | POLLERR | POLLNVAL)) break;
            char op = 0;
            if (n) {
                if (recv(fd, &op, 1, MSG_TRUNC) != 1 || !command(op)) break;
            }
            auto state = op ? lease.apply(op, device) : lease.update(device.read());
            if (!inform(state, op)) break;
        }
    } catch (...) { rc = 1; }
    // Never use an unconditional off on exit. It might now be Phosh's light.
    for (int i = 0; lease.held() && i < 3; ++i) {
        if (i) std::this_thread::sleep_for(30ms);
        lease.apply('~', device);
    }
    return lease.held() ? 2 : rc;
}
inline int worker() {
    int kind = 0;
    socklen_t len = sizeof(kind);
    if (getsockopt(0, SOL_SOCKET, SO_TYPE, &kind, &len) || kind != SOCK_SEQPACKET || !getuid()) return 2;
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, finish);
    signal(SIGINT, finish);
    Device d;
    if (!d.available()) return 1;
    return serve(0, d);
}

// The viewfinder only sends single-byte intents and receives small state
// packets. All filesystem and D-Bus waits are confined to a child process.
// A broken socket also cleans up on abnormal exits of the camera process.
class Client {
    int fd = -1;
    pid_t child = -1;
    unsigned inFlight = 0;
    Light current = Light::Unavailable;
    void drop() {
        if (fd >= 0) close(fd);
        fd = -1;
        current = Light::Unavailable;
        inFlight = 0;
    }
public:
    Client() = default;
    Client(const Client &) = delete;
    ~Client() { closeLink(); }
    Light state() const { return current; }
    bool pending() const { return inFlight != 0; }
    void start() {
        if (child > 0) return;
        int p[2];
        if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, p)) return;
        posix_spawn_file_actions_t actions;
        int rc = posix_spawn_file_actions_init(&actions);
        if (!rc) {
            rc = posix_spawn_file_actions_addclose(&actions, p[0]);
            if (!rc) rc = posix_spawn_file_actions_adddup2(&actions, p[1], 0);
            char name[] = "daisy-camera", arg[] = "--light-worker";
            char *args[] = {name, arg, nullptr};
            if (!rc) rc = posix_spawn(&child, "/proc/self/exe", &actions, nullptr, args, environ);
            posix_spawn_file_actions_destroy(&actions);
        }
        close(p[1]);
        if (rc) { close(p[0]); child = -1; return; }
        fd = p[0];
    }
    bool sendOp(char op) {
        if (fd == -1 || !command(op)) return false;
        if (send(fd, &op, 1, MSG_DONTWAIT | MSG_NOSIGNAL) != 1) {
            drop();
            return false;
        }
        ++inFlight;
        return true;
    }
    void release() {
        if (current == Light::Owned || pending() || current == Light::Unavailable)
            sendOp('~');
    }
    template<class F>
    void drain(F receive) {
        while (fd >= 0) {
            Packet p{};
            ssize_t n = recv(fd, &p, sizeof(p), MSG_DONTWAIT | MSG_TRUNC);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
            if (n != ssize_t(sizeof(p))) {
                drop();
                receive(current, '!');
                break;
            }
            current = Light(p.state);
            if (inFlight && command(p.reply)) --inFlight;
            receive(current, p.reply);
        }
        if (child > 0 && fd == -1 && waitpid(child, nullptr, WNOHANG) == child) child = -1;
    }
    void closeLink() {
        drop(); // socket EOF is also a release
        if (child <= 0) return;
        for (int n = 0; n < 140; ++n) {
            auto rc = waitpid(child, nullptr, WNOHANG);
            if (rc == child || (rc == -1 && errno != EINTR)) break;
            std::this_thread::sleep_for(10ms);
        }
        // Never kill a worker in the middle of extinguishing the LED.
        child = -1;
    }
};
} // namespace camera_light
