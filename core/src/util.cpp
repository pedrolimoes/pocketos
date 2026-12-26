#include "pos/util.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>

namespace pos {

static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string b64_encode(const uint8_t *d, size_t n) {
    std::string s;
    s.reserve((n + 2) / 3 * 4);
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = d[i] << 16 | (i + 1 < n ? d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        s += kB64[v >> 18];
        s += kB64[v >> 12 & 63];
        s += i + 1 < n ? kB64[v >> 6 & 63] : '=';
        s += i + 2 < n ? kB64[v & 63] : '=';
    }
    return s;
}

bool b64_decode(const std::string &in, std::vector<uint8_t> &out) {
    out.clear();
    if (in.size() % 4) return false;
    uint32_t v = 0;
    int bits = 0;
    size_t pad = 0;
    for (char c : in) {
        int x;
        if (c >= 'A' && c <= 'Z') x = c - 'A';
        else if (c >= 'a' && c <= 'z') x = c - 'a' + 26;
        else if (c >= '0' && c <= '9') x = c - '0' + 52;
        else if (c == '+') x = 62;
        else if (c == '/') x = 63;
        else if (c == '=') { pad++; continue; }
        else return false;
        if (pad) return false;
        v = v << 6 | (uint32_t)x;
        bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back((uint8_t)(v >> bits)); }
    }
    return pad <= 2;
}

std::string hex_encode(const uint8_t *d, size_t n) {
    static const char *h = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; i++) { s += h[d[i] >> 4]; s += h[d[i] & 15]; }
    return s;
}

std::string format(const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return "";
    if (n < (int)sizeof buf) return std::string(buf, n);
    std::string s(n, 0);
    va_start(ap, fmt);
    vsnprintf(&s[0], n + 1, fmt, ap);
    va_end(ap);
    return s;
}

std::string clip(const std::string &s, size_t max) {
    if (s.size() <= max) return s;
    size_t n = max;
    while (n > 0 && ((uint8_t)s[n] & 0xC0) == 0x80) n--;
    return s.substr(0, n) + "\xE2\x80\xA6";
}

static void append_glyph(std::string &out, uint32_t cp, const char *src, int len) {
    if (cp == '\n' || (cp >= 0x20 && cp < 0x7F) || (cp >= 0xA0 && cp <= 0x17F)) { out.append(src, len); return; }
    switch (cp) {
        case '\t': out += "  "; return;
        case 0x2013: case 0x2014: case 0x2018: case 0x2019: case 0x201C: case 0x201D: case 0x2022: case 0x2026:
            out.append(src, len); return;
        case 0x2192: out += "->"; return;
        case 0x2190: out += "<-"; return;
        case 0x2713: case 0x2714: case 0x2705: out += "[ok]"; return;
        case 0x2717: case 0x2718: case 0x274C: out += "[x]"; return;
        case 0x2010: case 0x2011: case 0x2212: out += "-"; return;
        case 0x202F: case 0x2009: out += " "; return;
        case 0x2264: out += "<="; return;
        case 0x2265: out += ">="; return;
        case 0x200B: case 0x200D: case 0xFE0F: case 0xFEFF: case '\r': return;
    }
    if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) return;
    if (cp >= 0x2500 && cp < 0x2580) { out += cp == 0x2502 || cp == 0x2503 ? "|" : "-"; return; }
    out += "\xC2\xB7";  // middle dot marks a character the device has no glyph for
}

std::string clean_text(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        uint8_t c = s[i];
        int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!len || i + len > s.size()) { i++; continue; }
        uint32_t cp = len == 1 ? c : c & (0xFF >> (len + 1));
        bool ok = true;
        for (int k = 1; k < len; k++) {
            uint8_t t = s[i + k];
            if ((t & 0xC0) != 0x80) { ok = false; break; }
            cp = cp << 6 | (t & 0x3F);
        }
        if (!ok) { i++; continue; }
        append_glyph(out, cp, &s[i], len);
        i += len;
    }
    return out;
}

std::string fmt_bytes(double b) {
    static const char *u[] = {"B", "KB", "MB", "GB", "TB"};
    int i = 0;
    while (b >= 1024 && i < 4) { b /= 1024; i++; }
    return format(b < 10 && i > 0 ? "%.1f %s" : "%.0f %s", b, u[i]);
}

std::string fmt_rate(double bps) {
    double mbit = bps * 8 / 1e6;
    if (mbit >= 100) return format("%.0f Mbps", mbit);
    if (mbit >= 1) return format("%.1f Mbps", mbit);
    return format("%.0f Kbps", bps * 8 / 1e3);
}

std::string fmt_duration(int64_t s) {
    if (s < 60) return format("%ds", (int)s);
    if (s < 3600) return format("%dm %02ds", (int)(s / 60), (int)(s % 60));
    if (s < 86400) return format("%dh %02dm", (int)(s / 3600), (int)(s % 3600 / 60));
    return format("%dd %dh", (int)(s / 86400), (int)(s % 86400 / 3600));
}

std::string Json::dump() const {
    char *p = cJSON_PrintUnformatted(n_);
    std::string s = p ? p : "";
    cJSON_free(p);
    return s;
}

}  // namespace pos
