// CSS selectors (Selectors Level 3 plus :not/:is lists): parsing, specificity and matching against
// the document. Pseudo-elements (::before / ::after) are recorded on the selector; matching the
// element they belong to is the caller's business (the cascade builds their boxes).
#pragma once
#include "galleria/css/tokenizer.hpp"
#include "galleria/dom.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace galleria::css {

struct ComplexSelector;

enum class PseudoElement : uint8_t { None, Before, After, Placeholder, Selection, Scrollbar, Other };

// Interaction state an element can be in, for :hover / :active / :focus.
enum ElementState : uint8_t {
    StateHover = 1 << 0,
    StateActive = 1 << 1,
    StateFocus = 1 << 2,
    StateFocusVisible = 1 << 3,
    StateFocusWithin = 1 << 4,
    StateChecked = 1 << 5,
    StateDisabled = 1 << 6,
};

struct SimpleSelector {
    enum class Kind : uint8_t {
        Universal,
        Type,       // value = tag
        Id,         // value
        Class,      // value
        Attribute,  // value = name, op + operand
        PseudoClass // value = name; a/b for nth-*; args for :not / :is / :where
    };
    enum class AttrOp : uint8_t { Exists, Equals, Includes, DashMatch, Prefix, Suffix, Substring };

    Kind kind = Kind::Universal;
    std::string value;
    AttrOp op = AttrOp::Exists;
    std::string operand;
    bool caseInsensitive = false;
    int a = 0, b = 0;                       // nth-child(an+b)
    std::vector<ComplexSelector> args;   // :not() / :is() / :where()
};

struct CompoundSelector {
    std::vector<SimpleSelector> parts; // empty = universal
};

enum class Combinator : uint8_t { Descendant, Child, NextSibling, SubsequentSibling };

struct ComplexSelector {
    // compounds[0] is the leftmost; combinators[i] joins compounds[i] and compounds[i + 1].
    std::vector<CompoundSelector> compounds;
    std::vector<Combinator> combinators;
    PseudoElement pseudoElement = PseudoElement::None;
    std::array<uint16_t, 3> specificity{}; // ids, classes/attributes/pseudo-classes, types/pseudo-elements
    bool unsupported = false;              // contains something this engine never matches
};

using SelectorList = std::vector<ComplexSelector>;

std::optional<SelectorList> parseSelectorList(const std::vector<Token>& tokens, size_t begin, size_t end);
std::optional<SelectorList> parseSelectorList(std::string_view text);

// What matching needs beyond the tree: interaction state and the page direction.
struct MatchContext {
    std::function<uint8_t(NodeId)> state; // ElementState bits; null = no state
};

// Whether `element` matches `sel`, ignoring its pseudo-element (the caller filters on that).
bool matches(const Document& doc, NodeId element, const ComplexSelector& sel, const MatchContext& ctx = {});
bool matchesAny(const Document& doc, NodeId element, const SelectorList& list, const MatchContext& ctx = {});

// Elements under `root` (exclusive) matching `list`, in tree order (querySelectorAll).
std::vector<NodeId> querySelectorAll(const Document& doc, NodeId root, const SelectorList& list, bool firstOnly,
                                     const MatchContext& ctx = {});

} // namespace galleria::css
