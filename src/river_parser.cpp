#include "river_parser.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace tiny_agent {

std::string RiverRef::full_name() const {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out += '.';
        out += parts[i];
    }
    return out;
}

std::string RiverRef::component_id() const {
    if (parts.size() <= 1) return full_name();
    std::string out;
    for (size_t i = 0; i + 1 < parts.size(); ++i) {
        if (i > 0) out += '.';
        out += parts[i];
    }
    return out;
}

std::string RiverRef::property() const {
    return parts.empty() ? std::string{} : parts.back();
}

std::optional<std::string> RiverValue::as_string() const {
    if (auto* p = std::get_if<std::string>(&data)) return *p;
    return std::nullopt;
}

std::optional<int64_t> RiverValue::as_int() const {
    if (auto* p = std::get_if<int64_t>(&data)) return *p;
    if (auto* p = std::get_if<double>(&data)) return static_cast<int64_t>(*p);
    return std::nullopt;
}

std::optional<double> RiverValue::as_double() const {
    if (auto* p = std::get_if<double>(&data)) return *p;
    if (auto* p = std::get_if<int64_t>(&data)) return static_cast<double>(*p);
    return std::nullopt;
}

std::optional<bool> RiverValue::as_bool() const {
    if (auto* p = std::get_if<bool>(&data)) return *p;
    return std::nullopt;
}

const RiverValue* RiverBlock::get_attr(const std::string& key) const {
    auto it = attributes.find(key);
    return it == attributes.end() ? nullptr : &it->second;
}

std::string RiverBlock::get_string(const std::string& key, const std::string& def) const {
    if (auto* v = get_attr(key)) {
        if (auto s = v->as_string()) return *s;
    }
    return def;
}

int64_t RiverBlock::get_int(const std::string& key, int64_t def) const {
    if (auto* v = get_attr(key)) {
        if (auto n = v->as_int()) return *n;
    }
    return def;
}

bool RiverBlock::get_bool(const std::string& key, bool def) const {
    if (auto* v = get_attr(key)) {
        if (auto b = v->as_bool()) return *b;
    }
    return def;
}

int64_t RiverBlock::get_duration_ms(const std::string& key, int64_t def_ms) const {
    if (auto* v = get_attr(key)) {
        if (auto s = v->as_string()) {
            return RiverParser::parse_duration_ms(*s, def_ms);
        }
        if (auto n = v->as_int()) {
            return *n * 1000;
        }
    }
    return def_ms;
}

std::vector<const RiverBlock*> RiverBlock::find_children(const std::string& child_type) const {
    std::vector<const RiverBlock*> res;
    for (const auto& ch : children) {
        if (ch.type == child_type) res.push_back(&ch);
    }
    return res;
}

int64_t RiverParser::parse_duration_ms(std::string_view s, int64_t def_ms) {
    if (s.empty()) return def_ms;
    size_t i = 0;
    while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '.')) {
        ++i;
    }
    if (i == 0) return def_ms;
    double val = 0.0;
    try {
        val = std::stod(std::string(s.substr(0, i)));
    } catch (...) {
        return def_ms;
    }
    std::string_view unit = s.substr(i);
    if (unit.empty() || unit == "s") return static_cast<int64_t>(val * 1000.0);
    if (unit == "ms") return static_cast<int64_t>(val);
    if (unit == "m") return static_cast<int64_t>(val * 60'000.0);
    if (unit == "h") return static_cast<int64_t>(val * 3'600'000.0);
    return def_ms;
}

namespace {

enum class TokKind {
    Ident,
    String,
    Int,
    Float,
    LBrace,
    RBrace,
    LBracket,
    RBracket,
    LParen,
    RParen,
    Eq,
    Dot,
    Comma,
    Eof
};

struct Token {
    TokKind kind;
    std::string text;
    size_t line;
    size_t col;
};

class Lexer {
public:
    explicit Lexer(std::string_view src) : src_(src) {}

    std::vector<Token> tokenize() {
        std::vector<Token> tokens;
        while (pos_ < src_.size()) {
            skip_ws_and_comments();
            if (pos_ >= src_.size()) break;

            size_t tok_line = line_;
            size_t tok_col = col_;
            char c = src_[pos_];

            switch (c) {
                case '{': tokens.push_back({TokKind::LBrace, "{", tok_line, tok_col}); advance(); break;
                case '}': tokens.push_back({TokKind::RBrace, "}", tok_line, tok_col}); advance(); break;
                case '[': tokens.push_back({TokKind::LBracket, "[", tok_line, tok_col}); advance(); break;
                case ']': tokens.push_back({TokKind::RBracket, "]", tok_line, tok_col}); advance(); break;
                case '(': tokens.push_back({TokKind::LParen, "(", tok_line, tok_col}); advance(); break;
                case ')': tokens.push_back({TokKind::RParen, ")", tok_line, tok_col}); advance(); break;
                case '=': tokens.push_back({TokKind::Eq, "=", tok_line, tok_col}); advance(); break;
                case '.': tokens.push_back({TokKind::Dot, ".", tok_line, tok_col}); advance(); break;
                case ',': tokens.push_back({TokKind::Comma, ",", tok_line, tok_col}); advance(); break;
                case '"': tokens.push_back(read_string(tok_line, tok_col)); break;
                default:
                    if (std::isdigit(static_cast<unsigned char>(c)) ||
                        (c == '-' && pos_ + 1 < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_ + 1])))) {
                        tokens.push_back(read_number(tok_line, tok_col));
                    } else if (is_ident_start(c)) {
                        tokens.push_back(read_ident(tok_line, tok_col));
                    } else {
                        throw RiverParseError(std::string("Unexpected character '") + c + "'", tok_line, tok_col);
                    }
                    break;
            }
        }
        tokens.push_back({TokKind::Eof, "", line_, col_});
        return tokens;
    }

private:
    std::string_view src_;
    size_t pos_ = 0;
    size_t line_ = 1;
    size_t col_ = 1;

    static bool is_ident_start(char c) {
        return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
    }

    static bool is_ident_char(char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-';
    }

    char peek(size_t offset = 0) const {
        return (pos_ + offset < src_.size()) ? src_[pos_ + offset] : '\0';
    }

    void advance() {
        if (pos_ < src_.size()) {
            if (src_[pos_] == '\n') {
                ++line_;
                col_ = 1;
            } else {
                ++col_;
            }
            ++pos_;
        }
    }

    void skip_ws_and_comments() {
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (std::isspace(static_cast<unsigned char>(c))) {
                advance();
            } else if (c == '#') {
                while (pos_ < src_.size() && src_[pos_] != '\n') advance();
            } else if (c == '/' && peek(1) == '/') {
                while (pos_ < src_.size() && src_[pos_] != '\n') advance();
            } else if (c == '/' && peek(1) == '*') {
                size_t start_line = line_;
                size_t start_col = col_;
                advance();
                advance();
                bool closed = false;
                while (pos_ < src_.size()) {
                    if (src_[pos_] == '*' && peek(1) == '/') {
                        advance();
                        advance();
                        closed = true;
                        break;
                    }
                    advance();
                }
                if (!closed) {
                    throw RiverParseError("Unterminated block comment", start_line, start_col);
                }
            } else {
                break;
            }
        }
    }

    Token read_string(size_t tok_line, size_t tok_col) {
        advance(); // opening '"'
        std::string out;
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == '"') {
                advance();
                return {TokKind::String, std::move(out), tok_line, tok_col};
            }
            if (c == '\\') {
                advance();
                if (pos_ >= src_.size()) {
                    throw RiverParseError("Unterminated escape sequence", line_, col_);
                }
                char esc = src_[pos_];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    default: out.push_back(esc); break;
                }
                advance();
            } else {
                out.push_back(c);
                advance();
            }
        }
        throw RiverParseError("Unterminated string literal", tok_line, tok_col);
    }

    Token read_number(size_t tok_line, size_t tok_col) {
        std::string num;
        bool is_float = false;
        if (src_[pos_] == '-') {
            num.push_back('-');
            advance();
        }
        while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
            num.push_back(src_[pos_]);
            advance();
        }
        if (pos_ < src_.size() && src_[pos_] == '.' && std::isdigit(static_cast<unsigned char>(peek(1)))) {
            is_float = true;
            num.push_back('.');
            advance();
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                num.push_back(src_[pos_]);
                advance();
            }
        }
        return {is_float ? TokKind::Float : TokKind::Int, std::move(num), tok_line, tok_col};
    }

    Token read_ident(size_t tok_line, size_t tok_col) {
        std::string id;
        while (pos_ < src_.size() && is_ident_char(src_[pos_])) {
            id.push_back(src_[pos_]);
            advance();
        }
        return {TokKind::Ident, std::move(id), tok_line, tok_col};
    }
};

class Parser {
public:
    explicit Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {}

    RiverDocument parse_document() {
        RiverDocument doc;
        while (!check(TokKind::Eof)) {
            doc.blocks.push_back(parse_block());
        }
        return doc;
    }

private:
    std::vector<Token> tokens_;
    size_t idx_ = 0;

    const Token& cur() const { return tokens_[idx_]; }
    const Token& peek_tok(size_t offset = 1) const {
        return (idx_ + offset < tokens_.size()) ? tokens_[idx_ + offset] : tokens_.back();
    }

    bool check(TokKind k) const { return cur().kind == k; }

    const Token& expect(TokKind k, const std::string& msg) {
        if (cur().kind != k) {
            throw RiverParseError(msg + ", got '" + cur().text + "'", cur().line, cur().col);
        }
        return tokens_[idx_++];
    }

    std::string parse_dotted_name() {
        std::string name = expect(TokKind::Ident, "Expected identifier").text;
        while (check(TokKind::Dot)) {
            idx_++;
            name += '.';
            name += expect(TokKind::Ident, "Expected identifier after '.'").text;
        }
        return name;
    }

    RiverBlock parse_block() {
        RiverBlock block;
        block.type = parse_dotted_name();

        if (check(TokKind::String)) {
            block.label = tokens_[idx_++].text;
        }

        expect(TokKind::LBrace, "Expected '{' to open block '" + block.type + "'");
        while (!check(TokKind::RBrace)) {
            if (check(TokKind::Eof)) {
                throw RiverParseError("Unexpected EOF inside block '" + block.type + "'", cur().line, cur().col);
            }
            // Lookahead to distinguish attribute (`ident = ...`) from nested block (`ident(.ident)* ("label")? { ... }`)
            if (check(TokKind::Ident) && peek_tok(1).kind == TokKind::Eq) {
                std::string key = tokens_[idx_++].text;
                idx_++; // '='
                block.attributes[key] = parse_value();
            } else {
                block.children.push_back(parse_block());
            }
        }
        expect(TokKind::RBrace, "Expected '}' to close block");
        return block;
    }

    RiverValue parse_value() {
        if (check(TokKind::String)) {
            return RiverValue{tokens_[idx_++].text};
        }
        if (check(TokKind::Int)) {
            int64_t v = std::stoll(tokens_[idx_++].text);
            return RiverValue{v};
        }
        if (check(TokKind::Float)) {
            double v = std::stod(tokens_[idx_++].text);
            return RiverValue{v};
        }
        if (check(TokKind::LBracket)) {
            return parse_array();
        }
        if (check(TokKind::LBrace)) {
            return parse_object();
        }
        if (check(TokKind::Ident)) {
            if (cur().text == "true" && peek_tok(1).kind != TokKind::Dot) {
                idx_++;
                return RiverValue{true};
            }
            if (cur().text == "false" && peek_tok(1).kind != TokKind::Dot) {
                idx_++;
                return RiverValue{false};
            }
            // Dotted reference or function call like sys.env("VAR")
            std::vector<std::string> parts;
            parts.push_back(tokens_[idx_++].text);
            while (check(TokKind::Dot)) {
                idx_++;
                parts.push_back(expect(TokKind::Ident, "Expected identifier after '.'").text);
            }
            if (check(TokKind::LParen)) {
                return parse_function_call(parts);
            }
            return RiverValue{RiverRef{std::move(parts)}};
        }
        throw RiverParseError("Expected value, got '" + cur().text + "'", cur().line, cur().col);
    }

    RiverValue parse_function_call(const std::vector<std::string>& parts) {
        size_t call_line = cur().line;
        size_t call_col = cur().col;
        expect(TokKind::LParen, "Expected '('");
        std::vector<RiverValue> args;
        while (!check(TokKind::RParen)) {
            args.push_back(parse_value());
            if (check(TokKind::Comma)) {
                idx_++;
            } else {
                break;
            }
        }
        expect(TokKind::RParen, "Expected ')'");

        std::string fn;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i > 0) fn += '.';
            fn += parts[i];
        }
        if (fn == "sys.env" || fn == "env") {
            if (args.empty() || !args[0].is_string()) {
                throw RiverParseError(fn + " expects a string argument", call_line, call_col);
            }
            const char* val = std::getenv(args[0].as_string()->c_str());
            if (val) return RiverValue{std::string(val)};
            if (args.size() >= 2 && args[1].is_string()) {
                return RiverValue{*args[1].as_string()};
            }
            return RiverValue{std::string{}};
        }
        throw RiverParseError("Unsupported function call '" + fn + "'", call_line, call_col);
    }

    RiverValue parse_array() {
        expect(TokKind::LBracket, "Expected '['");
        RiverArray arr;
        while (!check(TokKind::RBracket)) {
            if (check(TokKind::Eof)) {
                throw RiverParseError("Unterminated array", cur().line, cur().col);
            }
            arr.push_back(parse_value());
            if (check(TokKind::Comma)) {
                idx_++;
            } else {
                break;
            }
        }
        expect(TokKind::RBracket, "Expected ']'");
        return RiverValue{std::move(arr)};
    }

    RiverValue parse_object() {
        expect(TokKind::LBrace, "Expected '{'");
        RiverObject obj;
        while (!check(TokKind::RBrace)) {
            if (check(TokKind::Eof)) {
                throw RiverParseError("Unterminated object", cur().line, cur().col);
            }
            std::string key;
            if (check(TokKind::String) || check(TokKind::Ident)) {
                key = tokens_[idx_++].text;
            } else {
                throw RiverParseError("Expected object key", cur().line, cur().col);
            }
            expect(TokKind::Eq, "Expected '=' after object key");
            obj[key] = parse_value();
            if (check(TokKind::Comma)) {
                idx_++;
            }
        }
        expect(TokKind::RBrace, "Expected '}'");
        return RiverValue{std::move(obj)};
    }
};

void collect_refs(const RiverValue& v, std::vector<RiverRef>& out) {
    if (auto* ref = v.as_ref()) {
        out.push_back(*ref);
    } else if (auto* arr = v.as_array()) {
        for (const auto& item : *arr) collect_refs(item, out);
    } else if (auto* obj = v.as_object()) {
        for (const auto& [k, val] : *obj) collect_refs(val, out);
    }
}

void collect_block_refs(const RiverBlock& b, std::vector<RiverRef>& out) {
    for (const auto& [k, v] : b.attributes) {
        collect_refs(v, out);
    }
    for (const auto& ch : b.children) {
        collect_block_refs(ch, out);
    }
}

} // namespace

RiverDocument RiverParser::parse(std::string_view input) {
    Lexer lexer(input);
    auto tokens = lexer.tokenize();
    Parser parser(std::move(tokens));
    return parser.parse_document();
}

RiverDocument RiverMerger::merge(std::vector<std::pair<int, RiverDocument>> prioritized_docs) {
    std::stable_sort(prioritized_docs.begin(), prioritized_docs.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });

    RiverDocument merged;
    std::map<std::pair<std::string, std::string>, size_t> index_by_key;

    for (auto& [prio, doc] : prioritized_docs) {
        (void)prio;
        for (auto& block : doc.blocks) {
            auto key = std::make_pair(block.type, block.label);
            auto it = index_by_key.find(key);
            if (it != index_by_key.end()) {
                merged.blocks[it->second] = std::move(block);
            } else {
                index_by_key[key] = merged.blocks.size();
                merged.blocks.push_back(std::move(block));
            }
        }
    }
    return merged;
}

ResolvedGraph GraphResolver::resolve(const RiverDocument& doc) {
    ResolvedGraph graph;

    for (const auto& block : doc.blocks) {
        if (block.type.rfind("prometheus.", 0) == 0) {
            graph.has_metrics = true;
        } else if (block.type.rfind("loki.", 0) == 0 || block.type.rfind("local.", 0) == 0) {
            graph.has_logs = true;
        } else if (block.type.rfind("otelcol.", 0) == 0) {
            graph.has_traces = true;
        }
        graph.components[block.id()] = block;
    }

    for (const auto& block : doc.blocks) {
        std::vector<RiverRef> refs;
        collect_block_refs(block, refs);
        for (const auto& ref : refs) {
            std::string comp_id = ref.component_id();
            if (graph.components.find(comp_id) == graph.components.end()) {
                graph.errors.push_back(
                    "Component '" + block.id() + "' references unknown component '" + comp_id + "' (via '" + ref.full_name() + "')"
                );
            }
        }
    }

    return graph;
}

} // namespace tiny_agent
