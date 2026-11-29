#include "compiler/lexer/location.hpp"
#include "compiler/compiler.hpp"
#include "string/utf8.hpp"
#include "compiler/lexer/lexer.hpp"
#include <iostream>
#include <sstream>

using namespace islang;

bool identifiers() {
    std::string source = "\xef\xbb\xbf"
                         "值2::ΔяⅣ";
    auto        stream = lex(source);
    if (!stream || (*stream).size() != 4)
        return false;
    auto extended = lex("あ𐐀é é _१");
    if (!extended || (*extended).size() != 4)
        return false;
    for (std::size_t i = 0; i < 3; ++i) {
        if ((*extended)[i].kind != TokenKind::word)
            return false;
    }
    auto invalid_start = lex("́a");
    if (invalid_start || invalid_start.error().code != DiagId::invalid_character)
        return false;
    const auto& tokens = *stream;
    return tokens[0].kind == TokenKind::word && tokens[0].span.begin == 3 &&
           tokens[0].span.end == 7 && tokens[1].text == "::" && tokens[2].text == "ΔяⅣ" &&
           tokens[3].span.begin == source.size();
}

bool invalid_sequences() {
    for (auto bytes : {"\x80", "\xc0\xaf", "\xe0\x80\xaf", "\xed\xa0\x80", "\xf4\x90\x80\x80",
                       "\xf5\x80\x80\x80", "\xff", "\xc2", "\xe2\x82", "\xf0\x9f\x92", "\xe2(\xa1"})
    {
        for (auto prefix : {"", "//", "/*", "use 名"}) {
            auto start  = std::string(prefix);
            auto tokens = lex(start + bytes);
            if (tokens || tokens.error().code != DiagId::invalid_utf8 ||
                tokens.error().span.begin != start.size())
                return false;
        }
    }
    auto emoji = lex("🐉");
    return !emoji && emoji.error().code == DiagId::invalid_character && emoji.error().span.end == 4;
}

bool positions() {
    for (auto newline : {"\n", "\r\n", "\r"}) {
        auto source = std::string("\xef\xbb\xbf//🐉") + newline + "use 值 = 未知;";
        auto result = compile(source);
        if (result)
            return false;
        std::ostringstream out;
        render_diag(result.error(), "test", source, out);
        if (out.str() != "test:2:9: unknown name '未知'\n")
            return false;
    }
    return locate("//🐉", 6).column == 4 && locate("\xef\xbb\xbf名", 3).column == 1;
}

bool block_comments() {
    for (auto newline : {"\n", "\r\n", "\r"}) {
        auto source = std::string("/*🐉") + newline + "*/use 值 = 未知;";
        auto result = compile(source);
        if (result)
            return false;
        std::ostringstream out;
        render_diag(result.error(), "test", source, out);
        if (out.str() != "test:2:11: unknown name '未知'\n")
            return false;
    }

    auto result = lex("  /* 未结束");
    return !result && result.error().code == DiagId::unterminated_comment &&
           result.error().span.begin == 2 && result.error().span.end == 4;
}

int main() {
    if (!identifiers() || !invalid_sequences() || !positions() || !block_comments()) {
        std::cerr << "UTF-8 token, diagnostic or position mismatch\n";
        return 1;
    }
    auto program = compile("use 类 = struct { use 域 = let:i32; }; use Α = let mut:i32 = 40; use "
                           "数2 = Α; 数2 = 数2 + 2; Α");
    if (!program)
        return 1;
    auto result = execute(*program);
    auto value  = std::get_if<std::int32_t>(&result);
    return value && *value == 42 ? 0 : 1;
}
