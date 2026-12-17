// An engine bridge assembled from providers: what a game knows, registered by name. Facets and
// queries are functions of the game's state; update() re-evaluates one for every live
// subscription and publishes what changed. Commands and methods are callbacks. Anything nobody
// registered goes unanswered (and is logged once), as a real engine would leave it.
#pragma once
#include "galleria/engine_bridge.hpp"

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace galleria {

class FacetRegistry : public EngineBridge {
public:
    using FacetFn = std::function<nlohmann::json()>;
    using QueryFn = std::function<nlohmann::json(const nlohmann::json& params)>;
    using CallFn = std::function<std::optional<nlohmann::json>(const nlohmann::json& args)>;

    void facet(const std::string& name, FacetFn fn) { mFacets[name] = std::move(fn); }
    void query(const std::string& name, QueryFn fn) { mQueries[name] = std::move(fn); }
    // A command: "group.name".
    void command(const std::string& name, CallFn fn) { mCommands[name] = std::move(fn); }
    // A method of a published value ({"$method": name}).
    void method(const std::string& name, CallFn fn) { mMethods[name] = std::move(fn); }
    // An event the page triggers (engine.trigger(name, ...args)), e.g. core:router:push.
    void event(const std::string& name, CallFn fn) { mEvents[name] = std::move(fn); }

    // Re-evaluates a facet or query for its live subscriptions; publishes the values that changed.
    void update(const std::string& name);
    void updateAll();

    // A facet or query nobody provides is answered with a recording stand-in that logs every
    // property the page reads ("shape <name> <path>"): the shape to provide (debugging).
    void setRecordUnknown(bool on) { mRecordUnknown = on; }

    // What the page asked for that nobody provides (for coverage).
    const std::set<std::string>& unanswered() const { return mUnanswered; }

    std::optional<nlohmann::json> command(const std::string& group, const std::string& name,
                                          const nlohmann::json& args) override;
    std::optional<nlohmann::json> onMethod(const std::string& name, const nlohmann::json& args) override;

protected:
    void onFacetRequest(const std::string& name) override;
    void onFacetDiscard(const std::string& name) override;
    void onQuerySubscribe(uint32_t subscription, const std::string& name, const nlohmann::json& params) override;
    void onQueryUnsubscribe(uint32_t subscription) override;
    void onEvent(const std::string& name, const nlohmann::json& args) override;

private:
    void missing(const std::string& what);

    std::map<std::string, FacetFn> mFacets;
    std::map<std::string, QueryFn> mQueries;
    std::map<std::string, CallFn> mCommands, mMethods, mEvents;
    struct Sub {
        std::string name;
        nlohmann::json params;
        nlohmann::json last;
    };
    std::map<uint32_t, Sub> mSubs;
    std::map<std::string, nlohmann::json> mLiveFacets; // requested facet → last value sent
    std::set<std::string> mUnanswered;
    bool mRecordUnknown = false;
};

} // namespace galleria
