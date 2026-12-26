#pragma once
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "cJSON.h"

namespace pos {

std::string b64_encode(const uint8_t *data, size_t len);
bool b64_decode(const std::string &in, std::vector<uint8_t> &out);
std::string hex_encode(const uint8_t *data, size_t len);
std::string format(const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;
// Cuts at a UTF-8 boundary and appends an ellipsis when something was removed.
std::string clip(const std::string &s, size_t max_bytes);
// Network and agent text is untrusted: drops control characters (keeps \n) and invalid UTF-8,
// and replaces code points the UI fonts do not contain.
std::string clean_text(const std::string &s);
std::string fmt_bytes(double bytes);
std::string fmt_rate(double bytes_per_s);
std::string fmt_duration(int64_t seconds);

// Thin view over cJSON with total accessors: a wrong type reads as the fallback.
class JsonRef {
public:
    JsonRef(const cJSON *n = nullptr) : n_(n) {}
    explicit operator bool() const { return n_ && !cJSON_IsNull(n_); }
    JsonRef operator[](const char *key) const { return cJSON_IsObject(n_) ? cJSON_GetObjectItemCaseSensitive(n_, key) : nullptr; }
    JsonRef at(int i) const { return cJSON_IsArray(n_) ? cJSON_GetArrayItem(n_, i) : nullptr; }
    int size() const { return cJSON_IsArray(n_) ? cJSON_GetArraySize(n_) : 0; }
    bool is_number() const { return cJSON_IsNumber(n_); }
    std::string str(const char *fallback = "") const { return cJSON_IsString(n_) ? n_->valuestring : fallback; }
    double num(double fallback = 0) const { return cJSON_IsNumber(n_) ? n_->valuedouble : fallback; }
    int64_t i64(int64_t fallback = 0) const { return cJSON_IsNumber(n_) ? (int64_t)n_->valuedouble : fallback; }
    bool boolean(bool fallback = false) const { return cJSON_IsBool(n_) ? cJSON_IsTrue(n_) : fallback; }
    const cJSON *raw() const { return n_; }
    template <class F> void each(F f) const {
        if (!cJSON_IsArray(n_)) return;
        for (const cJSON *c = n_->child; c; c = c->next) f(JsonRef(c));
    }

private:
    const cJSON *n_;
};

// Owning JSON value with a small builder interface.
class Json {
public:
    Json() : n_(cJSON_CreateObject()) {}
    explicit Json(cJSON *n) : n_(n) {}
    static Json array() { return Json(cJSON_CreateArray()); }
    static Json parse(const std::string &s) { return Json(cJSON_ParseWithLength(s.data(), s.size())); }
    Json(Json &&o) noexcept : n_(o.n_) { o.n_ = nullptr; }
    Json &operator=(Json &&o) noexcept { if (this != &o) { cJSON_Delete(n_); n_ = o.n_; o.n_ = nullptr; } return *this; }
    Json(const Json &) = delete;
    Json &operator=(const Json &) = delete;
    ~Json() { cJSON_Delete(n_); }

    bool valid() const { return n_ != nullptr; }
    JsonRef ref() const { return JsonRef(n_); }
    JsonRef operator[](const char *k) const { return ref()[k]; }
    Json &set(const char *k, const std::string &v) { cJSON_AddStringToObject(n_, k, v.c_str()); return *this; }
    Json &set(const char *k, const char *v) { cJSON_AddStringToObject(n_, k, v); return *this; }
    Json &set(const char *k, double v) { cJSON_AddNumberToObject(n_, k, v); return *this; }
    Json &set(const char *k, int v) { cJSON_AddNumberToObject(n_, k, v); return *this; }
    Json &set(const char *k, bool v) { cJSON_AddBoolToObject(n_, k, v); return *this; }
    Json &set(const char *k, Json v) { cJSON_AddItemToObject(n_, k, v.release()); return *this; }
    Json &push(Json v) { cJSON_AddItemToArray(n_, v.release()); return *this; }
    Json &push(const std::string &v) { cJSON_AddItemToArray(n_, cJSON_CreateString(v.c_str())); return *this; }
    std::string dump() const;
    cJSON *release() { cJSON *n = n_; n_ = nullptr; return n; }

private:
    cJSON *n_;
};

}  // namespace pos
