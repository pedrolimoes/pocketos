// Client side of protocol/PROTOCOL.md: one TLS link to the active computer.
// The network runs on its own thread; every callback arrives on the UI thread.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "pos/util.h"

namespace pos {

struct PairedPc {
    std::string id, name, os, host, fp, secret;  // fp and secret are base64
    int port = 47811;
    std::vector<std::string> macs;               // for Wake-on-LAN
    std::string broadcast;
};

struct FoundPc { std::string id, name, os, host; int port; };

enum class LinkState { Off, NoPc, Connecting, Online, Retrying, Rejected };

struct Reply {
    bool ok = false;
    std::string code, msg;  // set when !ok
    JsonRef data;           // valid during the callback only
};

namespace link {
void start();  // loads paired computers and connects to the last one

LinkState state();
std::string status_text();     // human readable reason for the current state
const PairedPc *active();      // nullptr when nothing is paired
const std::vector<PairedPc> &paired();
void select(const std::string &pc_id);
void forget(const std::string &pc_id);
void set_address(const std::string &pc_id, const std::string &host, int port);
void reconnect();
bool has_cap(const std::string &cap);

void request(const std::string &method, Json params, std::function<void(const Reply &)> done = nullptr);
// High-rate input: dropped instead of queued when the link is down or congested.
void send_input(const std::string &method, Json params);
// Latest completed binary transfer payloads are delivered whole.
void on_transfer(uint32_t xfer, size_t size, std::function<void(std::vector<uint8_t>)> done);

// Pairing. The callback receives stages in order:
//   "code" (value = six digits), then "waiting", then "paired" or "failed" (value = reason).
using PairCallback = std::function<void(const std::string &stage, const std::string &value)>;
void pair(const std::string &host, int port, PairCallback cb);
void pair_confirm(bool match);
void pair_cancel();

void discover(std::function<void(std::vector<FoundPc>)> done);
void set_discovery_port(int port);  // for tests; computers listen on 47810
bool wake(const PairedPc &pc, std::string &error);
}  // namespace link

// Exposed for the test vectors.
namespace linkcrypto {
std::string auth_mac(const char *label, const std::vector<uint8_t> &secret, const std::string &device_id,
                     const std::vector<uint8_t> &n1, const std::vector<uint8_t> &n2, const std::vector<uint8_t> &fp);
std::string pair_commit(const std::vector<uint8_t> &nd, const std::string &device_id, const std::vector<uint8_t> &fp);
std::string pair_code(const std::vector<uint8_t> &fp, const std::vector<uint8_t> &nd, const std::vector<uint8_t> &ns, const std::string &device_id);
}  // namespace linkcrypto

}  // namespace pos
