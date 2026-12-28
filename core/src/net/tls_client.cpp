#include "tls_client.h"

#include <algorithm>
#include <cstring>

#include "mbedtls/net_sockets.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include "pos_hal.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using sock_t = SOCKET;
static void close_socket(sock_t s) { closesocket(s); }
static bool would_block() { int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
static void set_nonblocking(sock_t s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); }
static void net_init() { static bool done = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d) == 0; }(); (void)done; }
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#ifndef ESP_PLATFORM
#include <ifaddrs.h>
#include <net/if.h>
#endif
using sock_t = int;
static constexpr sock_t INVALID_SOCKET = -1;
static void close_socket(sock_t s) { ::close(s); }
static bool would_block() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS; }
static void set_nonblocking(sock_t s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
static void net_init() {}
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace pos {

static constexpr size_t kMaxJson = 16384, kMaxBinary = 4104;

static bool wait_socket(sock_t s, bool write, int ms) {
    fd_set f, e;
    FD_ZERO(&f); FD_SET(s, &f);
    FD_ZERO(&e); FD_SET(s, &e);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    return select((int)s + 1, write ? nullptr : &f, write ? &f : nullptr, &e, &tv) > 0;
}

struct TlsClient::Impl {
    sock_t s = INVALID_SOCKET;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    bool up = false;

    Impl() { mbedtls_ssl_init(&ssl); mbedtls_ssl_config_init(&conf); }
    ~Impl() {
        mbedtls_ssl_free(&ssl);
        mbedtls_ssl_config_free(&conf);
        if (s != INVALID_SOCKET) close_socket(s);
    }
    static int rng(void *, unsigned char *out, size_t n) { hal().random(out, n); return 0; }
    static int tx(void *c, const unsigned char *b, size_t n) {
        int r = (int)::send(((Impl *)c)->s, (const char *)b, n, MSG_NOSIGNAL);
        if (r >= 0) return r;
        return would_block() ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_NET_SEND_FAILED;
    }
    static int rx(void *c, unsigned char *b, size_t n) {
        int r = (int)::recv(((Impl *)c)->s, (char *)b, n, 0);
        if (r > 0) return r;
        if (r == 0) return MBEDTLS_ERR_SSL_CONN_EOF;
        return would_block() ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_NET_RECV_FAILED;
    }
};

TlsClient::TlsClient() = default;
TlsClient::~TlsClient() { close(); }

void TlsClient::close() {
    if (i_ && i_->up) mbedtls_ssl_close_notify(&i_->ssl);
    i_.reset();
    rx_.clear();
}

bool TlsClient::connect(const std::string &host, int port, int timeout_ms, std::string &error) {
    net_init();
    close();
    i_ = std::make_unique<Impl>();
    uint32_t start = hal().ms();
    auto left = [&] { int d = timeout_ms - (int)(hal().ms() - start); return d > 0 ? d : 0; };

    addrinfo hints{}, *ai = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &ai) != 0 || !ai) {
        error = "Address not found";
        return false;
    }
    i_->s = ::socket(ai->ai_family, SOCK_STREAM, 0);
    if (i_->s == INVALID_SOCKET) { freeaddrinfo(ai); error = "No network"; return false; }
    set_nonblocking(i_->s);
    int one = 1;
    setsockopt(i_->s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
    int r = ::connect(i_->s, ai->ai_addr, (int)ai->ai_addrlen);
    freeaddrinfo(ai);
    if (r != 0) {
        int err = 0;
        socklen_t len = sizeof err;
        if (!would_block() || !wait_socket(i_->s, true, left()) ||
            getsockopt(i_->s, SOL_SOCKET, SO_ERROR, (char *)&err, &len) != 0 || err != 0) {
            error = "Companion not reachable";
            return false;
        }
    }

    // The certificate is self-signed by design: trust comes from comparing its
    // fingerprint with the pinned one (or from the pairing code), not from a CA.
    mbedtls_ssl_config *c = &i_->conf;
    if (mbedtls_ssl_config_defaults(c, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        error = "Out of memory";
        return false;
    }
    mbedtls_ssl_conf_authmode(c, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(c, Impl::rng, nullptr);
    mbedtls_ssl_conf_min_tls_version(c, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(c, MBEDTLS_SSL_VERSION_TLS1_2);
    if (mbedtls_ssl_setup(&i_->ssl, c) != 0) { error = "Out of memory"; return false; }
    mbedtls_ssl_set_hostname(&i_->ssl, nullptr);
    mbedtls_ssl_set_bio(&i_->ssl, i_.get(), Impl::tx, Impl::rx, nullptr);
    while ((r = mbedtls_ssl_handshake(&i_->ssl)) != 0) {
        if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) {
            char b[48];
            snprintf(b, sizeof b, "Secure connection failed (-0x%04x)", (unsigned)-r);
            error = b;
            return false;
        }
        if (!left()) { error = "Connection timed out"; return false; }
        wait_socket(i_->s, r == MBEDTLS_ERR_SSL_WANT_WRITE, left());
    }
    const mbedtls_x509_crt *crt = mbedtls_ssl_get_peer_cert(&i_->ssl);
    if (!crt) { error = "No certificate from computer"; return false; }
    fp_.resize(32);
    mbedtls_sha256(crt->raw.p, crt->raw.len, fp_.data(), 0);
    i_->up = true;
    return true;
}

bool TlsClient::send_frame(uint8_t type, const std::string &p) {
    if (!i_ || !i_->up || p.size() > kMaxJson) return false;
    std::string f;
    f.reserve(p.size() + 4);
    f += (char)type;
    f += (char)(p.size() >> 16);
    f += (char)(p.size() >> 8);
    f += (char)p.size();
    f += p;
    size_t off = 0;
    uint32_t start = hal().ms();
    while (off < f.size()) {
        int r = mbedtls_ssl_write(&i_->ssl, (const unsigned char *)f.data() + off, f.size() - off);
        if (r > 0) { off += r; continue; }
        if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) return false;
        if (hal().ms() - start > 5000) return false;
        wait_socket(i_->s, r == MBEDTLS_ERR_SSL_WANT_WRITE, 100);
    }
    return true;
}

int TlsClient::recv_frame(int wait_ms, uint8_t &type, std::string &payload) {
    if (!i_ || !i_->up) return -1;
    bool waited = false;
    for (;;) {
        if (rx_.size() >= 4) {
            type = (uint8_t)rx_[0];
            size_t n = (size_t)(uint8_t)rx_[1] << 16 | (size_t)(uint8_t)rx_[2] << 8 | (uint8_t)rx_[3];
            if ((type != 1 && type != 2) || n > (type == 1 ? kMaxJson : kMaxBinary)) return -1;
            if (rx_.size() >= n + 4) {
                payload.assign(rx_, 4, n);
                rx_.erase(0, n + 4);
                return 1;
            }
        }
        unsigned char b[2048];
        int r = mbedtls_ssl_read(&i_->ssl, b, sizeof b);
        if (r > 0) { rx_.append((char *)b, r); continue; }
        if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) return -1;
        if (waited) return 0;
        wait_socket(i_->s, false, wait_ms);
        waited = true;
    }
}

// ---- UDP helpers ----
static sock_t open_broadcast() {
    net_init();
    sock_t s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET) return s;
    int on = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof on);
    return s;
}

// 255.255.255.255 leaves through one adapter only, which on a computer with
// virtual adapters is often the wrong one. The broadcast address of each network
// goes out through the adapter of that network. The board has one adapter.
#ifdef ESP_PLATFORM
static std::vector<uint32_t> network_broadcasts(sock_t) { return {}; }
#else
static std::vector<uint32_t> network_broadcasts(sock_t s) {
    std::vector<uint32_t> out;
    auto add = [&out](unsigned flags, uint32_t ip, uint32_t mask) {
        uint32_t b = ip | ~mask;
        if (!(flags & IFF_UP) || (flags & (IFF_LOOPBACK | IFF_POINTTOPOINT)) || !ip || mask >= 0xFFFFFFFE || !mask) return;
        if (out.size() < 16 && std::find(out.begin(), out.end(), b) == out.end()) out.push_back(b);
    };
#ifdef _WIN32
    INTERFACE_INFO info[32];
    DWORD size = 0;
    if (WSAIoctl(s, SIO_GET_INTERFACE_LIST, nullptr, 0, info, sizeof info, &size, nullptr, nullptr) == 0)
        for (DWORD i = 0; i < size / sizeof info[0]; i++)
            add(info[i].iiFlags, ntohl(info[i].iiAddress.AddressIn.sin_addr.s_addr), ntohl(info[i].iiNetmask.AddressIn.sin_addr.s_addr));
#else
    (void)s;
    ifaddrs *all = nullptr;
    if (getifaddrs(&all) == 0) {
        for (ifaddrs *a = all; a; a = a->ifa_next)
            if (a->ifa_addr && a->ifa_netmask && a->ifa_addr->sa_family == AF_INET)
                add(a->ifa_flags, ntohl(((sockaddr_in *)a->ifa_addr)->sin_addr.s_addr), ntohl(((sockaddr_in *)a->ifa_netmask)->sin_addr.s_addr));
        freeifaddrs(all);
    }
#endif
    return out;
}
#endif

int udp_broadcast_query(const std::string &q, int port, int wait_ms, void (*cb)(void *, const std::string &, const std::string &), void *ctx) {
    sock_t s = open_broadcast();
    if (s == INVALID_SOCKET) return -1;
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons((uint16_t)port);
    std::vector<uint32_t> targets;
    // A companion on the same computer as the simulator listens on loopback only.
    if (hal().info().simulated) targets.push_back((uint32_t)INADDR_LOOPBACK);
    targets.push_back((uint32_t)INADDR_BROADCAST);
    for (uint32_t b : network_broadcasts(s)) targets.push_back(b);
    // Wi-Fi drops broadcasts easily, so the question is asked three times. A
    // companion answers one address at most twice a second.
    constexpr int kRounds = 3, kRoundMs = 600;
    int sent = 0, rounds = 0;
    uint32_t start = hal().ms();
    for (int t; (t = (int)(hal().ms() - start)) < wait_ms;) {
        if (rounds < kRounds && t >= rounds * kRoundMs) {
            for (uint32_t a : targets) {
                to.sin_addr.s_addr = htonl(a);
                if (sendto(s, q.data(), (int)q.size(), 0, (sockaddr *)&to, sizeof to) > 0) sent++;
            }
            rounds++;
            if (!sent) break;
        }
        int left = (rounds < kRounds ? std::min(wait_ms, rounds * kRoundMs) : wait_ms) - t;
        if (!wait_socket(s, false, std::max(0, left))) continue;
        char b[512];
        sockaddr_in from{};
        socklen_t fl = sizeof from;
        int n = (int)recvfrom(s, b, sizeof b, 0, (sockaddr *)&from, &fl);
        if (n <= 0) continue;  // Windows reports an ICMP "port unreachable" here
        char ip[INET_ADDRSTRLEN] = "";
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        cb(ctx, ip, std::string(b, n));
    }
    close_socket(s);
    return sent;
}

bool udp_send_broadcast(const std::string &addr, int port, const std::vector<uint8_t> &d) {
    sock_t s = open_broadcast();
    if (s == INVALID_SOCKET) return false;
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, addr.c_str(), &to.sin_addr) != 1) to.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    bool ok = sendto(s, (const char *)d.data(), (int)d.size(), 0, (sockaddr *)&to, sizeof to) == (int)d.size();
    close_socket(s);
    return ok;
}

}  // namespace pos
