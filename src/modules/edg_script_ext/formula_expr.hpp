#pragma once

// Pure C++20 deterministic fixed-point (x1000 int64_t) formula compiler & VM
// for edg_script_ext (edg_eval_var / edg_check_var_expr).
// Zero EU4/Windows dependencies so it can be unit-tested natively.

#include "value_expr.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace edg_script {

enum class CompareOp : std::uint8_t {
    None = 0,
    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,
};

inline std::string_view compare_op_symbol(CompareOp op, bool invert = false) noexcept {
    if (invert) {
        switch (op) {
        case CompareOp::Eq: return "!=";
        case CompareOp::Ne: return "==";
        case CompareOp::Lt: return ">=";
        case CompareOp::Le: return ">";
        case CompareOp::Gt: return "<=";
        case CompareOp::Ge: return "<";
        case CompareOp::None: return "";
        }
    }
    switch (op) {
    case CompareOp::Eq: return "==";
    case CompareOp::Ne: return "!=";
    case CompareOp::Lt: return "<";
    case CompareOp::Le: return "<=";
    case CompareOp::Gt: return ">";
    case CompareOp::Ge: return ">=";
    case CompareOp::None: return "";
    }
    return "";
}

// Splits a chained scope-prefixed reference such as:
//   "my_var"                       -> scope="", key="my_var"
//   "ROOT.my_var"                  -> scope="ROOT", key="my_var"
//   "ROOT.overlord.my_var"         -> scope="ROOT.overlord", key="my_var"
//   "event_target:foo.my_var"      -> scope="event_target:foo", key="my_var"
//   "ROOT.modifier:discipline"     -> scope="ROOT", key="modifier:discipline"
//   "modifier:discipline"          -> scope="", key="modifier:discipline"
//   "owner.gov_power:mech/power"   -> scope="owner", key="gov_power:mech/power"
inline void split_scope_chain(std::string_view expr, std::string& out_scope, std::string& out_key) {
    out_scope.clear();
    out_key.clear();

    // Find the last '.' that is NOT inside a key suffix like "modifier:..." or "gov_power:...".
    // Note: "event_target:foo.bar" has ':' BEFORE '.', so scanning from the right for '.'
    // works cleanly as long as we stop if the right side contains a scope-less key.
    const std::size_t last_dot = expr.rfind('.');
    if (last_dot != std::string_view::npos && last_dot > 0 && last_dot + 1 < expr.size()) {
        const std::string_view left = expr.substr(0, last_dot);
        const std::string_view right = expr.substr(last_dot + 1);
        out_scope.assign(left);
        out_key.assign(right);
        return;
    }
    out_key.assign(expr);
}

enum class FormulaOp : std::uint8_t {
    PushLiteral = 0,
    LoadRef,       // refs[arg] -> value (0 if missing)
    ExistsRef,     // refs[arg] -> kFixedScale if exists else 0
    LoadLocal,     // locals[arg]
    Neg,
    Not,
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,
    Floor,
    Ceil,
    Round,
    Trunc,
    Abs,
    Min,           // pops 2, pushes min
    Max,           // pops 2, pushes max
    Clamp,         // pops 3 (x, lo, hi), pushes clamp(x, lo, hi)
    Jump,          // ip = arg
    JumpIfFalse,   // pop top; if == 0 -> ip = arg
    JumpIfFalsePeek,  // peek top; if == 0 -> ip = arg (used for &&)
    JumpIfTruePeek,   // peek top; if != 0 -> ip = arg (used for ||)
    ToBool,        // top = (top != 0 ? kFixedScale : 0)
    Pop,
};

struct FormulaInstr {
    FormulaOp op = FormulaOp::PushLiteral;
    std::uint32_t arg = 0;
    std::int64_t literal = 0;
};

struct FormulaProgram {
    std::vector<FormulaInstr> code;
    std::vector<ValueRef> refs;

    // Optional top-level comparison metadata for auto-generated trigger tooltips.
    CompareOp top_compare = CompareOp::None;
    std::vector<FormulaInstr> top_lhs_code;
    std::vector<FormulaInstr> top_rhs_code;

    bool empty() const noexcept { return code.empty(); }
};

struct FormulaEvalResult {
    std::int64_t value_milli = 0;
    bool ok = true;
    bool div_by_zero = false;
    bool has_compare_parts = false;
    std::int64_t lhs_milli = 0;
    std::int64_t rhs_milli = 0;
};

// Resolver interface for runtime variable/export lookups.
struct FormulaResolver {
    // Returns std::nullopt when the variable/export is missing.
    std::function<std::optional<std::int64_t>(const ValueRef&)> read;
    // Optional explicit existence check; defaults to read(ref).has_value().
    std::function<bool(const ValueRef&)> exists;
};

namespace detail {

enum class TokKind : std::uint8_t {
    End = 0,
    Number,
    Ident,
    VarRef,
    ExportRef,
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    LParen,
    RParen,
    Comma,
    Question,
    Colon,
    Bang,
    EqEq,
    BangEq,
    Lt,
    Le,
    Gt,
    Ge,
    AndAnd,
    OrOr,
    Invalid,
};

struct Token {
    TokKind kind = TokKind::End;
    std::string text;
    std::int64_t num_milli = 0;
    std::size_t pos = 0;
};

inline bool is_ident_start(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalpha(u) != 0 || c == '_';
}

inline bool is_ident_char(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_';
}

inline bool is_ref_char(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_' || c == '.' || c == ':' || c == '@';
}

inline bool tokenize_formula(std::string_view src, std::vector<Token>& out, std::string& err) {
    out.clear();
    err.clear();
    std::size_t i = 0;
    const std::size_t n = src.size();

    while (i < n) {
        const char c = src[i];
        if (std::isspace(static_cast<unsigned char>(c))) {
            ++i;
            continue;
        }

        const std::size_t start = i;
        if (std::isdigit(static_cast<unsigned char>(c)) ||
            (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(src[i + 1])))) {
            bool seen_dot = false;
            while (i < n && (std::isdigit(static_cast<unsigned char>(src[i])) || (!seen_dot && src[i] == '.'))) {
                if (src[i] == '.') seen_dot = true;
                ++i;
            }
            const std::string_view slice = src.substr(start, i - start);
            std::int64_t val = 0;
            if (!parse_fixed_milli(slice, val)) {
                err = "invalid numeric literal '" + std::string(slice) + "'";
                return false;
            }
            out.push_back(Token{TokKind::Number, std::string(slice), val, start});
            continue;
        }

        if (is_ident_start(c)) {
            // Check for var: or export: prefixed reference
            std::size_t j = i;
            while (j < n && is_ident_char(src[j])) ++j;
            if (j < n && src[j] == ':') {
                const std::string prefix_low = to_lower_ascii(src.substr(i, j - i));
                if (prefix_low == "var" || prefix_low == "export") {
                    i = j + 1;
                    const std::size_t ref_start = i;
                    while (i < n) {
                        if (is_ref_char(src[i])) {
                            ++i;
                            continue;
                        }
                        // Allow single '/' inside export:gov_power:<mech>/<power> when directly adjacent to ident chars
                        if (prefix_low == "export" && src[i] == '/' && i > ref_start && i + 1 < n &&
                            is_ident_char(src[i + 1])) {
                            const std::string cur_low = to_lower_ascii(src.substr(ref_start, i - ref_start));
                            if (cur_low.find("gov_power:") != std::string::npos) {
                                ++i;
                                continue;
                            }
                        }
                        break;
                    }
                    if (i == ref_start) {
                        err = "empty reference after '" + prefix_low + ":'";
                        return false;
                    }
                    Token tok;
                    tok.kind = (prefix_low == "var") ? TokKind::VarRef : TokKind::ExportRef;
                    tok.text.assign(src.substr(ref_start, i - ref_start));
                    tok.pos = start;
                    out.push_back(std::move(tok));
                    continue;
                }
            }

            const std::string_view ident = src.substr(i, j - i);
            i = j;
            out.push_back(Token{TokKind::Ident, std::string(ident), 0, start});
            continue;
        }

        // Two-character operators
        if (i + 1 < n) {
            const char c2 = src[i + 1];
            if (c == '=' && c2 == '=') { out.push_back({TokKind::EqEq, "==", 0, start}); i += 2; continue; }
            if (c == '!' && c2 == '=') { out.push_back({TokKind::BangEq, "!=", 0, start}); i += 2; continue; }
            if (c == '<' && c2 == '=') { out.push_back({TokKind::Le, "<=", 0, start}); i += 2; continue; }
            if (c == '>' && c2 == '=') { out.push_back({TokKind::Ge, ">=", 0, start}); i += 2; continue; }
            if (c == '&' && c2 == '&') { out.push_back({TokKind::AndAnd, "&&", 0, start}); i += 2; continue; }
            if (c == '|' && c2 == '|') { out.push_back({TokKind::OrOr, "||", 0, start}); i += 2; continue; }
        }

        // Single-character operators
        switch (c) {
        case '+': out.push_back({TokKind::Plus, "+", 0, start}); ++i; break;
        case '-': out.push_back({TokKind::Minus, "-", 0, start}); ++i; break;
        case '*': out.push_back({TokKind::Star, "*", 0, start}); ++i; break;
        case '/': out.push_back({TokKind::Slash, "/", 0, start}); ++i; break;
        case '%': out.push_back({TokKind::Percent, "%", 0, start}); ++i; break;
        case '(': out.push_back({TokKind::LParen, "(", 0, start}); ++i; break;
        case ')': out.push_back({TokKind::RParen, ")", 0, start}); ++i; break;
        case ',': out.push_back({TokKind::Comma, ",", 0, start}); ++i; break;
        case '?': out.push_back({TokKind::Question, "?", 0, start}); ++i; break;
        case ':': out.push_back({TokKind::Colon, ":", 0, start}); ++i; break;
        case '!': out.push_back({TokKind::Bang, "!", 0, start}); ++i; break;
        case '<': out.push_back({TokKind::Lt, "<", 0, start}); ++i; break;
        case '>': out.push_back({TokKind::Gt, ">", 0, start}); ++i; break;
        default:
            err = "unexpected character '" + std::string(1, c) + "' at position " + std::to_string(start);
            return false;
        }
    }

    out.push_back(Token{TokKind::End, "", 0, n});
    return true;
}

class FormulaCompiler {
public:
    FormulaCompiler(const std::vector<Token>& tokens,
                    const std::unordered_map<std::string, std::uint32_t>& locals,
                    FormulaProgram& prog,
                    std::string& err)
        : tokens_(tokens), locals_(locals), prog_(prog), err_(err) {}

    bool compile() {
        std::vector<FormulaInstr> code;
        if (!parse_expr(code, 0, true)) return false;
        if (peek().kind != TokKind::End) {
            err_ = "unexpected token '" + peek().text + "' at position " + std::to_string(peek().pos);
            return false;
        }
        prog_.code = std::move(code);
        return true;
    }

private:
    static constexpr int kMaxDepth = 48;

    const std::vector<Token>& tokens_;
    const std::unordered_map<std::string, std::uint32_t>& locals_;
    FormulaProgram& prog_;
    std::string& err_;
    std::size_t pos_ = 0;

    const Token& peek() const noexcept { return tokens_[pos_]; }
    const Token& advance() noexcept { return tokens_[pos_++]; }

    bool match(TokKind k) noexcept {
        if (peek().kind == k) {
            ++pos_;
            return true;
        }
        return false;
    }

    std::uint32_t intern_ref(ValueRefKind kind, std::string_view raw) {
        ValueRef ref;
        ref.kind = kind;
        split_scope_chain(raw, ref.scope_prefix, ref.key);
        for (std::size_t i = 0; i < prog_.refs.size(); ++i) {
            const auto& r = prog_.refs[i];
            if (r.kind == ref.kind && r.scope_prefix == ref.scope_prefix && r.key == ref.key) {
                return static_cast<std::uint32_t>(i);
            }
        }
        prog_.refs.push_back(std::move(ref));
        return static_cast<std::uint32_t>(prog_.refs.size() - 1);
    }

    bool parse_expr(std::vector<FormulaInstr>& out, int depth, bool allow_top_compare) {
        if (depth > kMaxDepth) {
            err_ = "expression nesting too deep";
            return false;
        }
        return parse_ternary(out, depth, allow_top_compare);
    }

    bool parse_ternary(std::vector<FormulaInstr>& out, int depth, bool allow_top_compare) {
        if (!parse_or(out, depth, allow_top_compare)) return false;
        if (!match(TokKind::Question)) return true;

        // Top-level ternary cancels top-level comparison metadata.
        prog_.top_compare = CompareOp::None;
        prog_.top_lhs_code.clear();
        prog_.top_rhs_code.clear();

        const std::size_t jfalse = out.size();
        out.push_back(FormulaInstr{FormulaOp::JumpIfFalse, 0, 0});
        if (!parse_expr(out, depth + 1, false)) return false;
        if (!match(TokKind::Colon)) {
            err_ = "expected ':' in ternary expression";
            return false;
        }
        const std::size_t jend = out.size();
        out.push_back(FormulaInstr{FormulaOp::Jump, 0, 0});
        out[jfalse].arg = static_cast<std::uint32_t>(out.size());
        if (!parse_expr(out, depth + 1, false)) return false;
        out[jend].arg = static_cast<std::uint32_t>(out.size());
        return true;
    }

    bool parse_or(std::vector<FormulaInstr>& out, int depth, bool allow_top_compare) {
        if (!parse_and(out, depth, allow_top_compare)) return false;
        while (match(TokKind::OrOr)) {
            prog_.top_compare = CompareOp::None;
            prog_.top_lhs_code.clear();
            prog_.top_rhs_code.clear();

            const std::size_t jtrue = out.size();
            out.push_back(FormulaInstr{FormulaOp::JumpIfTruePeek, 0, 0});
            out.push_back(FormulaInstr{FormulaOp::Pop, 0, 0});
            if (!parse_and(out, depth + 1, false)) return false;
            out[jtrue].arg = static_cast<std::uint32_t>(out.size());
            out.push_back(FormulaInstr{FormulaOp::ToBool, 0, 0});
        }
        return true;
    }

    bool parse_and(std::vector<FormulaInstr>& out, int depth, bool allow_top_compare) {
        if (!parse_equality(out, depth, allow_top_compare)) return false;
        while (match(TokKind::AndAnd)) {
            prog_.top_compare = CompareOp::None;
            prog_.top_lhs_code.clear();
            prog_.top_rhs_code.clear();

            const std::size_t jfalse = out.size();
            out.push_back(FormulaInstr{FormulaOp::JumpIfFalsePeek, 0, 0});
            out.push_back(FormulaInstr{FormulaOp::Pop, 0, 0});
            if (!parse_equality(out, depth + 1, false)) return false;
            out[jfalse].arg = static_cast<std::uint32_t>(out.size());
            out.push_back(FormulaInstr{FormulaOp::ToBool, 0, 0});
        }
        return true;
    }

    bool parse_equality(std::vector<FormulaInstr>& out, int depth, bool allow_top_compare) {
        const std::size_t lhs_start = out.size();
        if (!parse_relational(out, depth, allow_top_compare)) return false;
        int cmp_count = 0;
        while (peek().kind == TokKind::EqEq || peek().kind == TokKind::BangEq) {
            const TokKind op_tok = advance().kind;
            const std::size_t rhs_start = out.size();
            if (!parse_relational(out, depth + 1, false)) return false;
            const std::size_t rhs_end = out.size();
            out.push_back(FormulaInstr{op_tok == TokKind::EqEq ? FormulaOp::Eq : FormulaOp::Ne, 0, 0});
            ++cmp_count;
            if (allow_top_compare && cmp_count == 1 && prog_.top_compare == CompareOp::None) {
                prog_.top_compare = (op_tok == TokKind::EqEq) ? CompareOp::Eq : CompareOp::Ne;
                prog_.top_lhs_code.assign(out.begin() + static_cast<std::ptrdiff_t>(lhs_start),
                                          out.begin() + static_cast<std::ptrdiff_t>(rhs_start));
                prog_.top_rhs_code.assign(out.begin() + static_cast<std::ptrdiff_t>(rhs_start),
                                          out.begin() + static_cast<std::ptrdiff_t>(rhs_end));
            } else if (cmp_count > 1) {
                prog_.top_compare = CompareOp::None;
                prog_.top_lhs_code.clear();
                prog_.top_rhs_code.clear();
            }
        }
        return true;
    }

    bool parse_relational(std::vector<FormulaInstr>& out, int depth, bool allow_top_compare) {
        const std::size_t lhs_start = out.size();
        if (!parse_additive(out, depth)) return false;
        int cmp_count = 0;
        while (peek().kind == TokKind::Lt || peek().kind == TokKind::Le ||
               peek().kind == TokKind::Gt || peek().kind == TokKind::Ge) {
            const TokKind op_tok = advance().kind;
            const std::size_t rhs_start = out.size();
            if (!parse_additive(out, depth + 1)) return false;
            const std::size_t rhs_end = out.size();

            FormulaOp fop = FormulaOp::Lt;
            CompareOp cop = CompareOp::Lt;
            if (op_tok == TokKind::Le) { fop = FormulaOp::Le; cop = CompareOp::Le; }
            else if (op_tok == TokKind::Gt) { fop = FormulaOp::Gt; cop = CompareOp::Gt; }
            else if (op_tok == TokKind::Ge) { fop = FormulaOp::Ge; cop = CompareOp::Ge; }
            out.push_back(FormulaInstr{fop, 0, 0});
            ++cmp_count;
            if (allow_top_compare && cmp_count == 1) {
                prog_.top_compare = cop;
                prog_.top_lhs_code.assign(out.begin() + static_cast<std::ptrdiff_t>(lhs_start),
                                          out.begin() + static_cast<std::ptrdiff_t>(rhs_start));
                prog_.top_rhs_code.assign(out.begin() + static_cast<std::ptrdiff_t>(rhs_start),
                                          out.begin() + static_cast<std::ptrdiff_t>(rhs_end));
            } else if (cmp_count > 1) {
                prog_.top_compare = CompareOp::None;
                prog_.top_lhs_code.clear();
                prog_.top_rhs_code.clear();
            }
        }
        return true;
    }

    bool parse_additive(std::vector<FormulaInstr>& out, int depth) {
        if (!parse_multiplicative(out, depth)) return false;
        while (peek().kind == TokKind::Plus || peek().kind == TokKind::Minus) {
            const TokKind op = advance().kind;
            if (!parse_multiplicative(out, depth + 1)) return false;
            out.push_back(FormulaInstr{op == TokKind::Plus ? FormulaOp::Add : FormulaOp::Sub, 0, 0});
        }
        return true;
    }

    bool parse_multiplicative(std::vector<FormulaInstr>& out, int depth) {
        if (!parse_unary(out, depth)) return false;
        while (peek().kind == TokKind::Star || peek().kind == TokKind::Slash || peek().kind == TokKind::Percent) {
            const TokKind op = advance().kind;
            if (!parse_unary(out, depth + 1)) return false;
            FormulaOp fop = FormulaOp::Mul;
            if (op == TokKind::Slash) fop = FormulaOp::Div;
            else if (op == TokKind::Percent) fop = FormulaOp::Mod;
            out.push_back(FormulaInstr{fop, 0, 0});
        }
        return true;
    }

    bool parse_unary(std::vector<FormulaInstr>& out, int depth) {
        if (match(TokKind::Plus)) {
            return parse_unary(out, depth + 1);
        }
        if (match(TokKind::Minus)) {
            if (!parse_unary(out, depth + 1)) return false;
            out.push_back(FormulaInstr{FormulaOp::Neg, 0, 0});
            return true;
        }
        if (match(TokKind::Bang)) {
            if (!parse_unary(out, depth + 1)) return false;
            out.push_back(FormulaInstr{FormulaOp::Not, 0, 0});
            return true;
        }
        return parse_primary(out, depth);
    }

    bool parse_call(const std::string& raw_name, std::vector<FormulaInstr>& out, int depth) {
        const std::string fn = to_lower_ascii(raw_name);
        // Special functions taking a direct var:/export: ref as first argument
        if (fn == "exists" || fn == "has_var") {
            if (peek().kind != TokKind::VarRef && peek().kind != TokKind::ExportRef) {
                err_ = fn + "() requires a var:... or export:... argument";
                return false;
            }
            const Token ref_tok = advance();
            const std::uint32_t idx = intern_ref(
                ref_tok.kind == TokKind::VarRef ? ValueRefKind::Variable : ValueRefKind::Export,
                ref_tok.text);
            if (!match(TokKind::RParen)) {
                err_ = "expected ')' after " + fn + "() argument";
                return false;
            }
            out.push_back(FormulaInstr{FormulaOp::ExistsRef, idx, 0});
            return true;
        }

        if (fn == "default") {
            if (peek().kind != TokKind::VarRef && peek().kind != TokKind::ExportRef) {
                err_ = "default() requires a var:... or export:... first argument";
                return false;
            }
            const Token ref_tok = advance();
            const std::uint32_t idx = intern_ref(
                ref_tok.kind == TokKind::VarRef ? ValueRefKind::Variable : ValueRefKind::Export,
                ref_tok.text);
            if (!match(TokKind::Comma)) {
                err_ = "default() requires 2 arguments: default(var:x, fallback)";
                return false;
            }
            out.push_back(FormulaInstr{FormulaOp::ExistsRef, idx, 0});
            const std::size_t jfalse = out.size();
            out.push_back(FormulaInstr{FormulaOp::JumpIfFalse, 0, 0});
            out.push_back(FormulaInstr{FormulaOp::LoadRef, idx, 0});
            const std::size_t jend = out.size();
            out.push_back(FormulaInstr{FormulaOp::Jump, 0, 0});
            out[jfalse].arg = static_cast<std::uint32_t>(out.size());
            if (!parse_expr(out, depth + 1, false)) return false;
            out[jend].arg = static_cast<std::uint32_t>(out.size());
            if (!match(TokKind::RParen)) {
                err_ = "expected ')' after default()";
                return false;
            }
            return true;
        }

        if (fn == "if") {
            if (!parse_expr(out, depth + 1, false)) return false;
            if (!match(TokKind::Comma)) { err_ = "if() requires 3 arguments"; return false; }
            const std::size_t jfalse = out.size();
            out.push_back(FormulaInstr{FormulaOp::JumpIfFalse, 0, 0});
            if (!parse_expr(out, depth + 1, false)) return false;
            if (!match(TokKind::Comma)) { err_ = "if() requires 3 arguments"; return false; }
            const std::size_t jend = out.size();
            out.push_back(FormulaInstr{FormulaOp::Jump, 0, 0});
            out[jfalse].arg = static_cast<std::uint32_t>(out.size());
            if (!parse_expr(out, depth + 1, false)) return false;
            out[jend].arg = static_cast<std::uint32_t>(out.size());
            if (!match(TokKind::RParen)) { err_ = "expected ')' after if()"; return false; }
            return true;
        }

        // Standard eager-evaluated functions
        std::size_t argc = 0;
        if (peek().kind != TokKind::RParen) {
            while (true) {
                if (!parse_expr(out, depth + 1, false)) return false;
                ++argc;
                if (!match(TokKind::Comma)) break;
            }
        }
        if (!match(TokKind::RParen)) {
            err_ = "expected ')' after arguments to " + raw_name + "()";
            return false;
        }

        auto require_argc = [&](std::size_t expected) -> bool {
            if (argc != expected) {
                err_ = fn + "() expects " + std::to_string(expected) + " argument(s), got " + std::to_string(argc);
                return false;
            }
            return true;
        };

        if (fn == "floor") { if (!require_argc(1)) return false; out.push_back({FormulaOp::Floor, 0, 0}); return true; }
        if (fn == "ceil")  { if (!require_argc(1)) return false; out.push_back({FormulaOp::Ceil, 0, 0}); return true; }
        if (fn == "round") { if (!require_argc(1)) return false; out.push_back({FormulaOp::Round, 0, 0}); return true; }
        if (fn == "trunc") { if (!require_argc(1)) return false; out.push_back({FormulaOp::Trunc, 0, 0}); return true; }
        if (fn == "abs")   { if (!require_argc(1)) return false; out.push_back({FormulaOp::Abs, 0, 0}); return true; }
        if (fn == "clamp") { if (!require_argc(3)) return false; out.push_back({FormulaOp::Clamp, 0, 0}); return true; }
        if (fn == "min" || fn == "max") {
            if (argc < 2) {
                err_ = fn + "() requires at least 2 arguments";
                return false;
            }
            const FormulaOp op = (fn == "min") ? FormulaOp::Min : FormulaOp::Max;
            for (std::size_t i = 1; i < argc; ++i) {
                out.push_back(FormulaInstr{op, 0, 0});
            }
            return true;
        }

        err_ = "unknown function '" + raw_name + "()'";
        return false;
    }

    bool parse_primary(std::vector<FormulaInstr>& out, int depth) {
        const Token& t = peek();
        if (t.kind == TokKind::Number) {
            const std::int64_t val = advance().num_milli;
            out.push_back(FormulaInstr{FormulaOp::PushLiteral, 0, val});
            return true;
        }
        if (t.kind == TokKind::VarRef) {
            const std::string text = advance().text;
            const std::uint32_t idx = intern_ref(ValueRefKind::Variable, text);
            out.push_back(FormulaInstr{FormulaOp::LoadRef, idx, 0});
            return true;
        }
        if (t.kind == TokKind::ExportRef) {
            const std::string text = advance().text;
            const std::uint32_t idx = intern_ref(ValueRefKind::Export, text);
            out.push_back(FormulaInstr{FormulaOp::LoadRef, idx, 0});
            return true;
        }
        if (t.kind == TokKind::Ident) {
            const std::string name = advance().text;
            if (match(TokKind::LParen)) {
                return parse_call(name, out, depth + 1);
            }
            const std::string low = to_lower_ascii(name);
            if (low == "true" || low == "yes") {
                out.push_back(FormulaInstr{FormulaOp::PushLiteral, 0, kFixedScale});
                return true;
            }
            if (low == "false" || low == "no") {
                out.push_back(FormulaInstr{FormulaOp::PushLiteral, 0, 0});
                return true;
            }
            const auto it = locals_.find(low);
            if (it != locals_.end()) {
                out.push_back(FormulaInstr{FormulaOp::LoadLocal, it->second, 0});
                return true;
            }
            err_ = "unknown identifier '" + name + "' (use var:" + name + " for script variables)";
            return false;
        }
        if (match(TokKind::LParen)) {
            if (!parse_expr(out, depth + 1, false)) return false;
            if (!match(TokKind::RParen)) {
                err_ = "missing closing ')'";
                return false;
            }
            return true;
        }

        err_ = "unexpected token '" + t.text + "' at position " + std::to_string(t.pos);
        return false;
    }
};

inline bool execute_bytecode(const std::vector<FormulaInstr>& code,
                             const std::vector<ValueRef>& refs,
                             const FormulaResolver& resolver,
                             const std::vector<std::int64_t>& locals,
                             std::int64_t& out_val,
                             bool& out_div_zero) {
    constexpr std::size_t kMaxStack = 128;
    std::array<std::int64_t, kMaxStack> stack{};
    std::size_t sp = 0;

    auto push = [&](std::int64_t v) -> bool {
        if (sp >= kMaxStack) return false;
        stack[sp++] = v;
        return true;
    };
    auto pop = [&](std::int64_t& v) -> bool {
        if (sp == 0) return false;
        v = stack[--sp];
        return true;
    };

    std::size_t ip = 0;
    std::size_t steps = 0;
    constexpr std::size_t kMaxSteps = 4096;

    while (ip < code.size()) {
        if (++steps > kMaxSteps) return false;
        const FormulaInstr& ins = code[ip++];
        switch (ins.op) {
        case FormulaOp::PushLiteral:
            if (!push(ins.literal)) return false;
            break;
        case FormulaOp::LoadRef: {
            std::int64_t v = 0;
            if (ins.arg < refs.size() && resolver.read) {
                if (const auto opt = resolver.read(refs[ins.arg])) v = *opt;
            }
            if (!push(v)) return false;
            break;
        }
        case FormulaOp::ExistsRef: {
            bool ex = false;
            if (ins.arg < refs.size()) {
                if (resolver.exists) ex = resolver.exists(refs[ins.arg]);
                else if (resolver.read) ex = resolver.read(refs[ins.arg]).has_value();
            }
            if (!push(ex ? kFixedScale : 0)) return false;
            break;
        }
        case FormulaOp::LoadLocal: {
            const std::int64_t v = (ins.arg < locals.size()) ? locals[ins.arg] : 0;
            if (!push(v)) return false;
            break;
        }
        case FormulaOp::Neg: {
            std::int64_t a = 0;
            if (!pop(a)) return false;
            if (!push(sat_sub_i64(0, a))) return false;
            break;
        }
        case FormulaOp::Not: {
            std::int64_t a = 0;
            if (!pop(a)) return false;
            if (!push(a == 0 ? kFixedScale : 0)) return false;
            break;
        }
        case FormulaOp::Add: {
            std::int64_t b = 0, a = 0;
            if (!pop(b) || !pop(a)) return false;
            if (!push(sat_add_i64(a, b))) return false;
            break;
        }
        case FormulaOp::Sub: {
            std::int64_t b = 0, a = 0;
            if (!pop(b) || !pop(a)) return false;
            if (!push(sat_sub_i64(a, b))) return false;
            break;
        }
        case FormulaOp::Mul: {
            std::int64_t b = 0, a = 0;
            if (!pop(b) || !pop(a)) return false;
            if (!push(mul_div_i64(a, b, kFixedScale))) return false;
            break;
        }
        case FormulaOp::Div: {
            std::int64_t b = 0, a = 0;
            if (!pop(b) || !pop(a)) return false;
            if (b == 0) {
                out_div_zero = true;
                if (!push(0)) return false;
            } else {
                if (!push(mul_div_i64(a, kFixedScale, b))) return false;
            }
            break;
        }
        case FormulaOp::Mod: {
            std::int64_t b = 0, a = 0;
            if (!pop(b) || !pop(a)) return false;
            if (b == 0) {
                out_div_zero = true;
                if (!push(0)) return false;
            } else {
                if (!push(a % b)) return false;
            }
            break;
        }
        case FormulaOp::Eq: {
            std::int64_t b = 0, a = 0;
            if (!pop(b) || !pop(a)) return false;
            if (!push(a == b ? kFixedScale : 0)) return false;
            break;
        }
        case FormulaOp::Ne: {
            std::int64_t b = 0, a = 0;
            if (!pop(b) || !pop(a)) return false;
            if (!push(a != b ? kFixedScale : 0)) return false;
            break;
        }
        case FormulaOp::Lt: {
            std::int64_t b = 0, a = 0;
            if (!pop(b) || !pop(a)) return false;
            if (!push(a < b ? kFixedScale : 0)) return false;
            break;
        }
        case FormulaOp::Le: {
            std::int64_t b = 0, a = 0;
            if (!pop(b) || !pop(a)) return false;
            if (!push(a <= b ? kFixedScale : 0)) return false;
            break;
        }
        case FormulaOp::Gt: {
            std::int64_t b = 0, a = 0;
            if (!pop(b) || !pop(a)) return false;
            if (!push(a > b ? kFixedScale : 0)) return false;
            break;
        }
        case FormulaOp::Ge: {
            std::int64_t b = 0, a = 0;
            if (!pop(b) || !pop(a)) return false;
            if (!push(a >= b ? kFixedScale : 0)) return false;
            break;
        }
        case FormulaOp::Floor: {
            std::int64_t a = 0;
            if (!pop(a)) return false;
            if (!push(apply_round_milli(a, RoundMode::Floor))) return false;
            break;
        }
        case FormulaOp::Ceil: {
            std::int64_t a = 0;
            if (!pop(a)) return false;
            if (!push(apply_round_milli(a, RoundMode::Ceil))) return false;
            break;
        }
        case FormulaOp::Round: {
            std::int64_t a = 0;
            if (!pop(a)) return false;
            if (!push(apply_round_milli(a, RoundMode::Nearest))) return false;
            break;
        }
        case FormulaOp::Trunc: {
            std::int64_t a = 0;
            if (!pop(a)) return false;
            if (!push(apply_round_milli(a, RoundMode::Trunc))) return false;
            break;
        }
        case FormulaOp::Abs: {
            std::int64_t a = 0;
            if (!pop(a)) return false;
            const std::int64_t r = (a == std::numeric_limits<std::int64_t>::min())
                ? std::numeric_limits<std::int64_t>::max()
                : (a < 0 ? -a : a);
            if (!push(r)) return false;
            break;
        }
        case FormulaOp::Min: {
            std::int64_t b = 0, a = 0;
            if (!pop(b) || !pop(a)) return false;
            if (!push(a < b ? a : b)) return false;
            break;
        }
        case FormulaOp::Max: {
            std::int64_t b = 0, a = 0;
            if (!pop(b) || !pop(a)) return false;
            if (!push(a > b ? a : b)) return false;
            break;
        }
        case FormulaOp::Clamp: {
            std::int64_t hi = 0, lo = 0, x = 0;
            if (!pop(hi) || !pop(lo) || !pop(x)) return false;
            if (lo > hi) std::swap(lo, hi);
            if (x < lo) x = lo;
            if (x > hi) x = hi;
            if (!push(x)) return false;
            break;
        }
        case FormulaOp::Jump:
            ip = ins.arg;
            break;
        case FormulaOp::JumpIfFalse: {
            std::int64_t cond = 0;
            if (!pop(cond)) return false;
            if (cond == 0) ip = ins.arg;
            break;
        }
        case FormulaOp::JumpIfFalsePeek:
            if (sp == 0) return false;
            if (stack[sp - 1] == 0) ip = ins.arg;
            break;
        case FormulaOp::JumpIfTruePeek:
            if (sp == 0) return false;
            if (stack[sp - 1] != 0) ip = ins.arg;
            break;
        case FormulaOp::ToBool:
            if (sp == 0) return false;
            stack[sp - 1] = (stack[sp - 1] != 0) ? kFixedScale : 0;
            break;
        case FormulaOp::Pop: {
            std::int64_t dummy = 0;
            if (!pop(dummy)) return false;
            break;
        }
        }
    }

    if (sp != 1) return false;
    out_val = stack[0];
    return true;
}

}  // namespace detail

inline bool compile_formula(std::string_view expr,
                            const std::unordered_map<std::string, std::uint32_t>& local_slots,
                            FormulaProgram& out,
                            std::string& err) {
    out = FormulaProgram{};
    std::vector<detail::Token> tokens;
    if (!detail::tokenize_formula(expr, tokens, err)) return false;
    detail::FormulaCompiler compiler(tokens, local_slots, out, err);
    return compiler.compile();
}

inline bool compile_formula(std::string_view expr, FormulaProgram& out, std::string& err) {
    static const std::unordered_map<std::string, std::uint32_t> kEmptyLocals;
    return compile_formula(expr, kEmptyLocals, out, err);
}

inline FormulaEvalResult evaluate_formula(const FormulaProgram& prog,
                                          const FormulaResolver& resolver,
                                          const std::vector<std::int64_t>& locals = {},
                                          bool compute_compare_parts = false) {
    FormulaEvalResult res;
    if (prog.empty()) {
        res.ok = false;
        return res;
    }
    if (compute_compare_parts && prog.top_compare != CompareOp::None &&
        !prog.top_lhs_code.empty() && !prog.top_rhs_code.empty()) {
        std::int64_t lhs = 0, rhs = 0;
        const bool ok_l = detail::execute_bytecode(prog.top_lhs_code, prog.refs, resolver, locals, lhs, res.div_by_zero);
        const bool ok_r = detail::execute_bytecode(prog.top_rhs_code, prog.refs, resolver, locals, rhs, res.div_by_zero);
        if (ok_l && ok_r) {
            res.has_compare_parts = true;
            res.lhs_milli = lhs;
            res.rhs_milli = rhs;
            bool cmp = false;
            switch (prog.top_compare) {
            case CompareOp::Eq: cmp = (lhs == rhs); break;
            case CompareOp::Ne: cmp = (lhs != rhs); break;
            case CompareOp::Lt: cmp = (lhs < rhs); break;
            case CompareOp::Le: cmp = (lhs <= rhs); break;
            case CompareOp::Gt: cmp = (lhs > rhs); break;
            case CompareOp::Ge: cmp = (lhs >= rhs); break;
            case CompareOp::None: cmp = false; break;
            }
            res.value_milli = cmp ? kFixedScale : 0;
            res.ok = true;
            return res;
        }
    }
    res.ok = detail::execute_bytecode(prog.code, prog.refs, resolver, locals, res.value_milli, res.div_by_zero);
    return res;
}

}  // namespace edg_script
