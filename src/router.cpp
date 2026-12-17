#include "galleria/router.hpp"

namespace galleria {

namespace {

std::vector<std::string> segments(const std::string& path) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < path.size()) {
        while (i < path.size() && path[i] == '/') ++i;
        const size_t j = path.find('/', i);
        const std::string seg = path.substr(i, j == std::string::npos ? std::string::npos : j - i);
        if (!seg.empty()) out.push_back(seg);
        if (j == std::string::npos) break;
        i = j;
    }
    return out;
}

} // namespace

Router::Router(std::string initial) { mEntries.push_back(std::move(initial)); }

void Router::reset(std::string route) {
    mEntries.assign(1, std::move(route));
    mAction = "PUSH";
}

nlohmann::json Router::list() const {
    nlohmann::json entries = nlohmann::json::array();
    for (const std::string& entry : mEntries) {
        const size_t query = entry.find('?');
        entries.push_back(
            {{"pathname", entry.substr(0, query)}, {"search", query == std::string::npos ? "" : entry.substr(query)}});
    }
    return entries;
}

nlohmann::json Router::state() const { return {{"length", mEntries.size()}, {"action", mAction}, {"history", list()}}; }

std::string Router::methodForEvent(const std::string& event) {
    if (event == "core:router:push") return "core.router.push";
    if (event == "core:router:replace") return "core.router.replace";
    if (event == "core:router:back") return "core.router.goBack";
    if (event == "core:router:go") return "core.router.go";
    return {};
}

nlohmann::json Router::value() const {
    const auto method = [](const char* name) {
        return nlohmann::json{{"$method", std::string("core.router.") + name}};
    };
    return {{"history",
             {{"action", mAction},
              {"length", mEntries.size()},
              {"list", list()},
              {"push", method("push")},
              {"replace", method("replace")},
              {"goBack", method("goBack")},
              {"go", method("go")}}}};
}

bool Router::call(const std::string& method, const nlohmann::json& args) {
    const nlohmann::json first = args.is_array() && !args.empty() ? args[0] : nlohmann::json();
    if (method == "core.router.push" && first.is_string()) {
        mEntries.push_back(first.get<std::string>());
        mAction = "PUSH";
        return true;
    }
    if (method == "core.router.replace" && first.is_string()) {
        mEntries.back() = first.get<std::string>();
        mAction = "REPLACE";
        return true;
    }
    if (method == "core.router.goBack" || (method == "core.router.go" && first.is_number() && first.get<int>() < 0)) {
        int steps = method == "core.router.goBack" ? 1 : -first.get<int>();
        bool changed = false;
        while (steps-- > 0 && mEntries.size() > 1) {
            mEntries.pop_back();
            changed = true;
        }
        if (changed) mAction = "POP";
        return changed;
    }
    return false;
}

bool routeMatches(const std::string& pattern, const std::string& route) {
    const std::string path = route.substr(0, route.find_first_of("?#"));
    const std::vector<std::string> p = segments(pattern), r = segments(path);
    size_t i = 0;
    for (const std::string& seg : p) {
        const bool param = !seg.empty() && seg[0] == ':';
        const bool optional = param && seg.back() == '?';
        if (i >= r.size()) {
            if (optional) continue;
            return false;
        }
        if (!param && seg != r[i]) return false;
        ++i;
    }
    return i == r.size();
}

std::optional<RouteTable> RouteTable::parse(const std::string& json) {
    const nlohmann::json j = nlohmann::json::parse(json, nullptr, false);
    if (!j.is_object() || !j.contains("routes") || !j["routes"].is_array()) return std::nullopt;
    RouteTable t;
    for (const nlohmann::json& page : j["routes"]) {
        std::string file = page.value("fileName", "");
        while (file.starts_with("/")) file.erase(0, 1);
        if (!page.contains("supportedRoutes")) continue;
        for (const nlohmann::json& r : page["supportedRoutes"])
            if (r.contains("route") && r["route"].is_string())
                t.mEntries.push_back({file, r["route"].get<std::string>()});
    }
    return t;
}

std::string RouteTable::pageFor(const std::string& route) const {
    for (const Entry& e : mEntries)
        if (routeMatches(e.pattern, route)) return e.page;
    return {};
}

std::string RouteTable::pageForParent(const std::string& route) const {
    if (std::string page = pageFor(route); !page.empty()) return page;
    const std::vector<std::string> r = segments(route.substr(0, route.find_first_of("?#")));
    if (r.empty()) return {};
    for (const Entry& e : mEntries) {
        const std::vector<std::string> p = segments(e.pattern);
        if (p.size() <= r.size()) continue;
        bool prefix = true;
        for (size_t i = 0; i < r.size() && prefix; ++i) prefix = (!p[i].empty() && p[i][0] == ':') || p[i] == r[i];
        if (prefix) return e.page;
    }
    return {};
}

} // namespace galleria
