#pragma once
// Byte-preserving zero-copy Clausewitz Lexer and AST for edg-mod-patcher.
// Untouched nodes preserve their exact original byte ranges (including comments,
// indentation, line endings, and CP1252 / transcoded byte sequences).

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace edg_patcher {

struct Span {
    std::size_t begin = 0;
    std::size_t end = 0;

    [[nodiscard]] bool empty() const noexcept { return begin >= end; }
    [[nodiscard]] std::size_t size() const noexcept { return end > begin ? (end - begin) : 0; }
    [[nodiscard]] std::string_view slice(std::string_view buf) const noexcept {
        if (begin >= buf.size() || end <= begin) return {};
        const std::size_t clamped_end = end > buf.size() ? buf.size() : end;
        return buf.substr(begin, clamped_end - begin);
    }
};

enum class TokenKind : std::uint8_t {
    Word,       // identifier, number, path, selector, unquoted value
    Quoted,     // "..." (span includes surrounding quotes)
    LBrace,     // {
    RBrace,     // }
    Op,         // = == != < <= > >= ?=
    EndOfFile,
};

struct Token {
    TokenKind kind = TokenKind::EndOfFile;
    Span span{};
    std::uint32_t line = 1;
};

struct LexOptions {
    // True when lexing patch files so selectors like option[name=EDG_BOH.10.a]
    // stay intact as a single Word token instead of splitting at '=' inside [...].
    bool allow_bracket_selectors = false;
};

class Lexer {
public:
    Lexer(std::string_view input, LexOptions opts = {}) noexcept
        : input_(input), opts_(opts) {
        // Skip UTF-8 BOM if present; Document records BOM separately.
        if (input_.size() >= 3 &&
            static_cast<unsigned char>(input_[0]) == 0xEF &&
            static_cast<unsigned char>(input_[1]) == 0xBB &&
            static_cast<unsigned char>(input_[2]) == 0xBF) {
            pos_ = 3;
        }
    }

    [[nodiscard]] Token next() noexcept {
        skip_ws_and_comments();
        if (pos_ >= input_.size()) {
            return Token{TokenKind::EndOfFile, Span{pos_, pos_}, line_};
        }

        const std::size_t start = pos_;
        const std::uint32_t start_line = line_;
        const char c = input_[pos_];

        if (c == '{') {
            ++pos_;
            return Token{TokenKind::LBrace, Span{start, pos_}, start_line};
        }
        if (c == '}') {
            ++pos_;
            return Token{TokenKind::RBrace, Span{start, pos_}, start_line};
        }
        if (c == '"') {
            ++pos_;
            while (pos_ < input_.size()) {
                const char ch = input_[pos_++];
                if (ch == '\n') {
                    ++line_;
                } else if (ch == '\\' && pos_ < input_.size()) {
                    if (input_[pos_] == '\n') ++line_;
                    ++pos_;
                } else if (ch == '"') {
                    break;
                }
            }
            return Token{TokenKind::Quoted, Span{start, pos_}, start_line};
        }

        // Two-character operators: ==, !=, <=, >=, ?=
        if (pos_ + 1 < input_.size() && input_[pos_ + 1] == '=' &&
            (c == '=' || c == '!' || c == '<' || c == '>' || c == '?')) {
            pos_ += 2;
            return Token{TokenKind::Op, Span{start, pos_}, start_line};
        }
        // Single-character operators: =, <, >
        if (c == '=' || c == '<' || c == '>') {
            ++pos_;
            return Token{TokenKind::Op, Span{start, pos_}, start_line};
        }

        // Unquoted word / identifier / selector
        int bracket_depth = 0;
        while (pos_ < input_.size()) {
            const char ch = input_[pos_];
            if (opts_.allow_bracket_selectors) {
                if (ch == '[') {
                    ++bracket_depth;
                    ++pos_;
                    continue;
                }
                if (ch == ']' && bracket_depth > 0) {
                    --bracket_depth;
                    ++pos_;
                    continue;
                }
                if (bracket_depth > 0) {
                    if (ch == '\n' || ch == '\r') break;
                    ++pos_;
                    continue;
                }
            }
            if (is_word_delim(ch, pos_)) break;
            ++pos_;
        }
        return Token{TokenKind::Word, Span{start, pos_}, start_line};
    }

    [[nodiscard]] std::vector<Token> tokenize_all() {
        std::vector<Token> out;
        out.reserve(input_.size() / 8 + 16);
        for (;;) {
            Token t = next();
            out.push_back(t);
            if (t.kind == TokenKind::EndOfFile) break;
        }
        return out;
    }

private:
    static bool is_ws(char c) noexcept {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    }

    [[nodiscard]] bool is_word_delim(char c, std::size_t idx) const noexcept {
        if (is_ws(c) || c == '#' || c == '{' || c == '}' || c == '"' ||
            c == '=' || c == '<' || c == '>') {
            return true;
        }
        if ((c == '!' || c == '?') && idx + 1 < input_.size() && input_[idx + 1] == '=') {
            return true;
        }
        return false;
    }

    void skip_ws_and_comments() noexcept {
        while (pos_ < input_.size()) {
            const char c = input_[pos_];
            if (is_ws(c)) {
                if (c == '\n') ++line_;
                ++pos_;
            } else if (c == '#') {
                ++pos_;
                while (pos_ < input_.size() && input_[pos_] != '\n') {
                    ++pos_;
                }
            } else {
                break;
            }
        }
    }

    std::string_view input_;
    LexOptions opts_;
    std::size_t pos_ = 0;
    std::uint32_t line_ = 1;
};

[[nodiscard]] inline std::string_view unquote(std::string_view sv) noexcept {
    if (sv.size() >= 2 && sv.front() == '"' && sv.back() == '"') {
        return sv.substr(1, sv.size() - 2);
    }
    return sv;
}

enum class NodeKind : std::uint8_t {
    Statement,  // key <op> value (scalar or { ... })
    BareValue,  // standalone value or anonymous { ... } inside a list
};

struct Node {
    NodeKind kind = NodeKind::Statement;
    bool is_block = false;
    std::uint32_t line = 1;

    // Backing buffer index inside Document::arenas (0 = original file source).
    std::uint32_t arena_id = 0;

    Span key_span{};    // Statement only
    Span op_span{};     // Statement only
    Span val_span{};    // Scalar token OR { ... } including braces
    Span inner_span{};  // Block only: strictly between '{' and '}'
    Span full_span{};   // From key_span.begin (or val_span.begin) to val_span.end
    Span orig_full_span{};  // Anchor in parent's arena (invariant across REPLACE)

    // Ordered children for block nodes (preserves duplicate keys and declaration order).
    std::vector<Node> children;

    // Mutation state for byte-preserving span-splice serialization.
    bool dirty = false;
    bool deleted = false;
    bool synthetic = false;         // Inserted by INJECT / PREPEND / REPLACE_OR_CREATE
    bool content_replaced = false;  // Replaced with a freshly parsed arena
};

struct ParseDiagnostic {
    std::uint32_t line = 0;
    std::string message;
};

class Document {
public:
    Document() = default;

    // Buffer 0 is always the original source bytes. Additional buffers hold
    // owned fragments injected/replaced by patches so subsequent patches can
    // traverse and mutate them cleanly.
    std::vector<std::unique_ptr<std::string>> arenas;
    bool has_utf8_bom = false;
    bool uses_crlf = false;
    std::vector<Node> roots;
    std::vector<ParseDiagnostic> diagnostics;

    [[nodiscard]] std::string_view arena(std::uint32_t id) const noexcept {
        if (id >= arenas.size() || !arenas[id]) return {};
        return *arenas[id];
    }

    [[nodiscard]] std::uint32_t add_arena(std::string text) {
        const auto id = static_cast<std::uint32_t>(arenas.size());
        arenas.push_back(std::make_unique<std::string>(std::move(text)));
        return id;
    }

    [[nodiscard]] std::string_view key_raw(const Node& n) const noexcept {
        return n.key_span.slice(arena(n.arena_id));
    }

    [[nodiscard]] std::string_view key_text(const Node& n) const noexcept {
        return unquote(key_raw(n));
    }

    [[nodiscard]] std::string_view op_text(const Node& n) const noexcept {
        return n.op_span.slice(arena(n.arena_id));
    }

    [[nodiscard]] std::string_view val_raw(const Node& n) const noexcept {
        return n.val_span.slice(arena(n.arena_id));
    }

    [[nodiscard]] std::string_view val_text(const Node& n) const noexcept {
        return unquote(val_raw(n));
    }

    [[nodiscard]] std::string_view full_raw(const Node& n) const noexcept {
        return n.full_span.slice(arena(n.arena_id));
    }

    [[nodiscard]] std::string_view inner_raw(const Node& n) const noexcept {
        return n.inner_span.slice(arena(n.arena_id));
    }

    [[nodiscard]] std::string_view newline() const noexcept {
        return uses_crlf ? "\r\n" : "\n";
    }

    // Parse a full Clausewitz source buffer into this Document.
    static Document parse(std::string source, LexOptions opts = {}) {
        Document doc;
        if (source.size() >= 3 &&
            static_cast<unsigned char>(source[0]) == 0xEF &&
            static_cast<unsigned char>(source[1]) == 0xBB &&
            static_cast<unsigned char>(source[2]) == 0xBF) {
            doc.has_utf8_bom = true;
        }
        doc.uses_crlf = source.find("\r\n") != std::string::npos;

        const std::uint32_t aid = doc.add_arena(std::move(source));
        const std::string_view sv = doc.arena(aid);
        Lexer lex(sv, opts);
        const std::vector<Token> tokens = lex.tokenize_all();
        std::size_t idx = 0;
        doc.roots = parse_list(tokens, idx, aid, false, doc.diagnostics);
        return doc;
    }

    // Parse a fragment string into a new owned arena on this Document, returning
    // its parsed child nodes (marked synthetic so span-splice knows they have no
    // original offset in the parent's buffer).
    std::vector<Node> parse_fragment(std::string fragment, LexOptions opts = {}) {
        const std::uint32_t aid = add_arena(std::move(fragment));
        const std::string_view sv = arena(aid);
        Lexer lex(sv, opts);
        const std::vector<Token> tokens = lex.tokenize_all();
        std::size_t idx = 0;
        std::vector<ParseDiagnostic> frag_diags;
        auto nodes = parse_list(tokens, idx, aid, false, frag_diags);
        for (auto& n : nodes) {
            n.synthetic = true;
        }
        for (auto& d : frag_diags) {
            diagnostics.push_back(std::move(d));
        }
        return nodes;
    }

    // Replace a target node's value (preserving its key & operator for Statement
    // nodes) and re-parse the replacement into a dedicated arena so subsequent
    // patches can keep traversing and mutating its children!
    void replace_node_value_parsed(Node& target, std::string new_val_text, LexOptions opts = {}) {
        std::string rebuilt;
        if (target.kind == NodeKind::Statement) {
            rebuilt.append(key_raw(target));
            rebuilt.push_back(' ');
            rebuilt.append(op_text(target));
            rebuilt.push_back(' ');
        }
        rebuilt.append(new_val_text);

        const std::uint32_t new_aid = add_arena(std::move(rebuilt));
        const std::string_view sv = arena(new_aid);
        Lexer lex(sv, opts);
        const auto tokens = lex.tokenize_all();
        std::size_t idx = 0;
        std::vector<ParseDiagnostic> frag_diags;
        auto parsed = parse_list(tokens, idx, new_aid, false, frag_diags);
        for (auto& d : frag_diags) diagnostics.push_back(std::move(d));

        const Span keep_orig_span = target.orig_full_span;
        const bool keep_synthetic = target.synthetic;
        if (!parsed.empty()) {
            target = std::move(parsed[0]);
        } else {
            target.arena_id = new_aid;
            target.full_span = Span{0, sv.size()};
            target.val_span = target.full_span;
            target.is_block = false;
            target.children.clear();
        }
        target.orig_full_span = keep_orig_span;
        target.synthetic = keep_synthetic;
        target.dirty = true;
        target.content_replaced = true;
    }

    // Replace an entire node with raw statement text (re-parsed into a new arena).
    void replace_node_full_parsed(Node& target, std::string new_full_text, LexOptions opts = {}) {
        const std::uint32_t new_aid = add_arena(std::move(new_full_text));
        const std::string_view sv = arena(new_aid);
        Lexer lex(sv, opts);
        const auto tokens = lex.tokenize_all();
        std::size_t idx = 0;
        std::vector<ParseDiagnostic> frag_diags;
        auto parsed = parse_list(tokens, idx, new_aid, false, frag_diags);
        for (auto& d : frag_diags) diagnostics.push_back(std::move(d));

        const Span keep_orig_span = target.orig_full_span;
        const bool keep_synthetic = target.synthetic;
        if (!parsed.empty()) {
            target = std::move(parsed[0]);
        } else {
            target.arena_id = new_aid;
            target.full_span = Span{0, sv.size()};
            target.val_span = target.full_span;
            target.is_block = false;
            target.children.clear();
        }
        target.orig_full_span = keep_orig_span;
        target.synthetic = keep_synthetic;
        target.dirty = true;
        target.content_replaced = true;
    }

    // Serialize the whole document back to bytes, preserving untouched regions
    // byte-for-byte.
    [[nodiscard]] std::string serialize() const {
        if (arenas.empty() || !arenas[0]) return {};
        const std::string_view root_buf = *arenas[0];
        const std::size_t content_start = has_utf8_bom ? 3 : 0;

        bool any_dirty = false;
        for (const auto& n : roots) {
            if (n.dirty || n.deleted || n.synthetic) {
                any_dirty = true;
                break;
            }
        }
        if (!any_dirty) {
            return std::string(root_buf);
        }

        std::string out;
        out.reserve(root_buf.size() + 1024);
        if (has_utf8_bom) {
            out.append(root_buf.substr(0, 3));
        }
        serialize_children(out, root_buf, Span{content_start, root_buf.size()}, roots, 0);
        return out;
    }

private:
    static std::vector<Node> parse_list(
        const std::vector<Token>& tokens,
        std::size_t& idx,
        std::uint32_t arena_id,
        bool stop_at_rbrace,
        std::vector<ParseDiagnostic>& diags) {
        std::vector<Node> list;

        while (idx < tokens.size()) {
            const Token& t = tokens[idx];
            if (t.kind == TokenKind::EndOfFile) break;
            if (t.kind == TokenKind::RBrace) {
                if (stop_at_rbrace) {
                    ++idx;
                } else {
                    diags.push_back(ParseDiagnostic{t.line, "unexpected '}' at top level"});
                    ++idx;
                }
                break;
            }

            // Anonymous block inside a list: { ... }
            if (t.kind == TokenKind::LBrace) {
                Node node;
                node.kind = NodeKind::BareValue;
                node.is_block = true;
                node.line = t.line;
                node.arena_id = arena_id;
                const std::size_t open_begin = t.span.begin;
                const std::size_t inner_begin = t.span.end;
                ++idx;
                node.children = parse_list(tokens, idx, arena_id, true, diags);
                std::size_t close_end = inner_begin;
                std::size_t inner_end = inner_begin;
                if (idx > 0 && tokens[idx - 1].kind == TokenKind::RBrace) {
                    inner_end = tokens[idx - 1].span.begin;
                    close_end = tokens[idx - 1].span.end;
                }
                node.val_span = Span{open_begin, close_end};
                node.inner_span = Span{inner_begin, inner_end};
                node.full_span = node.val_span;
                node.orig_full_span = node.full_span;
                list.push_back(std::move(node));
                continue;
            }

            // Statement: (Word|Quoted) Op (Word|Quoted|LBrace)
            if ((t.kind == TokenKind::Word || t.kind == TokenKind::Quoted) &&
                idx + 1 < tokens.size() && tokens[idx + 1].kind == TokenKind::Op) {
                const Token& key_tok = t;
                const Token& op_tok = tokens[idx + 1];
                idx += 2;

                Node node;
                node.kind = NodeKind::Statement;
                node.line = key_tok.line;
                node.arena_id = arena_id;
                node.key_span = key_tok.span;
                node.op_span = op_tok.span;

                if (idx >= tokens.size() || tokens[idx].kind == TokenKind::EndOfFile ||
                    tokens[idx].kind == TokenKind::RBrace) {
                    diags.push_back(ParseDiagnostic{op_tok.line, "missing value after operator"});
                    node.val_span = Span{op_tok.span.end, op_tok.span.end};
                    node.full_span = Span{key_tok.span.begin, op_tok.span.end};
                    node.orig_full_span = node.full_span;
                    list.push_back(std::move(node));
                    continue;
                }

                const Token& val_tok = tokens[idx];
                if (val_tok.kind == TokenKind::LBrace) {
                    node.is_block = true;
                    const std::size_t open_begin = val_tok.span.begin;
                    const std::size_t inner_begin = val_tok.span.end;
                    ++idx;
                    node.children = parse_list(tokens, idx, arena_id, true, diags);
                    std::size_t close_end = inner_begin;
                    std::size_t inner_end = inner_begin;
                    if (idx > 0 && tokens[idx - 1].kind == TokenKind::RBrace) {
                        inner_end = tokens[idx - 1].span.begin;
                        close_end = tokens[idx - 1].span.end;
                    }
                    node.val_span = Span{open_begin, close_end};
                    node.inner_span = Span{inner_begin, inner_end};
                    node.full_span = Span{key_tok.span.begin, close_end};
                    node.orig_full_span = node.full_span;
                } else {
                    node.is_block = false;
                    node.val_span = val_tok.span;
                    node.full_span = Span{key_tok.span.begin, val_tok.span.end};
                    node.orig_full_span = node.full_span;
                    ++idx;
                }
                list.push_back(std::move(node));
                continue;
            }

            // Bare scalar value (e.g. list item or bare REMOVE:key)
            Node node;
            node.kind = NodeKind::BareValue;
            node.is_block = false;
            node.line = t.line;
            node.arena_id = arena_id;
            node.val_span = t.span;
            node.full_span = t.span;
            node.orig_full_span = node.full_span;
            ++idx;
            list.push_back(std::move(node));
        }

        return list;
    }

    static std::string make_indent(int depth) {
        return std::string(static_cast<std::size_t>(depth > 0 ? depth : 0), '\t');
    }

    static std::string reindent_block(std::string_view text, int depth, std::string_view nl) {
        if (depth <= 0) return std::string(text);
        const std::string ind = make_indent(depth);
        std::string out;
        out.reserve(text.size() + 64);
        std::size_t i = 0;
        bool first_line = true;
        while (i < text.size()) {
            const std::size_t nl_pos = text.find('\n', i);
            std::string_view line = (nl_pos == std::string_view::npos)
                                        ? text.substr(i)
                                        : text.substr(i, nl_pos - i);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            if (!first_line) {
                out.append(nl);
                if (!line.empty()) out.append(ind);
            }
            out.append(line);
            first_line = false;
            if (nl_pos == std::string_view::npos) break;
            i = nl_pos + 1;
        }
        return out;
    }

    // Trim trailing horizontal whitespace on the current output line if a deleted
    // node occupied an entire line by itself.
    static void trim_empty_deleted_line(std::string& out, std::string_view buf, std::size_t& cursor) {
        // Check if everything after the last '\n' in `out` is horizontal whitespace,
        // and everything from `cursor` to the next '\n' (or EOF) in `buf` is also
        // horizontal whitespace. If so, drop the whole blank line left behind.
        std::size_t line_start = out.rfind('\n');
        line_start = (line_start == std::string::npos) ? 0 : (line_start + 1);
        for (std::size_t i = line_start; i < out.size(); ++i) {
            if (out[i] != ' ' && out[i] != '\t' && out[i] != '\r') return;
        }
        std::size_t p = cursor;
        while (p < buf.size() && (buf[p] == ' ' || buf[p] == '\t' || buf[p] == '\r')) {
            ++p;
        }
        if (p < buf.size() && buf[p] == '\n') {
            out.resize(line_start);
            cursor = p + 1;
        }
    }

    void serialize_node(std::string& out, const Node& node, int depth) const {
        if (node.deleted) return;
        const std::string_view src = arena(node.arena_id);

        if (!node.dirty) {
            out.append(node.full_span.slice(src));
            return;
        }

        // Check if any children were mutated; if not and this was a clean
        // replacement, emit full_span directly from its new arena.
        bool child_mutated = false;
        for (const auto& ch : node.children) {
            if (ch.dirty || ch.deleted || ch.synthetic) {
                child_mutated = true;
                break;
            }
        }
        if (!child_mutated) {
            out.append(node.full_span.slice(src));
            return;
        }

        // Block with dirty children: preserve header, '{', comments, untouched
        // siblings, and closing '}'.
        if (node.is_block) {
            if (node.kind == NodeKind::Statement) {
                out.append(node.key_span.slice(src));
                // Preserve exact bytes between key end and '{' end (spaces, op, spaces, '{').
                out.append(src.substr(node.key_span.end, node.inner_span.begin - node.key_span.end));
            } else {
                out.push_back('{');
            }
            serialize_children(out, src, node.inner_span, node.children, depth + 1);
            out.push_back('}');
            return;
        }

        out.append(node.full_span.slice(src));
    }

    void serialize_children(
        std::string& out,
        std::string_view parent_buf,
        Span inner_span,
        const std::vector<Node>& children,
        int child_depth) const {
        const std::string_view nl = newline();
        const std::string ind = make_indent(child_depth);

        // Separate leading synthetic nodes (PREPEND), original-anchored nodes,
        // and trailing synthetic nodes (INJECT / REPLACE_OR_CREATE).
        std::size_t first_orig = 0;
        while (first_orig < children.size() && children[first_orig].synthetic) {
            ++first_orig;
        }

        // Emit prepended synthetic nodes right at start of inner_span.
        for (std::size_t i = 0; i < first_orig; ++i) {
            if (children[i].deleted) continue;
            if (child_depth > 0) {
                out.append(nl);
                out.append(ind);
            } else if (!out.empty() && out.back() != '\n') {
                out.append(nl);
            }
            std::string tmp;
            serialize_node(tmp, children[i], child_depth);
            out.append(reindent_block(tmp, child_depth, nl));
            if (child_depth == 0) out.append(nl);
        }

        // Walk original children in span order, splicing any synthetic nodes
        // that appear between or after them.
        std::size_t cursor = inner_span.begin;
        for (std::size_t i = first_orig; i < children.size(); ++i) {
            const Node& ch = children[i];
            if (ch.synthetic) {
                if (ch.deleted) continue;
                // Emit synthetic node right here (before trailing whitespace of block).
                // If this is trailing INJECT after the last original child, keep any
                // trailing comment on the last original line before inserting.
                if (i > first_orig && cursor < inner_span.end) {
                    const std::size_t eol = parent_buf.find('\n', cursor);
                    if (eol != std::string_view::npos && eol < inner_span.end) {
                        out.append(parent_buf.substr(cursor, (eol + 1) - cursor));
                        cursor = eol + 1;
                    }
                }
                if (child_depth > 0) {
                    if (out.empty() || out.back() != '\n') out.append(nl);
                    out.append(ind);
                } else {
                    if (!out.empty() && out.back() != '\n') out.append(nl);
                }
                std::string tmp;
                serialize_node(tmp, ch, child_depth);
                out.append(reindent_block(tmp, child_depth, nl));
                out.append(nl);
                continue;
            }

            // Original child anchored in parent_buf: copy gap before it.
            if (ch.orig_full_span.begin > cursor) {
                out.append(parent_buf.substr(cursor, ch.orig_full_span.begin - cursor));
            }
            if (ch.deleted) {
                cursor = ch.orig_full_span.end;
                trim_empty_deleted_line(out, parent_buf, cursor);
            } else {
                serialize_node(out, ch, child_depth);
                cursor = ch.orig_full_span.end;
            }
        }

        // Copy remaining untouched trailing bytes/comments up to inner_span.end.
        if (cursor < inner_span.end) {
            // If we ended on a newly emitted trailing synthetic node + newline and
            // the remaining tail is purely blank indentation before '}', keep the
            // closing brace neatly indented without duplicating blank lines.
            out.append(parent_buf.substr(cursor, inner_span.end - cursor));
        }
    }
};

}  // namespace edg_patcher
