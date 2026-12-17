// CSS tokens (CSS Syntax Level 3, §4). Comments are dropped; escapes are resolved into the token
// values; numbers keep their unit. The selector and stylesheet parsers work on this stream.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace galleria::css {

enum class TokenType : uint8_t {
    Ident,
    Function,   // value = name, the '(' consumed
    AtKeyword,  // value = name without '@'
    Hash,       // value = name without '#'; isIdHash when it would be a valid identifier
    String,
    BadString,
    Url,        // url(unquoted) — value = the url
    BadUrl,
    Delim,      // value = the code point
    Number,
    Percentage,
    Dimension,  // number + unit
    Whitespace,
    Cdo,
    Cdc,
    Colon,
    Semicolon,
    Comma,
    LeftSquare,
    RightSquare,
    LeftParen,
    RightParen,
    LeftCurly,
    RightCurly,
    Eof,
};

struct Token {
    TokenType type = TokenType::Eof;
    std::string value; // ident/function/at-keyword/hash/string/url name; delim char; dimension unit
    double number = 0;
    bool isInteger = false;
    bool isIdHash = false;
    std::string unit; // Dimension only
};

std::vector<Token> tokenize(std::string_view css);

// The token as CSS text again (for keeping declaration values and preludes as strings).
std::string serialize(const Token& t);
std::string serialize(const std::vector<Token>& tokens, size_t begin, size_t end);

} // namespace galleria::css
