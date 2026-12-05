// SPDX-License-Identifier: AGPL-3.0-or-later
#include "group/GroupLink.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>

namespace ondas::group {
namespace {
double now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}
uint64_t wallMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}
} // namespace

GroupLink::GroupLink(std::unique_ptr<Deriver> deriver) : node(std::move(deriver)) {
    sock = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return;
    int one = 1, rcv = 1 << 20;
    ::setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    ::setsockopt(sock, SOL_SOCKET, SO_REUSEPORT, &one, sizeof one);
    ::setsockopt(sock, SOL_SOCKET, SO_RCVBUF, &rcv, sizeof rcv);   // observations come in bursts of chunks
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(kPort);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    ip_mreq mreq{};
    inet_pton(AF_INET, kMulticastAddress, &mreq.imr_multiaddr);
    inet_pton(AF_INET, "127.0.0.1", &mreq.imr_interface);
    in_addr loopIf{};
    inet_pton(AF_INET, "127.0.0.1", &loopIf);
    unsigned char ttl = 0, on = 1;   // never leaves the machine
    if (::bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof addr) < 0
        || ::setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof mreq) < 0
        || ::setsockopt(sock, IPPROTO_IP, IP_MULTICAST_IF, &loopIf, sizeof loopIf) < 0
        || ::setsockopt(sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl) < 0
        || ::setsockopt(sock, IPPROTO_IP, IP_MULTICAST_LOOP, &on, sizeof on) < 0) {
        ::close(sock);
        sock = -1;
        return;
    }
    running = true;
    thread = std::thread([this] { loop(); });
}

GroupLink::~GroupLink() {
    stop = true;
    if (thread.joinable()) thread.join();
    if (sock >= 0) ::close(sock);
}

void GroupLink::setLocal(int group, unmask::Layer layer, const std::string& trackName) {
    std::lock_guard<std::mutex> g(lock);
    node.setLocal(group, layer, trackName, wallMs());
}

void GroupLink::setObservation(Observation o) {
    std::lock_guard<std::mutex> g(lock);
    node.setObservation(std::move(o));
}

void GroupLink::setDisplay(Display d) {
    std::lock_guard<std::mutex> g(lock);
    node.setDisplay(std::move(d));
}

void GroupLink::setLearning(bool on) {
    std::lock_guard<std::mutex> g(lock);
    node.setLearning(on);
}

void GroupLink::sendCommand(const Command& c) {
    std::lock_guard<std::mutex> g(lock);
    node.sendCommand(c);
}

std::vector<Command> GroupLink::takeCommands() {
    std::lock_guard<std::mutex> g(lock);
    return node.takeCommands();
}

std::vector<MemberInfo> GroupLink::instances() const {
    std::lock_guard<std::mutex> g(lock);
    return node.instances(now());
}

std::optional<smart::Curve> GroupLink::response() const {
    std::lock_guard<std::mutex> g(lock);
    return node.response(now());
}

std::vector<CutSource> GroupLink::sources() const {
    std::lock_guard<std::mutex> g(lock);
    return node.sources(now());
}

void GroupLink::setActivity(const std::array<float, kActivityBands>& a) {
    std::lock_guard<std::mutex> g(lock);
    node.setActivity(a);
}

std::optional<std::array<float, kActivityBands>> GroupLink::activityOf(const Uuid& member) const {
    std::lock_guard<std::mutex> g(lock);
    return node.activityOf(member, now());
}

std::vector<MemberInfo> GroupLink::members() const {
    std::lock_guard<std::mutex> g(lock);
    return node.members(now());
}

bool GroupLink::isLeader() const {
    std::lock_guard<std::mutex> g(lock);
    return node.isLeader();
}

Uuid GroupLink::uuid() const {
    std::lock_guard<std::mutex> g(lock);
    return node.uuid();
}

void GroupLink::loop() {
    sockaddr_in dest{};
    dest.sin_family = AF_INET;
    dest.sin_port = htons(kPort);
    inet_pton(AF_INET, kMulticastAddress, &dest.sin_addr);
    std::vector<uint8_t> buf(65536);
    std::vector<Bytes> out;
    while (!stop) {
        {
            std::lock_guard<std::mutex> g(lock);
            node.tick(now(), out);
        }
        for (const auto& m : out)
            ::sendto(sock, m.data(), m.size(), 0, reinterpret_cast<sockaddr*>(&dest), sizeof dest);
        out.clear();
        pollfd pfd{sock, POLLIN, 0};
        if (::poll(&pfd, 1, 15) <= 0 || !(pfd.revents & POLLIN)) continue;
        while (true) {   // drain everything waiting
            const auto n = ::recv(sock, buf.data(), buf.size(), MSG_DONTWAIT);
            if (n <= 0) break;
            std::lock_guard<std::mutex> g(lock);
            node.receive(buf.data(), static_cast<size_t>(n), now());
        }
    }
}

} // namespace ondas::group
