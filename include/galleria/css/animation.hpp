// CSS transitions and @keyframes animations over the computed styles.
//
// After each fresh cascade the animator compares every element's new values with its previous ones
// and starts transitions for the properties its transition-* lists name; it starts, restarts or
// stops the animations animation-name lists. Each frame it writes the current animated values over
// the computed styles (so later stages just read them) and queues the transition / animation events
// for the page.
#pragma once
#include "galleria/css/properties.hpp"
#include "galleria/css/style.hpp"
#include "galleria/dom.hpp"

#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace galleria::css {

// A timing function (CSS Easing): progress 0..1 → eased progress.
struct Easing {
    enum class Kind : uint8_t { Linear, Bezier, Steps } kind = Kind::Bezier;
    float x1 = 0.25f, y1 = 0.1f, x2 = 0.25f, y2 = 1.0f; // `ease`
    int steps = 1;
    bool jumpStart = false; // steps(n, start)
    float apply(float t) const;
};
Easing parseEasing(std::string_view value);

// The interpolated value between two computed values of a property at progress `t`
// (discrete properties switch at the midpoint).
std::string interpolate(Property p, const std::string& from, const std::string& to, float t, const LengthContext& ctx);

struct AnimationEvent {
    NodeId node = kNoNode;
    std::string type;  // transitionend, animationstart, …
    std::string name;  // the property (transitions) or the animation name
    float elapsed = 0; // seconds
};

class Animator {
public:
    // After a fresh cascade: start / retarget / cancel transitions and animations, then write values.
    // `only`: just these elements were restyled (the rest kept their styles).
    void restyled(const Document& doc, StyleEngine& styles, double nowMs, const std::vector<NodeId>* only = nullptr);
    // Writes the values at `nowMs` over the computed styles.
    struct Frame {
        bool active = false;      // something is animating (repaint)
        bool layoutDirty = false; // a layout-affecting property moved (lay out again)
    };
    Frame apply(StyleEngine& styles, double nowMs);
    std::vector<AnimationEvent> takeEvents() { return std::exchange(mEvents, {}); }
    bool running() const;

private:
    struct Transition {
        std::string from, to; // computed values
        double start = 0;     // ms, including the delay
        float duration = 0;   // ms
        Easing easing;
        bool started = false;
    };
    struct Running {
        std::string name;
        double start = 0; // ms the animation was applied (its delay counts from here)
        int iteration = -1;
        bool started = false, ended = false;
    };
    struct NodeState {
        std::array<std::string, kPropertyCount> last; // the previous cascade's values (for transitions)
        bool seen = false;
        std::map<Property, Transition> transitions;
        std::vector<Running> animations;
    };

    void applyNode(NodeId id, NodeState& st, ComputedStyle& s, double nowMs, Frame& frame);

    std::unordered_map<NodeId, NodeState> mNodes;
    std::vector<AnimationEvent> mEvents;
    const StyleEngine* mEngine = nullptr;
};

bool affectsLayout(Property p);

} // namespace galleria::css
