// The page's navigation history. Older bundles read it as the core.router facet (history.list,
// action, length) and drive it through the facet's methods (push, replace, goBack, go); newer ones
// trigger core:router:push / replace / back / go / requestState and listen for core:router:changed.
// Routes say which page shows them (a routes file next to the pages); a route the current page can't show is the
// host's to open.
#pragma once
#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <vector>

namespace galleria {

class Router {
public:
    explicit Router(std::string initial = "/");

    // The facet's value; its methods are {"$method": "core.router.<name>"}.
    nlohmann::json value() const;
    // The core:router:changed event's argument: {length, action, history: [{pathname, search}]}.
    nlohmann::json state() const;
    // Applies a core.router.<name> method call. True when the history changed (publish value()).
    bool call(const std::string& method, const nlohmann::json& args);
    // The core.router.<name> method a core:router:<verb> event stands for, or "" for another event.
    static std::string methodForEvent(const std::string& event);

    const std::string& current() const { return mEntries.back(); }
    const std::string& action() const { return mAction; }
    void reset(std::string route);
    // The whole history (oldest first), to carry it over to the page opened again.
    const std::vector<std::string>& entries() const { return mEntries; }
    void restore(std::vector<std::string> entries) {
        if (entries.empty()) return;
        mEntries = std::move(entries);
        mAction = "PUSH";
    }

private:
    nlohmann::json list() const;

    std::vector<std::string> mEntries; // pathname + search
    std::string mAction = "PUSH";
};

// A routes file: which page serves a route. Patterns use :param and :param? segments.
class RouteTable {
public:
    static std::optional<RouteTable> parse(const std::string& json);
    // Adds another route file's routes after these (a bundle may split them over several).
    void append(const RouteTable& other) {
        mEntries.insert(mEntries.end(), other.mEntries.begin(), other.mEntries.end());
    }
    // The page (its file's path) that serves `route`, or "" when none does.
    std::string pageFor(const std::string& route) const;
    // As pageFor, or else the page serving a route under it: a page's router redirects such a parent
    // route itself (a page pushes /list, which its router replaces with /list/all).
    std::string pageForParent(const std::string& route) const;

private:
    struct Entry {
        std::string page;
        std::string pattern;
    };
    std::vector<Entry> mEntries;
};

bool routeMatches(const std::string& pattern, const std::string& route);

} // namespace galleria
