// JsEngine on QuickJS. Native functions are C closures carrying an index into a table of NativeFn.
#include "galleria/js_engine.hpp"

#include <quickjs.h>

#include <cmath>
#include <map>
#include <string>

namespace galleria {

namespace {

class QuickJsEngine final : public JsEngine {
public:
    QuickJsEngine() {
        mRuntime = JS_NewRuntime();
        JS_SetMaxStackSize(mRuntime, 4u << 20); // React's reconciler recurses deeply
        mCtx = JS_NewContext(mRuntime);
        JS_SetContextOpaque(mCtx, this);
    }
    ~QuickJsEngine() override {
        for (auto& [name, obj] : mSpaces) JS_FreeValue(mCtx, obj);
        JS_FreeContext(mCtx);
        JS_FreeRuntime(mRuntime);
    }

    void defineNative(std::string_view space, std::string_view name, NativeFn fn) override {
        const std::string key(space);
        auto it = mSpaces.find(key);
        if (it == mSpaces.end()) {
            JSValue obj = JS_NewObject(mCtx);
            JSValue global = JS_GetGlobalObject(mCtx);
            JS_SetPropertyStr(mCtx, global, key.c_str(), JS_DupValue(mCtx, obj));
            JS_FreeValue(mCtx, global);
            it = mSpaces.emplace(key, obj).first;
        }
        mNatives.push_back(std::move(fn));
        JSValue data = JS_NewInt32(mCtx, static_cast<int32_t>(mNatives.size() - 1));
        JSValue f = JS_NewCFunctionData(mCtx, &QuickJsEngine::trampoline, 0, 0, 1, &data);
        JS_FreeValue(mCtx, data);
        JS_SetPropertyStr(mCtx, it->second, std::string(name).c_str(), f);
    }

    bool eval(std::string_view source, std::string_view filename) override {
        const std::string src(source), file(filename);
        JSValue v = JS_Eval(mCtx, src.c_str(), src.size(), file.c_str(), JS_EVAL_TYPE_GLOBAL);
        const bool ok = !JS_IsException(v);
        if (!ok) reportException("eval " + file);
        JS_FreeValue(mCtx, v);
        return ok;
    }

    JsBytecode compile(std::string_view source, std::string_view filename) override {
        const std::string src(source), file(filename);
        JSValue fn =
            JS_Eval(mCtx, src.c_str(), src.size(), file.c_str(), JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        JsBytecode out;
        if (JS_IsException(fn)) {
            reportException("compile " + file);
            return out;
        }
        size_t size = 0;
        uint8_t* buf = JS_WriteObject(mCtx, &size, fn, JS_WRITE_OBJ_BYTECODE);
        if (buf) {
            out.bytes.assign(buf, buf + size);
            js_free(mCtx, buf);
        }
        JS_FreeValue(mCtx, fn);
        return out;
    }

    bool run(const JsBytecode& code) override {
        if (code.bytes.empty()) return false;
        JSValue fn = JS_ReadObject(mCtx, code.bytes.data(), code.bytes.size(), JS_READ_OBJ_BYTECODE);
        if (JS_IsException(fn)) {
            reportException("load bytecode");
            return false;
        }
        JSValue v = JS_EvalFunction(mCtx, fn); // takes ownership of fn
        const bool ok = !JS_IsException(v);
        if (!ok) reportException("run bytecode");
        JS_FreeValue(mCtx, v);
        return ok;
    }

    JsValue call(std::string_view name, std::span<const JsValue> args) override {
        JSValue global = JS_GetGlobalObject(mCtx);
        JSValue fn = JS_GetPropertyStr(mCtx, global, std::string(name).c_str());
        JsValue result = JsUndefined{};
        if (JS_IsFunction(mCtx, fn)) {
            std::vector<JSValue> argv;
            argv.reserve(args.size());
            for (const JsValue& a : args) argv.push_back(toJs(a));
            JSValue r = JS_Call(mCtx, fn, global, static_cast<int>(argv.size()), argv.data());
            if (JS_IsException(r)) reportException(std::string("call ") + std::string(name));
            else result = fromJs(r);
            JS_FreeValue(mCtx, r);
            for (JSValue& a : argv) JS_FreeValue(mCtx, a);
        }
        JS_FreeValue(mCtx, fn);
        JS_FreeValue(mCtx, global);
        return result;
    }

    int runJobs() override {
        int ran = 0;
        for (;;) {
            JSContext* jobCtx = nullptr;
            const int r = JS_ExecutePendingJob(mRuntime, &jobCtx);
            if (r == 0) break;
            if (r < 0) reportException("promise job");
            ++ran;
        }
        return ran;
    }

    void setErrorHandler(std::function<void(const std::string&)> handler) override { mOnError = std::move(handler); }

    size_t memoryUsed() const override {
        JSMemoryUsage mem{};
        JS_ComputeMemoryUsage(mRuntime, &mem);
        return static_cast<size_t>(mem.malloc_size);
    }

private:
    static JSValue trampoline(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int, JSValue* data) {
        auto* self = static_cast<QuickJsEngine*>(JS_GetContextOpaque(ctx));
        int32_t index = 0;
        JS_ToInt32(ctx, &index, data[0]);
        std::vector<JsValue> args;
        args.reserve(static_cast<size_t>(argc));
        for (int i = 0; i < argc; ++i) args.push_back(self->fromJs(argv[i]));
        const JsValue result = self->mNatives[static_cast<size_t>(index)](JsArgs{args});
        return self->toJs(result);
    }

    JsValue fromJs(JSValueConst v) {
        if (JS_IsUndefined(v)) return JsUndefined{};
        if (JS_IsNull(v)) return JsNull{};
        if (JS_IsBool(v)) return JS_ToBool(mCtx, v) != 0;
        if (JS_IsNumber(v)) {
            double d = 0;
            JS_ToFloat64(mCtx, &d, v);
            return d;
        }
        if (JS_IsArray(mCtx, v)) {
            std::vector<double> out;
            JSValue len = JS_GetPropertyStr(mCtx, v, "length");
            uint32_t n = 0;
            JS_ToUint32(mCtx, &n, len);
            JS_FreeValue(mCtx, len);
            for (uint32_t i = 0; i < n; ++i) {
                JSValue e = JS_GetPropertyUint32(mCtx, v, i);
                double d = 0;
                JS_ToFloat64(mCtx, &d, e);
                JS_FreeValue(mCtx, e);
                out.push_back(d);
            }
            return out;
        }
        size_t len = 0;
        const char* s = JS_ToCStringLen(mCtx, &len, v);
        std::string out = s ? std::string(s, len) : std::string();
        JS_FreeCString(mCtx, s);
        return out;
    }

    JSValue toJs(const JsValue& v) {
        if (std::holds_alternative<JsUndefined>(v)) return JS_UNDEFINED;
        if (std::holds_alternative<JsNull>(v)) return JS_NULL;
        if (const bool* b = std::get_if<bool>(&v)) return JS_NewBool(mCtx, *b);
        if (const double* d = std::get_if<double>(&v)) return JS_NewFloat64(mCtx, *d);
        if (const std::string* s = std::get_if<std::string>(&v)) return JS_NewStringLen(mCtx, s->data(), s->size());
        const auto& list = std::get<std::vector<double>>(v);
        JSValue arr = JS_NewArray(mCtx);
        for (size_t i = 0; i < list.size(); ++i)
            JS_SetPropertyUint32(mCtx, arr, static_cast<uint32_t>(i), JS_NewFloat64(mCtx, list[i]));
        return arr;
    }

    void reportException(const std::string& where) {
        JSValue exc = JS_GetException(mCtx);
        std::string text = where + ": " + std::get<std::string>(fromJsString(exc));
        JSValue stack = JS_GetPropertyStr(mCtx, exc, "stack");
        if (JS_IsString(stack)) text += "\n" + std::get<std::string>(fromJsString(stack));
        JS_FreeValue(mCtx, stack);
        JS_FreeValue(mCtx, exc);
        if (mOnError) mOnError(text);
    }

    JsValue fromJsString(JSValueConst v) {
        size_t len = 0;
        const char* s = JS_ToCStringLen(mCtx, &len, v);
        std::string out = s ? std::string(s, len) : std::string("(unprintable)");
        JS_FreeCString(mCtx, s);
        return out;
    }

    JSRuntime* mRuntime = nullptr;
    JSContext* mCtx = nullptr;
    std::map<std::string, JSValue> mSpaces;
    std::vector<NativeFn> mNatives;
    std::function<void(const std::string&)> mOnError;
};

} // namespace

std::unique_ptr<JsEngine> createQuickJsEngine() { return std::make_unique<QuickJsEngine>(); }

} // namespace galleria
