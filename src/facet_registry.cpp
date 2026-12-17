#include "galleria/facet_registry.hpp"

#include "galleria/log.hpp"

namespace galleria {

void FacetRegistry::missing(const std::string& what) {
    if (mUnanswered.insert(what).second) PORTA_DEBUG(kLog, "web ui: nothing provides {}", what);
}

void FacetRegistry::onFacetRequest(const std::string& name) {
    const auto it = mFacets.find(name);
    if (it == mFacets.end()) {
        missing("facet " + name);
        if (mRecordUnknown) publishFacet(name, {{"$recorder", name}});
        return;
    }
    nlohmann::json v = it->second();
    mLiveFacets[name] = v;
    publishFacet(name, v);
}

void FacetRegistry::onFacetDiscard(const std::string& name) { mLiveFacets.erase(name); }

void FacetRegistry::onQuerySubscribe(uint32_t subscription, const std::string& name, const nlohmann::json& params) {
    const auto it = mQueries.find(name);
    if (it == mQueries.end()) {
        missing("query " + name);
        if (mRecordUnknown) publishQuery(subscription, {{"$recorder", name}});
        return;
    }
    Sub s{name, params, it->second(params)};
    publishQuery(subscription, s.last);
    mSubs[subscription] = std::move(s);
}

void FacetRegistry::onQueryUnsubscribe(uint32_t subscription) { mSubs.erase(subscription); }

void FacetRegistry::update(const std::string& name) {
    if (const auto f = mFacets.find(name); f != mFacets.end()) {
        if (auto live = mLiveFacets.find(name); live != mLiveFacets.end()) {
            nlohmann::json v = f->second();
            if (v != live->second) {
                live->second = v;
                publishFacet(name, v);
            }
        }
    }
    if (const auto q = mQueries.find(name); q != mQueries.end()) {
        for (auto& [sub, s] : mSubs) {
            if (s.name != name) continue;
            nlohmann::json v = q->second(s.params);
            if (v != s.last) {
                s.last = v;
                publishQuery(sub, v);
            }
        }
    }
}

void FacetRegistry::updateAll() {
    for (const auto& [name, fn] : mFacets) update(name);
    for (const auto& [name, fn] : mQueries) update(name);
}

std::optional<nlohmann::json> FacetRegistry::command(const std::string& group, const std::string& name,
                                                     const nlohmann::json& args) {
    const std::string key = group + "." + name;
    const auto it = mCommands.find(key);
    if (it == mCommands.end()) {
        missing("command " + key);
        return std::nullopt;
    }
    return it->second(args);
}

std::optional<nlohmann::json> FacetRegistry::onMethod(const std::string& name, const nlohmann::json& args) {
    const auto it = mMethods.find(name);
    if (it == mMethods.end()) {
        missing("method " + name);
        return std::nullopt;
    }
    return it->second(args);
}

void FacetRegistry::onEvent(const std::string& name, const nlohmann::json& args) {
    const auto it = mEvents.find(name);
    if (it == mEvents.end()) {
        missing("event " + name);
        return;
    }
    (void)it->second(args);
}

} // namespace galleria
