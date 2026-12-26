#include "calc_eval.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pos::calc {

namespace {
struct Parser {
    const char *p;
    double answer;
    Status err = Status::Ok;
    int depth = 0;

    void fail(Status s) { if (err == Status::Ok) err = s; }
    void skip() { while (*p == ' ') p++; }

    double number() {
        char buf[48];
        int n = 0, digits = 0, dots = 0;
        while ((*p >= '0' && *p <= '9') || *p == '.') {
            if (*p == '.') dots++; else digits++;
            if (n >= (int)sizeof buf - 1) { fail(Status::TooLarge); return 0; }
            buf[n++] = *p++;
        }
        buf[n] = 0;
        if (!digits) { fail(*p ? Status::Syntax : Status::Incomplete); return 0; }
        if (dots > 1) { fail(Status::Syntax); return 0; }
        return strtod(buf, nullptr);
    }

    double primary() {
        skip();
        if (*p == '(') {
            if (++depth > 32) { fail(Status::Syntax); return 0; }
            p++;
            double v = sum();
            skip();
            if (*p == ')') p++; else if (*p) fail(Status::Syntax);
            depth--;
            return v;
        }
        if (*p == 'A') { p++; return answer; }
        if (!*p) { fail(Status::Incomplete); return 0; }
        return number();
    }

    // `percent` reports that the operand was a bare percentage such as 10%.
    double factor(bool &percent) {
        int sign = 1;
        percent = false;
        skip();
        while (*p == '-' || *p == '+') { if (*p == '-') sign = -sign; p++; skip(); }
        double v = primary();
        skip();
        while (*p == '%') { v /= 100; percent = true; p++; skip(); }
        return sign * v;
    }

    double product(bool &percent) {
        double v = factor(percent);
        for (;;) {
            skip();
            bool unused;
            if (err != Status::Ok) return 0;
            if (*p == '*') { p++; v *= factor(unused); }
            else if (*p == '/') {
                p++;
                double d = factor(unused);
                if (err != Status::Ok) return 0;
                if (d == 0) { fail(Status::DivideByZero); return 0; }
                v /= d;
            } else if (*p == '(' || *p == 'A' || *p == '.' || (*p >= '0' && *p <= '9')) v *= factor(unused);
            else return v;
            percent = false;
        }
    }

    static bool whole(double v) { return std::fabs(v) < 9007199254740992.0 && v == std::floor(v); }

    // 0.1+0.2-0.3 leaves 5.6e-17 in binary; a result that small against its
    // operands is rounding, not information. Whole numbers are exact.
    static double add(double a, double b) {
        double r = a + b, scale = std::fmax(std::fabs(a), std::fabs(b));
        return !(whole(a) && whole(b)) && std::fabs(r) < scale * 1e-15 ? 0 : r;
    }

    double sum() {
        bool percent;
        double v = product(percent);
        for (;;) {
            skip();
            if (err != Status::Ok || (*p != '+' && *p != '-')) return v;
            bool minus = *p++ == '-';
            double r = product(percent);
            if (percent) r *= v;
            v = add(v, minus ? -r : r);
        }
    }
};
}  // namespace

Result evaluate(const std::string &e, double answer) {
    if (e.find_first_not_of(' ') == std::string::npos) return {Status::Empty, 0};
    Parser p{e.c_str(), answer};
    double v = p.sum();
    if (p.err == Status::Ok && *p.p) p.fail(Status::Syntax);
    if (p.err == Status::Ok && !std::isfinite(v)) p.fail(Status::TooLarge);
    if (p.err != Status::Ok) return {p.err, 0};
    return {Status::Ok, v == 0 ? 0 : v};  // no negative zero
}

std::string format_number(double v) {
    char b[48];
    double a = std::fabs(v);
    if (a != 0 && (a >= 1e12 || a < 1e-6)) {
        snprintf(b, sizeof b, "%.8e", v);
        // 1.25000000e+15 -> 1.25e15
        std::string s = b;
        size_t e = s.find('e');
        std::string m = s.substr(0, e);
        while (m.back() == '0') m.pop_back();
        if (m.back() == '.') m.pop_back();
        return m + "e" + std::to_string(atoi(s.c_str() + e + 1));
    }
    int before = a >= 1 ? (int)std::floor(std::log10(a)) + 1 : 0;
    int decimals = 12 - before;
    snprintf(b, sizeof b, "%.*f", decimals < 0 ? 0 : decimals, v);
    std::string s = b;
    if (s.find('.') != std::string::npos) {
        while (s.back() == '0') s.pop_back();
        if (s.back() == '.') s.pop_back();
    }
    return s == "-0" ? "0" : s;
}

const char *message(Status s) {
    switch (s) {
        case Status::DivideByZero: return "Can't divide by zero";
        case Status::TooLarge: return "Number too large";
        case Status::Incomplete: return "Incomplete";
        case Status::Syntax: return "Check the expression";
        default: return "";
    }
}

}  // namespace pos::calc
