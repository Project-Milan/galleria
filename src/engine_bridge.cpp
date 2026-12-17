#include "galleria/engine_bridge.hpp"

#include <charconv>

namespace galleria {

namespace {

constexpr std::string_view kQuerySubscribe = "query:subscribe/";

std::string paramString(const nlohmann::json& v) { return v.is_string() ? v.get<std::string>() : v.dump(); }

} // namespace

void EngineBridge::trigger(const std::string& name, const nlohmann::json& args) {
    const auto arg = [&](size_t i) -> nlohmann::json {
        return args.is_array() && i < args.size() ? args[i] : nlohmann::json();
    };
    if (name == "facet:request") {
        const nlohmann::json facet = arg(0);
        if (!facet.is_string()) return;
        const std::string f = facet.get<std::string>();
        if (mFacets[f]++ == 0) onFacetRequest(f);
        return;
    }
    if (name == "facet:discard") {
        const nlohmann::json facet = arg(0);
        if (!facet.is_string()) return;
        const std::string f = facet.get<std::string>();
        auto it = mFacets.find(f);
        if (it != mFacets.end() && --it->second <= 0) {
            mFacets.erase(it);
            onFacetDiscard(f);
        }
        return;
    }
    if (name.starts_with(kQuerySubscribe)) {
        const uint32_t sub = arg(0).is_number() ? arg(0).get<uint32_t>() : 0;
        nlohmann::json params = nlohmann::json::array();
        for (size_t i = 1; args.is_array() && i < args.size(); ++i) params.push_back(args[i]);
        mQuerySubscribed[sub] = false;
        onQuerySubscribe(sub, name.substr(kQuerySubscribe.size()), params);
        return;
    }
    if (name == "query:unsubscribe") {
        const uint32_t sub = arg(0).is_number() ? arg(0).get<uint32_t>() : 0;
        mQuerySubscribed.erase(sub);
        onQueryUnsubscribe(sub);
        return;
    }
    onEvent(name, args);
}

void EngineBridge::publishFacet(const std::string& name, const nlohmann::json& value) {
    emit("facet:updated:" + name, nlohmann::json::array({value}));
}

void EngineBridge::publishQuery(uint32_t subscription, const nlohmann::json& value) {
    auto it = mQuerySubscribed.find(subscription);
    if (it == mQuerySubscribed.end()) return;
    const bool first = !it->second;
    it->second = true;
    emit((first ? "query:subscribed/" : "query:updated/") + std::to_string(subscription),
         nlohmann::json::array({value}));
}

void EngineBridge::emit(const std::string& event, const nlohmann::json& args) {
    if (mEmit) mEmit(event, args);
}

FixtureBridge::FixtureBridge(nlohmann::json fixtures) : mFixtures(std::move(fixtures)) {
    for (const char* key : {"facets", "queries", "commands"})
        if (!mFixtures.contains(key) || !mFixtures[key].is_object()) mFixtures[key] = nlohmann::json::object();
}

void FixtureBridge::setRoute(const std::string& route) {
    mRouter.reset(route);
    mRouted = true;
}

void FixtureBridge::setQuery(const std::string& name, const nlohmann::json& value) {
    mFixtures["queries"][name] = value;
    for (const auto& [sub, query] : mSubs)
        if (query == name || query.starts_with(name + "/")) publishQuery(sub, value);
}

std::optional<nlohmann::json> FixtureBridge::onMethod(const std::string& name, const nlohmann::json& args) {
    mRequests.push_back("method " + name + " " + args.dump());
    if (name.starts_with("core.router.") && mRouter.call(name, args)) publishFacet("core.router", mRouter.value());
    return std::nullopt;
}

void FixtureBridge::onEvent(const std::string& name, const nlohmann::json& args) {
    if (name == "core:router:requestState") {
        mRequests.push_back("event " + name);
        emit("core:router:changed", nlohmann::json::array({mRouter.state()}));
        return;
    }
    const std::string method = Router::methodForEvent(name);
    if (method.empty()) return;
    mRequests.push_back("event " + name + " " + args.dump());
    if (mRouter.call(method, args)) emit("core:router:changed", nlohmann::json::array({mRouter.state()}));
}

void FixtureBridge::onFacetRequest(const std::string& name) {
    mRequests.push_back("facet " + name);
    const nlohmann::json& facets = mFixtures["facets"];
    if (name == "core.router" && mRouted) publishFacet(name, mRouter.value());
    else if (facets.contains(name)) publishFacet(name, facets[name]);
    else if (mRecordUnknown) publishFacet(name, {{"$recorder", name}});
}

void FixtureBridge::onQuerySubscribe(uint32_t subscription, const std::string& name, const nlohmann::json& params) {
    std::string withParams = name;
    for (const nlohmann::json& p : params) withParams += "/" + paramString(p);
    mRequests.push_back("query " + withParams);
    mSubs[subscription] = withParams;
    const nlohmann::json& queries = mFixtures["queries"];
    if (queries.contains(withParams)) publishQuery(subscription, queries[withParams]);
    else if (queries.contains(name)) publishQuery(subscription, queries[name]);
    else if (mRecordUnknown) publishQuery(subscription, {{"$recorder", withParams}});
}

std::optional<nlohmann::json> FixtureBridge::command(const std::string& group, const std::string& name,
                                                     const nlohmann::json& args) {
    const std::string key = group + "." + name;
    if (mRequests.empty() || mRequests.back() != "command " + key) mRequests.push_back("command " + key);
    const nlohmann::json& commands = mFixtures["commands"];
    if (!commands.contains(key)) return std::nullopt;
    const nlohmann::json& reply = commands[key];
    const nlohmann::json first = args.is_array() && !args.empty() ? args[0] : nlohmann::json();
    if (reply == "$arg0") return first;
    if (reply == "$translate")
        return translate(first.is_string() ? first.get<std::string>() : "",
                         args.is_array() && args.size() > 1 ? args[1] : nlohmann::json());
    return reply;
}

// Bedrock's format arguments: %s / %d in order, or %1$s positional.
std::string FixtureBridge::translate(const std::string& key, const nlohmann::json& params) const {
    const auto it = mLang.find(key);
    const std::string& text = it == mLang.end() ? key : it->second;
    std::string out;
    size_t next = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '%' || i + 1 >= text.size()) {
            out += text[i];
            continue;
        }
        size_t j = i + 1;
        size_t index = 0;
        bool positional = false;
        if (std::isdigit(static_cast<unsigned char>(text[j]))) {
            size_t k = j;
            while (k < text.size() && std::isdigit(static_cast<unsigned char>(text[k]))) ++k;
            if (k < text.size() && text[k] == '$') {
                std::from_chars(text.data() + j, text.data() + k, index);
                positional = true;
                j = k + 1;
            }
        }
        if (j < text.size() && (text[j] == 's' || text[j] == 'd')) {
            const size_t at = positional ? index - 1 : next++;
            if (params.is_array() && at < params.size()) {
                out += paramString(params[at]);
                i = j;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}

std::map<std::string, std::string> parseLang(std::string_view text) {
    std::map<std::string, std::string> out;
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    while (!text.empty()) {
        const size_t nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view() : text.substr(nl + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line.starts_with("##")) continue;
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        std::string_view key = line.substr(0, eq);
        std::string_view value = line.substr(eq + 1);
        if (const size_t tab = value.find('\t'); tab != std::string_view::npos) value = value.substr(0, tab);
        while (!key.empty() && (key.back() == ' ')) key.remove_suffix(1);
        while (!value.empty() && (value.back() == ' ')) value.remove_suffix(1);
        out.emplace(std::string(key), std::string(value));
    }
    return out;
}

} // namespace galleria
