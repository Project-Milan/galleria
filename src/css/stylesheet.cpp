// A CSS Syntax §5 style parser: rule lists, at-rules (@media, @keyframes, @font-face; others skipped),
// qualified rules whose prelude must be a valid selector list, and declaration lists.
#include "galleria/css/stylesheet.hpp"

#include <cctype>

namespace galleria::css {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(std::string s) {
    while (!s.empty() && s.back() == ' ') s.pop_back();
    size_t i = 0;
    while (i < s.size() && s[i] == ' ') ++i;
    return s.substr(i);
}

class Parser {
public:
    explicit Parser(std::vector<Token> t) : mTokens(std::move(t)) {}

    StyleSheet sheet() {
        StyleSheet out;
        ruleList(0, mTokens.size(), "", out, true);
        return out;
    }

    std::vector<Declaration> declarations(size_t begin, size_t end) {
        std::vector<Declaration> out;
        size_t i = begin;
        while (i < end) {
            const TokenType ty = mTokens[i].type;
            if (ty == TokenType::Whitespace || ty == TokenType::Semicolon) {
                ++i;
                continue;
            }
            // Up to the next top-level ';'.
            size_t j = i;
            while (j < end && mTokens[j].type != TokenType::Semicolon) j = skipComponent(j, end);
            if (ty == TokenType::Ident) {
                if (std::optional<Declaration> d = declaration(i, j)) out.push_back(std::move(*d));
            }
            i = j;
        }
        return out;
    }

private:
    // Past one component value: a whole block or function when `i` opens one.
    size_t skipComponent(size_t i, size_t end) const {
        const TokenType ty = mTokens[i].type;
        TokenType close;
        if (ty == TokenType::LeftCurly) close = TokenType::RightCurly;
        else if (ty == TokenType::LeftSquare) close = TokenType::RightSquare;
        else if (ty == TokenType::LeftParen || ty == TokenType::Function) close = TokenType::RightParen;
        else return i + 1;
        ++i;
        while (i < end && mTokens[i].type != close) i = skipComponent(i, end);
        return i < end ? i + 1 : end;
    }

    void ruleList(size_t begin, size_t end, const std::string& media, StyleSheet& out, bool topLevel) {
        size_t i = begin;
        while (i < end) {
            const TokenType ty = mTokens[i].type;
            if (ty == TokenType::Whitespace || (topLevel && (ty == TokenType::Cdo || ty == TokenType::Cdc))) {
                ++i;
                continue;
            }
            if (ty == TokenType::AtKeyword) {
                i = atRule(i, end, media, out);
                continue;
            }
            i = qualifiedRule(i, end, media, out);
        }
    }

    // Finds the rule's block: returns the index of '{' (or end / a ';' for statement at-rules).
    size_t findBlock(size_t i, size_t end, bool stopAtSemicolon) const {
        while (i < end && mTokens[i].type != TokenType::LeftCurly) {
            if (stopAtSemicolon && mTokens[i].type == TokenType::Semicolon) return i;
            i = skipComponent(i, end);
        }
        return i;
    }
    size_t blockEnd(size_t open, size_t end) const { return skipComponent(open, end); } // past the '}'

    size_t qualifiedRule(size_t i, size_t end, const std::string& media, StyleSheet& out) {
        const size_t open = findBlock(i, end, false);
        if (open >= end) return end;
        const size_t close = blockEnd(open, end);
        std::optional<SelectorList> selectors = parseSelectorList(mTokens, i, open);
        if (selectors) {
            StyleRule rule;
            rule.selectors = std::move(*selectors);
            rule.declarations = declarations(open + 1, close - 1);
            rule.media = media;
            if (!rule.declarations.empty()) out.rules.push_back(std::move(rule));
        }
        return close;
    }

    size_t atRule(size_t i, size_t end, const std::string& media, StyleSheet& out) {
        const std::string name = lower(mTokens[i].value);
        const size_t open = findBlock(i + 1, end, true);
        if (open >= end) return end;
        if (mTokens[open].type == TokenType::Semicolon) return open + 1; // @import, @charset, …
        const size_t close = blockEnd(open, end);
        const std::string prelude = trim(serialize(mTokens, i + 1, open));
        if (name == "media") {
            const std::string inner = media.empty() ? prelude : media + " and " + prelude;
            ruleList(open + 1, close - 1, inner, out, false);
        } else if (name == "keyframes" || name == "-webkit-keyframes") {
            KeyframesRule k;
            k.name = prelude;
            if (k.name.size() >= 2 && (k.name.front() == '"' || k.name.front() == '\''))
                k.name = k.name.substr(1, k.name.size() - 2);
            keyframes(open + 1, close - 1, k);
            out.keyframes.push_back(std::move(k));
        } else if (name == "font-face") {
            FontFaceRule f;
            f.declarations = declarations(open + 1, close - 1);
            out.fontFaces.push_back(std::move(f));
        } else if (name == "supports") {
            ruleList(open + 1, close - 1, media, out, false); // assume supported
        }
        return close;
    }

    void keyframes(size_t begin, size_t end, KeyframesRule& k) {
        size_t i = begin;
        while (i < end) {
            if (mTokens[i].type == TokenType::Whitespace) {
                ++i;
                continue;
            }
            const size_t open = findBlock(i, end, false);
            if (open >= end) return;
            const size_t close = blockEnd(open, end);
            Keyframe f;
            for (size_t j = i; j < open; ++j) {
                const Token& t = mTokens[j];
                if (t.type == TokenType::Percentage) f.offsets.push_back(static_cast<float>(t.number / 100.0));
                else if (t.type == TokenType::Ident && lower(t.value) == "from") f.offsets.push_back(0.0f);
                else if (t.type == TokenType::Ident && lower(t.value) == "to") f.offsets.push_back(1.0f);
            }
            f.declarations = declarations(open + 1, close - 1);
            if (!f.offsets.empty()) k.frames.push_back(std::move(f));
            i = close;
        }
    }

    std::optional<Declaration> declaration(size_t begin, size_t end) {
        Declaration d;
        d.property = mTokens[begin].value;
        if (!d.property.starts_with("--")) d.property = lower(d.property);
        size_t i = begin + 1;
        while (i < end && mTokens[i].type == TokenType::Whitespace) ++i;
        if (i >= end || mTokens[i].type != TokenType::Colon) return std::nullopt;
        ++i;
        // Trailing whitespace and "!important".
        size_t last = end;
        while (last > i && mTokens[last - 1].type == TokenType::Whitespace) --last;
        if (last > i && mTokens[last - 1].type == TokenType::Ident && lower(mTokens[last - 1].value) == "important") {
            size_t bang = last - 1;
            while (bang > i && mTokens[bang - 1].type == TokenType::Whitespace) --bang;
            if (bang > i && mTokens[bang - 1].type == TokenType::Delim && mTokens[bang - 1].value == "!") {
                d.important = true;
                last = bang - 1;
            }
        }
        d.value = trim(serialize(mTokens, i, last));
        return d;
    }

    std::vector<Token> mTokens;
};

class DefaultCssParser final : public CssParser {
public:
    StyleSheet parse(std::string_view css) const override { return Parser(tokenize(css)).sheet(); }
    std::vector<Declaration> parseDeclarations(std::string_view block) const override {
        std::vector<Token> t = tokenize(block);
        const size_t n = t.size();
        return Parser(std::move(t)).declarations(0, n);
    }
};

} // namespace

std::unique_ptr<CssParser> createCssParser() { return std::make_unique<DefaultCssParser>(); }

} // namespace galleria::css
