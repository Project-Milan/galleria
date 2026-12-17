#include "galleria/css/selector.hpp"

#include <algorithm>
#include <cctype>

namespace galleria::css {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

class Parser {
public:
    Parser(const std::vector<Token>& t, size_t begin, size_t end) : mTokens(t), mPos(begin), mEnd(end) {}

    std::optional<SelectorList> list() {
        SelectorList out;
        for (;;) {
            skipSpace();
            std::optional<ComplexSelector> sel = complex();
            if (!sel) return std::nullopt;
            out.push_back(std::move(*sel));
            skipSpace();
            if (atEnd()) return out;
            if (type() != TokenType::Comma) return std::nullopt;
            ++mPos;
        }
    }

private:
    bool atEnd() const { return mPos >= mEnd; }
    TokenType type() const { return atEnd() ? TokenType::Eof : mTokens[mPos].type; }
    const Token& tok() const { return mTokens[mPos]; }
    bool isDelim(char c) const { return type() == TokenType::Delim && tok().value[0] == c; }
    void skipSpace() {
        while (type() == TokenType::Whitespace) ++mPos;
    }

    std::optional<ComplexSelector> complex() {
        ComplexSelector sel;
        std::optional<CompoundSelector> first = compound(sel);
        if (!first) return std::nullopt;
        sel.compounds.push_back(std::move(*first));
        for (;;) {
            const bool hadSpace = type() == TokenType::Whitespace;
            skipSpace();
            if (atEnd() || type() == TokenType::Comma || type() == TokenType::RightParen) break;
            Combinator comb = Combinator::Descendant;
            if (isDelim('>')) comb = Combinator::Child;
            else if (isDelim('+')) comb = Combinator::NextSibling;
            else if (isDelim('~')) comb = Combinator::SubsequentSibling;
            else if (!hadSpace) return std::nullopt;
            if (comb != Combinator::Descendant) {
                ++mPos;
                skipSpace();
            }
            if (sel.pseudoElement != PseudoElement::None) return std::nullopt; // nothing after a pseudo-element
            std::optional<CompoundSelector> next = compound(sel);
            if (!next) return std::nullopt;
            sel.combinators.push_back(comb);
            sel.compounds.push_back(std::move(*next));
        }
        return sel;
    }

    std::optional<CompoundSelector> compound(ComplexSelector& owner) {
        CompoundSelector c;
        bool any = false;
        if (type() == TokenType::Ident) {
            SimpleSelector s;
            s.kind = SimpleSelector::Kind::Type;
            s.value = lower(tok().value);
            c.parts.push_back(std::move(s));
            owner.specificity[2]++;
            ++mPos;
            any = true;
        } else if (isDelim('*')) {
            ++mPos;
            any = true;
        }
        for (;;) {
            if (type() == TokenType::Hash) {
                SimpleSelector s;
                s.kind = SimpleSelector::Kind::Id;
                s.value = tok().value;
                c.parts.push_back(std::move(s));
                owner.specificity[0]++;
                ++mPos;
            } else if (isDelim('.')) {
                ++mPos;
                if (type() != TokenType::Ident) return std::nullopt;
                SimpleSelector s;
                s.kind = SimpleSelector::Kind::Class;
                s.value = tok().value;
                c.parts.push_back(std::move(s));
                owner.specificity[1]++;
                ++mPos;
            } else if (type() == TokenType::LeftSquare) {
                ++mPos;
                std::optional<SimpleSelector> s = attribute();
                if (!s) return std::nullopt;
                c.parts.push_back(std::move(*s));
                owner.specificity[1]++;
            } else if (type() == TokenType::Colon) {
                ++mPos;
                if (type() == TokenType::Colon) { // ::pseudo-element
                    ++mPos;
                    if (type() != TokenType::Ident && type() != TokenType::Function) return std::nullopt;
                    owner.pseudoElement = pseudoElement(lower(tok().value));
                    if (type() == TokenType::Function) skipBlock();
                    else ++mPos;
                    owner.specificity[2]++;
                } else if (!pseudoClass(c, owner)) {
                    return std::nullopt;
                }
            } else {
                break;
            }
            any = true;
        }
        if (!any) return std::nullopt;
        return c;
    }

    static PseudoElement pseudoElement(const std::string& name) {
        if (name == "before") return PseudoElement::Before;
        if (name == "after") return PseudoElement::After;
        if (name == "placeholder") return PseudoElement::Placeholder;
        if (name == "selection") return PseudoElement::Selection;
        if (name.starts_with("-webkit-scrollbar")) return PseudoElement::Scrollbar;
        return PseudoElement::Other;
    }

    // Skips a function's arguments through its matching ')'.
    void skipBlock() {
        ++mPos;
        int depth = 1;
        while (!atEnd() && depth > 0) {
            const TokenType ty = type();
            if (ty == TokenType::Function || ty == TokenType::LeftParen) depth++;
            else if (ty == TokenType::RightParen) depth--;
            ++mPos;
        }
    }

    bool pseudoClass(CompoundSelector& c, ComplexSelector& owner) {
        SimpleSelector s;
        s.kind = SimpleSelector::Kind::PseudoClass;
        if (type() == TokenType::Ident) {
            s.value = lower(tok().value);
            ++mPos;
            // Legacy single-colon pseudo-elements.
            if (s.value == "before" || s.value == "after") {
                owner.pseudoElement = pseudoElement(s.value);
                owner.specificity[2]++;
                return true;
            }
            owner.specificity[1]++;
            c.parts.push_back(std::move(s));
            return true;
        }
        if (type() != TokenType::Function) return false;
        s.value = lower(tok().value);
        const size_t argsBegin = mPos + 1;
        skipBlock();
        const size_t argsEnd = mPos - 1; // the ')'
        if (s.value == "not" || s.value == "is" || s.value == "where" || s.value == "matches") {
            std::optional<SelectorList> inner = Parser(mTokens, argsBegin, argsEnd).list();
            if (!inner) return false;
            if (s.value != "where") {
                std::array<uint16_t, 3> best{};
                for (const ComplexSelector& x : *inner) best = std::max(best, x.specificity);
                for (int i = 0; i < 3; ++i)
                    owner.specificity[i] = static_cast<uint16_t>(owner.specificity[i] + best[i]);
            }
            s.args = std::move(*inner);
        } else if (s.value.starts_with("nth-")) {
            if (!nth(argsBegin, argsEnd, s.a, s.b)) return false;
            owner.specificity[1]++;
        } else {
            s.operand = serialize(mTokens, argsBegin, argsEnd); // :dir(rtl), :lang(en), ...
            owner.specificity[1]++;
        }
        c.parts.push_back(std::move(s));
        return true;
    }

    // an+b from the tokens between the parentheses.
    bool nth(size_t begin, size_t end, int& a, int& b) const {
        std::string text;
        for (size_t i = begin; i < end; ++i)
            if (mTokens[i].type != TokenType::Whitespace) text += serialize(mTokens[i]);
        text = lower(text);
        if (text == "odd") {
            a = 2;
            b = 1;
            return true;
        }
        if (text == "even") {
            a = 2;
            b = 0;
            return true;
        }
        const size_t n = text.find('n');
        try {
            if (n == std::string::npos) {
                a = 0;
                b = std::stoi(text);
                return true;
            }
            const std::string as = text.substr(0, n);
            a = as.empty() || as == "+" ? 1 : as == "-" ? -1 : std::stoi(as);
            const std::string bs = text.substr(n + 1);
            b = bs.empty() ? 0 : std::stoi(bs);
            return true;
        } catch (...) {
            return false;
        }
    }

    std::optional<SimpleSelector> attribute() {
        SimpleSelector s;
        s.kind = SimpleSelector::Kind::Attribute;
        skipSpace();
        if (type() != TokenType::Ident) return std::nullopt;
        s.value = lower(tok().value);
        ++mPos;
        skipSpace();
        if (type() == TokenType::RightSquare) {
            ++mPos;
            return s;
        }
        if (type() != TokenType::Delim) return std::nullopt;
        const char c = tok().value[0];
        ++mPos;
        if (c == '=') s.op = SimpleSelector::AttrOp::Equals;
        else {
            if (!isDelim('=')) return std::nullopt;
            ++mPos;
            if (c == '~') s.op = SimpleSelector::AttrOp::Includes;
            else if (c == '|') s.op = SimpleSelector::AttrOp::DashMatch;
            else if (c == '^') s.op = SimpleSelector::AttrOp::Prefix;
            else if (c == '$') s.op = SimpleSelector::AttrOp::Suffix;
            else if (c == '*') s.op = SimpleSelector::AttrOp::Substring;
            else return std::nullopt;
        }
        skipSpace();
        if (type() != TokenType::Ident && type() != TokenType::String) return std::nullopt;
        s.operand = tok().value;
        ++mPos;
        skipSpace();
        if (type() == TokenType::Ident && lower(tok().value) == "i") {
            s.caseInsensitive = true;
            ++mPos;
            skipSpace();
        } else if (type() == TokenType::Ident && lower(tok().value) == "s") {
            ++mPos;
            skipSpace();
        }
        if (type() != TokenType::RightSquare) return std::nullopt;
        ++mPos;
        return s;
    }

    const std::vector<Token>& mTokens;
    size_t mPos;
    size_t mEnd;
};

bool hasClass(std::string_view list, std::string_view cls) {
    size_t i = 0;
    while (i < list.size()) {
        while (i < list.size() && std::isspace(static_cast<unsigned char>(list[i]))) ++i;
        size_t j = i;
        while (j < list.size() && !std::isspace(static_cast<unsigned char>(list[j]))) ++j;
        if (j > i && list.substr(i, j - i) == cls) return true;
        i = j;
    }
    return false;
}

NodeId elementParent(const Document& doc, NodeId e) {
    const NodeId p = doc.node(e).parent;
    return p && doc.node(p).type == NodeType::Element ? p : kNoNode;
}

// Element siblings before / after `e` (index among element children, and the count).
void elementIndex(const Document& doc, NodeId e, int& index, int& count, int& typeIndex, int& typeCount) {
    index = count = typeIndex = typeCount = 0;
    const NodeId p = doc.node(e).parent;
    if (!p) return;
    const std::string& tag = doc.node(e).tag;
    bool seen = false;
    for (const NodeId c : doc.node(p).children) {
        const Node& n = doc.node(c);
        if (n.type != NodeType::Element) continue;
        ++count;
        if (n.tag == tag) ++typeCount;
        if (c == e) {
            seen = true;
            index = count;
            typeIndex = typeCount;
        }
    }
    (void)seen;
}

bool nthMatches(int a, int b, int index) {
    if (index <= 0) return false;
    if (a == 0) return index == b;
    const int diff = index - b;
    return diff % a == 0 && diff / a >= 0;
}

NodeId previousElement(const Document& doc, NodeId e) {
    const NodeId p = doc.node(e).parent;
    if (!p) return kNoNode;
    NodeId prev = kNoNode;
    for (const NodeId c : doc.node(p).children) {
        if (c == e) return prev;
        if (doc.node(c).type == NodeType::Element) prev = c;
    }
    return kNoNode;
}

bool matchSimple(const Document& doc, NodeId e, const SimpleSelector& s, const MatchContext& ctx);

bool matchCompound(const Document& doc, NodeId e, const CompoundSelector& c, const MatchContext& ctx) {
    for (const SimpleSelector& s : c.parts)
        if (!matchSimple(doc, e, s, ctx)) return false;
    return true;
}

bool matchAttribute(const Document& doc, NodeId e, const SimpleSelector& s) {
    const auto v = doc.attribute(e, s.value);
    if (!v) return false;
    std::string value(*v), operand = s.operand;
    if (s.caseInsensitive) {
        value = lower(value);
        operand = lower(operand);
    }
    switch (s.op) {
    case SimpleSelector::AttrOp::Exists: return true;
    case SimpleSelector::AttrOp::Equals: return value == operand;
    case SimpleSelector::AttrOp::Includes: return !operand.empty() && hasClass(value, operand);
    case SimpleSelector::AttrOp::DashMatch: return value == operand || value.starts_with(operand + "-");
    case SimpleSelector::AttrOp::Prefix: return !operand.empty() && value.starts_with(operand);
    case SimpleSelector::AttrOp::Suffix: return !operand.empty() && value.ends_with(operand);
    case SimpleSelector::AttrOp::Substring: return !operand.empty() && value.find(operand) != std::string::npos;
    }
    return false;
}

// The direction an element inherits from the nearest dir attribute.
std::string_view direction(const Document& doc, NodeId e) {
    for (NodeId n = e; n && doc.node(n).type == NodeType::Element; n = doc.node(n).parent)
        if (const auto d = doc.attribute(n, "dir")) return *d;
    return "ltr";
}

bool matchSimple(const Document& doc, NodeId e, const SimpleSelector& s, const MatchContext& ctx) {
    const Node& n = doc.node(e);
    switch (s.kind) {
    case SimpleSelector::Kind::Universal: return true;
    case SimpleSelector::Kind::Type: return n.tag == s.value;
    case SimpleSelector::Kind::Id: {
        const auto v = doc.attribute(e, "id");
        return v && *v == s.value;
    }
    case SimpleSelector::Kind::Class: {
        const auto v = doc.attribute(e, "class");
        return v && hasClass(*v, s.value);
    }
    case SimpleSelector::Kind::Attribute: return matchAttribute(doc, e, s);
    case SimpleSelector::Kind::PseudoClass: break;
    }
    const std::string& p = s.value;
    const uint8_t state = ctx.state ? ctx.state(e) : 0;
    if (p == "hover") return state & StateHover;
    if (p == "active") return state & StateActive;
    if (p == "focus") return state & StateFocus;
    if (p == "focus-visible") return state & StateFocusVisible;
    if (p == "focus-within") return state & (StateFocus | StateFocusWithin);
    if (p == "checked") return state & StateChecked;
    if (p == "disabled") return (state & StateDisabled) || doc.attribute(e, "disabled");
    if (p == "enabled") return !doc.attribute(e, "disabled");
    if (p == "root") return e == doc.html();
    if (p == "empty") {
        for (const NodeId c : n.children) {
            const Node& k = doc.node(c);
            if (k.type == NodeType::Element || (k.type == NodeType::Text && !k.text.empty())) return false;
        }
        return true;
    }
    if (p == "not")
        return !std::any_of(s.args.begin(), s.args.end(),
                            [&](const ComplexSelector& x) { return matches(doc, e, x, ctx); });
    if (p == "is" || p == "where" || p == "matches")
        return std::any_of(s.args.begin(), s.args.end(),
                           [&](const ComplexSelector& x) { return matches(doc, e, x, ctx); });
    if (p == "dir") return direction(doc, e) == s.operand;
    int index, count, typeIndex, typeCount;
    elementIndex(doc, e, index, count, typeIndex, typeCount);
    if (p == "first-child") return index == 1;
    if (p == "last-child") return index == count;
    if (p == "only-child") return count == 1;
    if (p == "first-of-type") return typeIndex == 1;
    if (p == "last-of-type") return typeIndex == typeCount;
    if (p == "only-of-type") return typeCount == 1;
    if (p == "nth-child") return nthMatches(s.a, s.b, index);
    if (p == "nth-last-child") return nthMatches(s.a, s.b, count - index + 1);
    if (p == "nth-of-type") return nthMatches(s.a, s.b, typeIndex);
    if (p == "nth-last-of-type") return nthMatches(s.a, s.b, typeCount - typeIndex + 1);
    return false; // unknown pseudo-classes never match
}

// Matches compounds[0..i] ending at element e, right to left.
bool matchFrom(const Document& doc, NodeId e, const ComplexSelector& sel, size_t i, const MatchContext& ctx) {
    if (!matchCompound(doc, e, sel.compounds[i], ctx)) return false;
    if (i == 0) return true;
    switch (sel.combinators[i - 1]) {
    case Combinator::Child: {
        const NodeId p = elementParent(doc, e);
        return p && matchFrom(doc, p, sel, i - 1, ctx);
    }
    case Combinator::Descendant:
        for (NodeId p = elementParent(doc, e); p; p = elementParent(doc, p))
            if (matchFrom(doc, p, sel, i - 1, ctx)) return true;
        return false;
    case Combinator::NextSibling: {
        const NodeId prev = previousElement(doc, e);
        return prev && matchFrom(doc, prev, sel, i - 1, ctx);
    }
    case Combinator::SubsequentSibling:
        for (NodeId prev = previousElement(doc, e); prev; prev = previousElement(doc, prev))
            if (matchFrom(doc, prev, sel, i - 1, ctx)) return true;
        return false;
    }
    return false;
}

void collect(const Document& doc, NodeId root, const SelectorList& list, bool firstOnly, const MatchContext& ctx,
             std::vector<NodeId>& out) {
    for (const NodeId c : doc.node(root).children) {
        if (firstOnly && !out.empty()) return;
        if (doc.node(c).type == NodeType::Element) {
            if (matchesAny(doc, c, list, ctx)) out.push_back(c);
            collect(doc, c, list, firstOnly, ctx, out);
        }
    }
}

} // namespace

std::optional<SelectorList> parseSelectorList(const std::vector<Token>& tokens, size_t begin, size_t end) {
    std::optional<SelectorList> list = Parser(tokens, begin, end).list();
    if (!list) return std::nullopt;
    return list;
}

std::optional<SelectorList> parseSelectorList(std::string_view text) {
    const std::vector<Token> tokens = tokenize(text);
    return parseSelectorList(tokens, 0, tokens.size());
}

bool matches(const Document& doc, NodeId element, const ComplexSelector& sel, const MatchContext& ctx) {
    if (!doc.valid(element) || doc.node(element).type != NodeType::Element || sel.compounds.empty()) return false;
    return matchFrom(doc, element, sel, sel.compounds.size() - 1, ctx);
}

bool matchesAny(const Document& doc, NodeId element, const SelectorList& list, const MatchContext& ctx) {
    for (const ComplexSelector& s : list)
        if (s.pseudoElement == PseudoElement::None && matches(doc, element, s, ctx)) return true;
    return false;
}

std::vector<NodeId> querySelectorAll(const Document& doc, NodeId root, const SelectorList& list, bool firstOnly,
                                     const MatchContext& ctx) {
    std::vector<NodeId> out;
    if (doc.valid(root)) collect(doc, root, list, firstOnly, ctx, out);
    return out;
}

} // namespace galleria::css
