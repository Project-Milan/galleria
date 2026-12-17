#include "galleria/js_engine.hpp"

#include <charconv>
#include <cmath>

namespace galleria {

double JsArgs::number(size_t i, double fallback) const {
    if (i >= values.size()) return fallback;
    const JsValue& v = values[i];
    if (const double* d = std::get_if<double>(&v)) return *d;
    if (const bool* b = std::get_if<bool>(&v)) return *b ? 1 : 0;
    if (const std::string* s = std::get_if<std::string>(&v)) {
        double out = fallback;
        std::from_chars(s->data(), s->data() + s->size(), out);
        return out;
    }
    return fallback;
}

std::string JsArgs::string(size_t i) const {
    if (i >= values.size()) return {};
    const JsValue& v = values[i];
    if (const std::string* s = std::get_if<std::string>(&v)) return *s;
    if (const bool* b = std::get_if<bool>(&v)) return *b ? "true" : "false";
    if (const double* d = std::get_if<double>(&v)) {
        if (std::floor(*d) == *d && std::fabs(*d) < 1e15) return std::to_string(static_cast<long long>(*d));
        return std::to_string(*d);
    }
    return {};
}

bool JsArgs::boolean(size_t i) const {
    if (i >= values.size()) return false;
    const JsValue& v = values[i];
    if (const bool* b = std::get_if<bool>(&v)) return *b;
    if (const double* d = std::get_if<double>(&v)) return *d != 0;
    if (const std::string* s = std::get_if<std::string>(&v)) return !s->empty();
    return false;
}

} // namespace galleria
