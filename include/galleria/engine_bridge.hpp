// The page's `window.engine`: the message bus between the UI bundle and the game.
//
//   facets   page: trigger("facet:request", name)          engine: "facet:updated:<name>"(value)
//            page: trigger("facet:discard", name)
//   queries  page: trigger("query:subscribe/<name>", subId, ...params)
//            engine: "query:subscribed/<subId>"(value), then "query:updated/<subId>"(value)
//            page: trigger("query:unsubscribe", subId)
//   commands page: __commands__[group][name](...args) → a value, synchronously
//
// EngineBridge decodes that protocol into virtual calls and lets the game publish values back. A
// value is JSON, where {"$method": "<name>"} anywhere becomes a function on the page that calls
// back into onMethod synchronously (a facet's methods, as the router's history.push), and
// {"$recorder": "<name>"} a recording stand-in (debugging).
#pragma once
#include "galleria/router.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace galleria {

class EngineBridge {
public:
    // Delivers an event to the page: name + argument list.
    using Emit = std::function<void(const std::string& event, const nlohmann::json& args)>;

    virtual ~EngineBridge() = default;

    void attach(Emit emit) { mEmit = std::move(emit); }

    // From the page.
    void trigger(const std::string& name, const nlohmann::json& args);
    virtual std::optional<nlohmann::json> command(const std::string& group, const std::string& name,
                                                  const nlohmann::json& args) = 0;
    // A {"$method": name} function in a published value, called by the page.
    virtual std::optional<nlohmann::json> onMethod(const std::string& name, const nlohmann::json& args) {
        (void)name;
        (void)args;
        return std::nullopt;
    }

    // To the page.
    void publishFacet(const std::string& name, const nlohmann::json& value);
    void publishQuery(uint32_t subscription, const nlohmann::json& value);
    void emit(const std::string& event, const nlohmann::json& args = nlohmann::json::array());

    bool facetActive(const std::string& name) const { return mFacets.count(name) != 0; }

protected:
    virtual void onFacetRequest(const std::string& name) = 0;
    virtual void onFacetDiscard(const std::string& name) { (void)name; }
    virtual void onQuerySubscribe(uint32_t subscription, const std::string& name, const nlohmann::json& params) = 0;
    virtual void onQueryUnsubscribe(uint32_t subscription) { (void)subscription; }
    // Every other event the page triggers (telemetry, core:exception, …).
    virtual void onEvent(const std::string& name, const nlohmann::json& args) {
        (void)name;
        (void)args;
    }

private:
    Emit mEmit;
    std::map<std::string, int> mFacets;        // requested facet → request count
    std::map<uint32_t, bool> mQuerySubscribed; // subscription → first value sent
};

// Answers from a fixture document ({"facets": {}, "queries": {}, "commands": {}}),
// for tests and the trace tool. Query keys are "name" or "name/param1/param2". A command value of
// "$translate" looks the key up in the .lang table; "$arg0" echoes the first argument. Unnamed facets
// and queries get a recorder when recordUnknown is set, else no answer.
class FixtureBridge final : public EngineBridge {
public:
    explicit FixtureBridge(nlohmann::json fixtures);

    void setRoute(const std::string& route);                     // what core.router reports
    void setLang(std::map<std::string, std::string> lang) { mLang = std::move(lang); }
    void setRecordUnknown(bool on) { mRecordUnknown = on; }

    std::optional<nlohmann::json> command(const std::string& group, const std::string& name,
                                          const nlohmann::json& args) override;
    std::optional<nlohmann::json> onMethod(const std::string& name, const nlohmann::json& args) override;

    // Replaces a query's fixture value and republishes it to the live subscriptions.
    void setQuery(const std::string& name, const nlohmann::json& value);
    const Router& router() const { return mRouter; }

    // Everything the page asked for, in order ("facet <name>", "query <name>/<params>", "command g.n").
    const std::vector<std::string>& requests() const { return mRequests; }

protected:
    void onFacetRequest(const std::string& name) override;
    void onQuerySubscribe(uint32_t subscription, const std::string& name, const nlohmann::json& params) override;
    void onQueryUnsubscribe(uint32_t subscription) override { mSubs.erase(subscription); }
    void onEvent(const std::string& name, const nlohmann::json& args) override;

private:
    std::string translate(const std::string& key, const nlohmann::json& params) const;

    nlohmann::json mFixtures;
    std::map<std::string, std::string> mLang;
    bool mRecordUnknown = false;
    std::vector<std::string> mRequests;
    Router mRouter{"/"};
    bool mRouted = false;
    std::map<uint32_t, std::string> mSubs; // live query subscriptions → their names (with params)
};

// Reads a Bedrock .lang file: key=value lines; a tab starts a trailing comment, "##" a comment line.
std::map<std::string, std::string> parseLang(std::string_view text);

} // namespace galleria
