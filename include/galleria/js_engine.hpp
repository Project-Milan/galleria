// The seam between the web UI and a JavaScript engine. Everything engine-specific sits behind this
// interface: the DOM and the browser surface are plain native functions plus a JS prelude, so a
// different engine only needs this adapter. Values cross it as scalars, number lists or JSON text.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace galleria {

struct JsUndefined {
    bool operator==(const JsUndefined&) const = default;
};
struct JsNull {
    bool operator==(const JsNull&) const = default;
};
using JsValue = std::variant<JsUndefined, JsNull, bool, double, std::string, std::vector<double>>;

// Reads of an argument list that tolerate missing or mistyped arguments, as script callers expect.
struct JsArgs {
    std::span<const JsValue> values;

    size_t size() const { return values.size(); }
    bool has(size_t i) const { return i < values.size() && !std::holds_alternative<JsUndefined>(values[i]); }
    double number(size_t i, double fallback = 0) const;
    uint32_t id(size_t i) const { return static_cast<uint32_t>(number(i)); }
    std::string string(size_t i) const; // numbers and bools are formatted; undefined/null give ""
    bool boolean(size_t i) const;
};

using NativeFn = std::function<JsValue(const JsArgs&)>;

// Compiled script, to skip parsing on a later run of the same source.
struct JsBytecode {
    std::vector<uint8_t> bytes;
};

class JsEngine {
public:
    virtual ~JsEngine() = default;

    // Defines `name` (e.g. "createElement") on the global object `space` (e.g. "__native").
    virtual void defineNative(std::string_view space, std::string_view name, NativeFn fn) = 0;

    // Runs a classic script. False on an exception (reported through the error handler).
    virtual bool eval(std::string_view source, std::string_view filename) = 0;
    // Compiles without running, for caching. Empty bytes on a syntax error.
    virtual JsBytecode compile(std::string_view source, std::string_view filename) = 0;
    virtual bool run(const JsBytecode& code) = 0;

    // Calls the global function `name`. Undefined when it is missing or throws.
    virtual JsValue call(std::string_view name, std::span<const JsValue> args) = 0;

    // Runs queued promise reactions; returns how many ran.
    virtual int runJobs() = 0;

    // Script exceptions and engine errors, with the stack when there is one.
    virtual void setErrorHandler(std::function<void(const std::string&)> handler) = 0;

    virtual size_t memoryUsed() const = 0;
};

// The QuickJS adapter (the vendored engine the client already embeds).
std::unique_ptr<JsEngine> createQuickJsEngine();

} // namespace galleria
