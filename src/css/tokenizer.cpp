#include "galleria/css/tokenizer.hpp"

#include <charconv>
#include <cmath>
#include <cstdint>

namespace galleria::css {

namespace {

bool isNameStart(uint32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80; }
bool isDigit(uint32_t c) { return c >= '0' && c <= '9'; }
bool isName(uint32_t c) { return isNameStart(c) || isDigit(c) || c == '-'; }
bool isHex(uint32_t c) { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool isSpace(uint32_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) out += static_cast<char>(cp);
    else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

class Tokenizer {
public:
    explicit Tokenizer(std::string_view s) : mSource(s) {}

    std::vector<Token> run() {
        std::vector<Token> out;
        for (;;) {
            Token t = next();
            if (t.type == TokenType::Eof) break;
            out.push_back(std::move(t));
        }
        return out;
    }

private:
    // Bytes, not code points: everything significant in CSS syntax is ASCII, and non-ASCII bytes are
    // name characters, so UTF-8 sequences pass through names and strings unchanged.
    uint32_t peek(size_t k = 0) const {
        return mPos + k < mSource.size() ? static_cast<unsigned char>(mSource[mPos + k]) : 0;
    }
    bool atEnd(size_t k = 0) const { return mPos + k >= mSource.size(); }

    bool validEscape(size_t k = 0) const { return peek(k) == '\\' && !atEnd(k + 1) && peek(k + 1) != '\n'; }
    bool startsIdent(size_t k = 0) const {
        const uint32_t c = peek(k);
        if (c == '-') return isNameStart(peek(k + 1)) || peek(k + 1) == '-' || validEscape(k + 1);
        if (isNameStart(c)) return !atEnd(k);
        return validEscape(k);
    }
    bool startsNumber(size_t k = 0) const {
        const uint32_t c = peek(k);
        if (c == '+' || c == '-') return isDigit(peek(k + 1)) || (peek(k + 1) == '.' && isDigit(peek(k + 2)));
        if (c == '.') return isDigit(peek(k + 1));
        return isDigit(c);
    }

    void consumeEscape(std::string& out) {
        ++mPos; // the backslash
        if (atEnd()) {
            appendUtf8(out, 0xFFFD);
            return;
        }
        if (isHex(peek())) {
            uint32_t cp = 0;
            int n = 0;
            while (n < 6 && isHex(peek())) {
                const uint32_t c = peek();
                cp = cp * 16 + (isDigit(c) ? c - '0' : (c | 0x20) - 'a' + 10);
                ++mPos;
                ++n;
            }
            if (isSpace(peek())) ++mPos;
            if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
            appendUtf8(out, cp);
            return;
        }
        out += mSource[mPos++];
    }

    std::string consumeName() {
        std::string out;
        for (;;) {
            if (isName(peek()) && !atEnd()) out += mSource[mPos++];
            else if (validEscape()) consumeEscape(out);
            else return out;
        }
    }

    void consumeNumber(Token& t) {
        const size_t start = mPos;
        bool integer = true;
        if (peek() == '+' || peek() == '-') ++mPos;
        while (isDigit(peek())) ++mPos;
        if (peek() == '.' && isDigit(peek(1))) {
            integer = false;
            mPos += 2;
            while (isDigit(peek())) ++mPos;
        }
        if ((peek() == 'e' || peek() == 'E') &&
            (isDigit(peek(1)) || ((peek(1) == '+' || peek(1) == '-') && isDigit(peek(2))))) {
            integer = false;
            mPos += 2;
            while (isDigit(peek())) ++mPos;
        }
        std::string_view text = mSource.substr(start, mPos - start);
        if (!text.empty() && text[0] == '+') text.remove_prefix(1);
        double v = 0;
        std::from_chars(text.data(), text.data() + text.size(), v);
        t.number = v;
        t.isInteger = integer;
    }

    Token numeric() {
        Token t;
        consumeNumber(t);
        if (startsIdent()) {
            t.type = TokenType::Dimension;
            t.unit = consumeName();
            t.value = t.unit;
        } else if (peek() == '%') {
            ++mPos;
            t.type = TokenType::Percentage;
        } else {
            t.type = TokenType::Number;
        }
        return t;
    }

    Token string(uint32_t quote) {
        Token t;
        t.type = TokenType::String;
        ++mPos;
        for (;;) {
            if (atEnd()) return t;
            const uint32_t c = peek();
            if (c == quote) {
                ++mPos;
                return t;
            }
            if (c == '\n') {
                t.type = TokenType::BadString;
                return t;
            }
            if (c == '\\') {
                if (atEnd(1)) {
                    ++mPos;
                    continue;
                }
                if (peek(1) == '\n') {
                    mPos += 2;
                    continue;
                }
                consumeEscape(t.value);
                continue;
            }
            t.value += mSource[mPos++];
        }
    }

    void skipBadUrl() {
        while (!atEnd()) {
            if (peek() == ')') {
                ++mPos;
                return;
            }
            if (validEscape()) {
                std::string ignored;
                consumeEscape(ignored);
            } else {
                ++mPos;
            }
        }
    }

    Token url() {
        Token t;
        t.type = TokenType::Url;
        while (isSpace(peek())) ++mPos;
        for (;;) {
            if (atEnd()) return t;
            const uint32_t c = peek();
            if (c == ')') {
                ++mPos;
                return t;
            }
            if (isSpace(c)) {
                while (isSpace(peek())) ++mPos;
                if (peek() == ')' || atEnd()) {
                    if (!atEnd()) ++mPos;
                    return t;
                }
                skipBadUrl();
                t.type = TokenType::BadUrl;
                return t;
            }
            if (c == '"' || c == '\'' || c == '(') {
                skipBadUrl();
                t.type = TokenType::BadUrl;
                return t;
            }
            if (c == '\\') {
                if (validEscape()) consumeEscape(t.value);
                else {
                    skipBadUrl();
                    t.type = TokenType::BadUrl;
                    return t;
                }
                continue;
            }
            t.value += mSource[mPos++];
        }
    }

    Token identLike() {
        std::string name = consumeName();
        Token t;
        if (peek() == '(') {
            ++mPos;
            bool isUrl =
                name.size() == 3 && (name[0] | 0x20) == 'u' && (name[1] | 0x20) == 'r' && (name[2] | 0x20) == 'l';
            if (isUrl) {
                size_t k = 0;
                while (isSpace(peek(k))) ++k;
                if (peek(k) != '"' && peek(k) != '\'') return url();
            }
            t.type = TokenType::Function;
            t.value = std::move(name);
            return t;
        }
        t.type = TokenType::Ident;
        t.value = std::move(name);
        return t;
    }

    Token simple(TokenType type) {
        ++mPos;
        Token t;
        t.type = type;
        return t;
    }

    Token delim() {
        Token t;
        t.type = TokenType::Delim;
        t.value = std::string(1, mSource[mPos++]);
        return t;
    }

    Token next() {
        // Comments.
        while (peek() == '/' && peek(1) == '*') {
            const size_t end = mSource.find("*/", mPos + 2);
            mPos = end == std::string_view::npos ? mSource.size() : end + 2;
        }
        if (atEnd()) return Token{};
        const uint32_t c = peek();
        if (isSpace(c)) {
            while (isSpace(peek())) ++mPos;
            Token t;
            t.type = TokenType::Whitespace;
            return t;
        }
        switch (c) {
        case '"':
        case '\'': return string(c);
        case '#':
            if (isName(peek(1)) || validEscape(1)) {
                ++mPos;
                Token t;
                t.type = TokenType::Hash;
                t.isIdHash = startsIdent();
                t.value = consumeName();
                return t;
            }
            return delim();
        case '(': return simple(TokenType::LeftParen);
        case ')': return simple(TokenType::RightParen);
        case '[': return simple(TokenType::LeftSquare);
        case ']': return simple(TokenType::RightSquare);
        case '{': return simple(TokenType::LeftCurly);
        case '}': return simple(TokenType::RightCurly);
        case ',': return simple(TokenType::Comma);
        case ':': return simple(TokenType::Colon);
        case ';': return simple(TokenType::Semicolon);
        case '+':
        case '.':
            if (startsNumber()) return numeric();
            return delim();
        case '-':
            if (startsNumber()) return numeric();
            if (peek(1) == '-' && peek(2) == '>') {
                mPos += 3;
                Token t;
                t.type = TokenType::Cdc;
                return t;
            }
            if (startsIdent()) return identLike();
            return delim();
        case '<':
            if (peek(1) == '!' && peek(2) == '-' && peek(3) == '-') {
                mPos += 4;
                Token t;
                t.type = TokenType::Cdo;
                return t;
            }
            return delim();
        case '@':
            if (startsIdent(1)) {
                ++mPos;
                Token t;
                t.type = TokenType::AtKeyword;
                t.value = consumeName();
                return t;
            }
            return delim();
        case '\\':
            if (validEscape()) return identLike();
            return delim();
        default: break;
        }
        if (isDigit(c)) return numeric();
        if (isNameStart(c)) return identLike();
        return delim();
    }

    std::string_view mSource;
    size_t mPos = 0;
};

std::string number(double v) {
    if (std::floor(v) == v && std::fabs(v) < 1e15) return std::to_string(static_cast<long long>(v));
    char buf[64];
    const auto r = std::to_chars(buf, buf + sizeof(buf), v);
    return std::string(buf, r.ptr);
}

} // namespace

std::vector<Token> tokenize(std::string_view css) { return Tokenizer(css).run(); }

std::string serialize(const Token& t) {
    switch (t.type) {
    case TokenType::Ident: return t.value;
    case TokenType::Function: return t.value + "(";
    case TokenType::AtKeyword: return "@" + t.value;
    case TokenType::Hash: return "#" + t.value;
    case TokenType::String:
    case TokenType::BadString: {
        std::string out = "\"";
        for (const char c : t.value) {
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
        return out + "\"";
    }
    case TokenType::Url:
    case TokenType::BadUrl: return "url(" + t.value + ")";
    case TokenType::Delim: return t.value;
    case TokenType::Number: return number(t.number);
    case TokenType::Percentage: return number(t.number) + "%";
    case TokenType::Dimension: return number(t.number) + t.unit;
    case TokenType::Whitespace: return " ";
    case TokenType::Cdo: return "<!--";
    case TokenType::Cdc: return "-->";
    case TokenType::Colon: return ":";
    case TokenType::Semicolon: return ";";
    case TokenType::Comma: return ",";
    case TokenType::LeftSquare: return "[";
    case TokenType::RightSquare: return "]";
    case TokenType::LeftParen: return "(";
    case TokenType::RightParen: return ")";
    case TokenType::LeftCurly: return "{";
    case TokenType::RightCurly: return "}";
    case TokenType::Eof: return {};
    }
    return {};
}

std::string serialize(const std::vector<Token>& tokens, size_t begin, size_t end) {
    std::string out;
    for (size_t i = begin; i < end && i < tokens.size(); ++i) out += serialize(tokens[i]);
    return out;
}

} // namespace galleria::css
