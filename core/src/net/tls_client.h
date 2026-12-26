// Blocking-with-deadline TLS client over mbedTLS. Used from the link thread only.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pos {

class TlsClient {
public:
    TlsClient();
    ~TlsClient();
    TlsClient(const TlsClient &) = delete;

    bool connect(const std::string &host, int port, int timeout_ms, std::string &error);
    const std::vector<uint8_t> &fingerprint() const { return fp_; }  // SHA-256 of the peer certificate
    // Sends one frame. False means the link is dead.
    bool send_frame(uint8_t type, const std::string &payload);
    // 1 = frame ready, 0 = nothing within wait_ms, -1 = closed or protocol violation.
    int recv_frame(int wait_ms, uint8_t &type, std::string &payload);
    void close();

private:
    struct Impl;
    std::unique_ptr<Impl> i_;
    std::vector<uint8_t> fp_;
    std::string rx_;
};

int udp_broadcast_query(const std::string &query, int port, int wait_ms, void (*on_reply)(void *, const std::string &from, const std::string &data), void *ctx);
bool udp_send_broadcast(const std::string &addr, int port, const std::vector<uint8_t> &data);

}  // namespace pos
