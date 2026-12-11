#pragma once

// Broker settlement-detail statements and custody valuation reports.
//
// Settlement detail files vary by broker: comma or tab separated, English or
// Chinese headers, split fee columns or one `fee` column, side as buy/sell or a
// signed quantity. The loader maps headers once, parses prices to 1e-4 fixed
// point and money to cents, keeps the rows, and folds per-symbol totals. The
// reconciliation compares those totals with the clearing report by instrument:
// net quantity, traded fees, and turnover.
//
// Custody valuation reports carry a summary (net asset, shares, unit NAV) and
// optional per-asset lines. The loader accepts `key = value` lines and CSV rows
// with a header; custody reconciliation checks net asset, unit NAV, shares, and
// per-instrument quantity against the clearing snapshot.

#include "pitlane/clear/clearing.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

namespace pitlane {

inline constexpr int kStmtDetailMaxRows = 1024;
inline constexpr int kStmtDetailMaxSymbols = 128;
inline constexpr int kCustodyMaxAssets = 64;

namespace stmt_detail {

inline void trim(char* s) noexcept {
    if (!s) return;
    char* b = s;
    while (*b == ' ' || *b == '\t' || *b == '\r' || *b == '\n') ++b;
    if (b != s) std::memmove(s, b, std::strlen(b) + 1);
    std::size_t n = std::strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
}

inline void lower(char* out, int cap, const char* in) noexcept {
    if (!out || cap <= 0) return;
    int i = 0;
    for (; in && in[i] && i < cap - 1; ++i) {
        char c = in[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        out[i] = c;
    }
    out[i] = 0;
}

inline int64_t pow10(int n) noexcept {
    int64_t v = 1;
    for (int i = 0; i < n && i < 12; ++i) v *= 10;
    return v;
}

// Parses a decimal string into fixed point with `digits` fractional digits.
// Accepts leading sign, thousands separators, and extra digits (rounded half
// away from zero). Returns 0 on an empty or non-numeric token.
inline int64_t parse_fixed(const char* s, int digits) noexcept {
    if (!s) return 0;
    while (*s == ' ' || *s == '\t') ++s;
    bool neg = false;
    if (*s == '+' || *s == '-') {
        neg = *s == '-';
        ++s;
    }
    int64_t ip = 0;
    int idig = 0;
    while (*s) {
        if (*s == ',') {
            ++s;
            continue;
        }
        if (*s < '0' || *s > '9') break;
        if (idig < 17) ip = ip * 10 + (*s - '0');
        ++idig;
        ++s;
    }
    int64_t frac = 0;
    int fdig = 0;
    int round_digit = 0;
    if (*s == '.') {
        ++s;
        while (*s >= '0' && *s <= '9') {
            if (fdig < digits) {
                frac = frac * 10 + (*s - '0');
                ++fdig;
            } else if (fdig == digits) {
                round_digit = *s - '0';
                ++fdig;
            }
            ++s;
        }
    }
    while (fdig < digits) {
        frac *= 10;
        ++fdig;
    }
    int64_t v = ip * pow10(digits) + frac;
    if (round_digit >= 5) ++v;
    return neg ? -v : v;
}

inline int split_csv(char* line, char** out, int cap) noexcept {
    if (!line || !out || cap <= 0) return 0;
    std::size_t len = std::strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
    char sep = ',';
    if (std::strchr(line, '\t') && !std::strchr(line, ',')) sep = '\t';
    int n = 0;
    char* w = line;
    char* cell = line;
    bool in_quote = false;
    for (char* r = line;; ++r) {
        const char c = *r;
        if (in_quote) {
            if (c == '"') {
                if (r[1] == '"') {
                    *w++ = '"';
                    ++r;
                } else {
                    in_quote = false;
                }
            } else if (c == 0) {
                break;
            } else {
                *w++ = c;
            }
            continue;
        }
        if (c == '"') {
            in_quote = true;
            continue;
        }
        if (c == sep || c == 0) {
            *w = 0;
            if (n < cap) out[n++] = cell;
            ++w;
            cell = w;
            if (c == 0) break;
            continue;
        }
        *w++ = c;
    }
    return n;
}

inline int col_match(char* const* cells, int nc, std::initializer_list<const char*> names) noexcept {
    for (int c = 0; c < nc; ++c) {
        char norm[64]{};
        lower(norm, sizeof norm, cells[c]);
        trim(norm);
        for (const char* want : names) {
            char wn[64]{};
            lower(wn, sizeof wn, want);
            if (std::strcmp(norm, wn) == 0) return c;
        }
    }
    return -1;
}

inline uint8_t parse_side(const char* s) noexcept {
    if (!s) return 0;
    char low[24]{};
    lower(low, sizeof low, s);
    trim(low);
    if (std::strcmp(low, "buy") == 0 || std::strcmp(low, "b") == 0 || std::strcmp(low, "1") == 0 ||
        std::strcmp(low, "long") == 0 || std::strcmp(low, "买入") == 0 || std::strcmp(low, "买") == 0)
        return 1;
    if (std::strcmp(low, "sell") == 0 || std::strcmp(low, "s") == 0 || std::strcmp(low, "2") == 0 ||
        std::strcmp(low, "short") == 0 || std::strcmp(low, "卖出") == 0 || std::strcmp(low, "卖") == 0)
        return 2;
    return 0;
}

inline int64_t abs64(int64_t v) noexcept { return v < 0 ? -v : v; }

}  // namespace stmt_detail

struct StmtDetailRow {
    char acct[24]{};
    char trader[24]{};
    char product[24]{};
    char strategy[24]{};
    char symbol[32]{};
    char date[16]{};
    uint32_t name{0};
    uint8_t side{0};  // 1 buy, 2 sell
    int64_t qty{0};
    int64_t price{0};      // 1e-4
    int64_t amount{0};     // cents
    int64_t commission{0}; // cents
    int64_t stamp{0};      // cents
    int64_t transfer{0};   // cents
    int64_t other_fee{0};  // cents
    int64_t fee{0};        // extra total-fee column, cents
};

struct StmtSymbolAgg {
    char symbol[32]{};
    char acct[24]{};
    char trader[24]{};
    char product[24]{};
    char strategy[24]{};
    uint32_t name{0};
    int rows{0};
    int64_t buy_qty{0};
    int64_t sell_qty{0};
    int64_t net_qty{0};
    int64_t buy_amount{0};
    int64_t sell_amount{0};
    int64_t commission{0};
    int64_t stamp{0};
    int64_t transfer{0};
    int64_t other_fee{0};
    int64_t fee{0};
    int64_t total_fee() const noexcept {
        return commission + stamp + transfer + other_fee + fee;
    }
    int64_t amount() const noexcept { return buy_amount + sell_amount; }
};

struct StmtDetailSummary {
    int rows{0};
    int symbols{0};
    int buy_rows{0};
    int sell_rows{0};
    int bad_rows{0};
    int64_t buy_qty{0};
    int64_t sell_qty{0};
    int64_t net_qty{0};
    int64_t amount{0};
    int64_t commission{0};
    int64_t stamp{0};
    int64_t transfer{0};
    int64_t other_fee{0};
    int64_t fee{0};
    int64_t total_fee() const noexcept { return commission + stamp + transfer + other_fee + fee; }
};

class StmtDetailBook {
public:
    void clear() noexcept {
        n_rows_ = 0;
        n_sym_ = 0;
        loaded_ = false;
        for (int i = 0; i < 16; ++i) cols_[i] = -1;
    }

    bool load(const char* path) noexcept {
        clear();
        if (!path || !path[0]) return false;
        std::FILE* f = std::fopen(path, "r");
        if (!f) return false;
        char line[2048];
        bool have_header = false;
        bool positional = false;
        while (std::fgets(line, sizeof line, f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (!*p || *p == '\n' || *p == '\r') continue;
            if (*p == '#') continue;
            if (!have_header) {
                char buf[2048];
                std::snprintf(buf, sizeof buf, "%s", p);
                char* cells[64]{};
                const int nc = stmt_detail::split_csv(buf, cells, 64);
                bool numeric = nc > 0;
                for (int c = 0; c < nc && numeric; ++c) {
                    stmt_detail::trim(cells[c]);
                    if (!cells[c][0]) continue;
                    char* e = nullptr;
                    (void)std::strtod(cells[c], &e);
                    if (e == cells[c] || *e != 0) numeric = false;
                }
                have_header = true;
                if (numeric) {
                    positional = true;
                } else {
                    cols_[kSymbol] = stmt_detail::col_match(cells, nc, {"symbol", "code", "stock_code", "证券代码",
                                                                        "合约", "标的", "标的代码"});
                    cols_[kName] = stmt_detail::col_match(cells, nc, {"name", "name_id", "instrument",
                                                                      "instrument_id", "合约号", "品种号"});
                    cols_[kSide] = stmt_detail::col_match(cells, nc, {"side", "direction", "bs", "买卖方向",
                                                                      "方向", "买卖"});
                    cols_[kQty] = stmt_detail::col_match(cells, nc, {"qty", "quantity", "volume", "数量",
                                                                     "成交数量", "持仓数量"});
                    cols_[kPrice] = stmt_detail::col_match(cells, nc, {"price", "px", "成交价", "价格", "成交均价"});
                    cols_[kAmount] = stmt_detail::col_match(cells, nc, {"amount", "turnover", "成交金额", "金额"});
                    cols_[kCommission] = stmt_detail::col_match(cells, nc, {"commission", "comm", "手续费", "佣金"});
                    cols_[kStamp] = stmt_detail::col_match(cells, nc, {"stamp", "stamp_duty", "印花税"});
                    cols_[kTransfer] = stmt_detail::col_match(cells, nc, {"transfer", "transfer_fee", "过户费"});
                    cols_[kOther] = stmt_detail::col_match(cells, nc, {"other_fee", "other", "其他费", "其他费用"});
                    cols_[kFee] = stmt_detail::col_match(cells, nc, {"fee", "fees", "费用", "总费用"});
                    cols_[kAcct] = stmt_detail::col_match(cells, nc, {"acct", "account", "account_id", "资金账号",
                                                                      "账号"});
                    cols_[kTrader] = stmt_detail::col_match(cells, nc, {"trader", "trader_id", "交易员"});
                    cols_[kProduct] = stmt_detail::col_match(cells, nc, {"product", "product_id", "产品"});
                    cols_[kStrategy] = stmt_detail::col_match(cells, nc, {"strategy", "strategy_id", "策略"});
                    cols_[kDate] = stmt_detail::col_match(cells, nc, {"date", "trade_date", "成交日期", "日期"});
                    if (cols_[kSymbol] < 0 && cols_[kName] < 0) {
                        positional = true;
                    }
                    if (cols_[kQty] < 0) {
                        std::fclose(f);
                        return false;
                    }
                    continue;
                }
                positional = true;
            }
            if (!parse_row_line(p, positional)) continue;
        }
        std::fclose(f);
        rebuild();
        loaded_ = n_rows_ > 0;
        return loaded_;
    }

    bool loaded() const noexcept { return loaded_; }
    int rows() const noexcept { return n_rows_; }
    const StmtDetailRow& row(int i) const noexcept { return rows_[i < 0 ? 0 : (i >= n_rows_ ? n_rows_ - 1 : i)]; }
    int symbols() const noexcept { return n_sym_; }
    const StmtSymbolAgg& symbol(int i) const noexcept {
        return syms_[i < 0 ? 0 : (i >= n_sym_ ? n_sym_ - 1 : i)];
    }

    const StmtSymbolAgg* find_symbol(const char* s) const noexcept {
        if (!s || !s[0]) return nullptr;
        for (int i = 0; i < n_sym_; ++i) {
            if (std::strcmp(syms_[i].symbol, s) == 0) return &syms_[i];
        }
        return nullptr;
    }

    const StmtSymbolAgg* find_name(uint32_t name) const noexcept {
        if (name == 0) return nullptr;
        for (int i = 0; i < n_sym_; ++i) {
            if (syms_[i].name == name) return &syms_[i];
        }
        return nullptr;
    }

    StmtSymbolAgg* find_name_mut(uint32_t name) noexcept {
        if (name == 0) return nullptr;
        for (int i = 0; i < n_sym_; ++i) {
            if (syms_[i].name == name) return &syms_[i];
        }
        return nullptr;
    }

    // Calls `resolve(symbol, ctx)` for every row whose numeric name is still 0
    // and assigns the returned id. Returns how many rows were resolved.
    template <typename Fn>
    int resolve_names(Fn resolve) noexcept {
        int changed = 0;
        for (int i = 0; i < n_rows_; ++i) {
            if (rows_[i].name != 0) continue;
            const uint32_t id = resolve(rows_[i].symbol);
            if (id != 0) {
                rows_[i].name = id;
                ++changed;
            }
        }
        if (changed) rebuild();
        return changed;
    }

    StmtDetailSummary summary() const noexcept {
        StmtDetailSummary s{};
        s.rows = n_rows_;
        s.symbols = n_sym_;
        for (int i = 0; i < n_rows_; ++i) {
            const StmtDetailRow& r = rows_[i];
            if (r.side == 1) {
                ++s.buy_rows;
                s.buy_qty += r.qty;
            } else if (r.side == 2) {
                ++s.sell_rows;
                s.sell_qty += r.qty;
            }
            s.net_qty += r.side == 1 ? r.qty : (r.side == 2 ? -r.qty : 0);
            s.amount += r.amount;
            s.commission += r.commission;
            s.stamp += r.stamp;
            s.transfer += r.transfer;
            s.other_fee += r.other_fee;
            s.fee += r.fee;
        }
        return s;
    }

private:
    enum Col {
        kSymbol = 0,
        kName,
        kSide,
        kQty,
        kPrice,
        kAmount,
        kCommission,
        kStamp,
        kTransfer,
        kOther,
        kFee,
        kAcct,
        kTrader,
        kProduct,
        kStrategy,
        kDate,
        kColCount
    };

    bool parse_row_line(const char* line, bool positional) noexcept {
        if (n_rows_ >= kStmtDetailMaxRows) return true;
        char buf[2048];
        std::snprintf(buf, sizeof buf, "%s", line);
        char* cells[64]{};
        const int nc = stmt_detail::split_csv(buf, cells, 64);
        if (nc <= 0) return false;
        for (int c = 0; c < nc; ++c) stmt_detail::trim(cells[c]);
        auto cell = [&](int col) -> const char* {
            return col >= 0 && col < nc ? cells[col] : "";
        };
        StmtDetailRow r{};
        if (positional) {
            r.symbol[0] = 0;
            if (nc > 0) std::snprintf(r.symbol, sizeof r.symbol, "%s", cells[0]);
            if (nc > 1) r.side = stmt_detail::parse_side(cells[1]);
            r.qty = nc > 2 ? std::strtoll(cells[2], nullptr, 10) : 0;
            r.price = nc > 3 ? stmt_detail::parse_fixed(cells[3], 4) : 0;
            r.amount = nc > 4 ? stmt_detail::parse_fixed(cells[4], 2) : 0;
            r.commission = nc > 5 ? stmt_detail::parse_fixed(cells[5], 2) : 0;
            r.stamp = nc > 6 ? stmt_detail::parse_fixed(cells[6], 2) : 0;
            r.transfer = nc > 7 ? stmt_detail::parse_fixed(cells[7], 2) : 0;
            r.other_fee = nc > 8 ? stmt_detail::parse_fixed(cells[8], 2) : 0;
            r.fee = nc > 9 ? stmt_detail::parse_fixed(cells[9], 2) : 0;
        } else {
            std::snprintf(r.symbol, sizeof r.symbol, "%s", cell(cols_[kSymbol]));
            std::snprintf(r.acct, sizeof r.acct, "%s", cell(cols_[kAcct]));
            std::snprintf(r.trader, sizeof r.trader, "%s", cell(cols_[kTrader]));
            std::snprintf(r.product, sizeof r.product, "%s", cell(cols_[kProduct]));
            std::snprintf(r.strategy, sizeof r.strategy, "%s", cell(cols_[kStrategy]));
            std::snprintf(r.date, sizeof r.date, "%s", cell(cols_[kDate]));
            r.side = stmt_detail::parse_side(cell(cols_[kSide]));
            r.qty = std::strtoll(cell(cols_[kQty]), nullptr, 10);
            r.price = stmt_detail::parse_fixed(cell(cols_[kPrice]), 4);
            r.amount = stmt_detail::parse_fixed(cell(cols_[kAmount]), 2);
            r.commission = stmt_detail::parse_fixed(cell(cols_[kCommission]), 2);
            r.stamp = stmt_detail::parse_fixed(cell(cols_[kStamp]), 2);
            r.transfer = stmt_detail::parse_fixed(cell(cols_[kTransfer]), 2);
            r.other_fee = stmt_detail::parse_fixed(cell(cols_[kOther]), 2);
            r.fee = stmt_detail::parse_fixed(cell(cols_[kFee]), 2);
            const char* nm = cell(cols_[kName]);
            if (nm[0]) {
                const long id = std::strtol(nm, nullptr, 10);
                if (id > 0) r.name = static_cast<uint32_t>(id);
            }
            if (!r.symbol[0] && r.name) std::snprintf(r.symbol, sizeof r.symbol, "%u", r.name);
        }
        if (!r.symbol[0] && !r.name) return false;
        if (r.side == 0) {
            if (r.qty < 0) {
                r.side = 2;
                r.qty = -r.qty;
            } else {
                r.side = 1;
            }
        }
        if (r.side == 2 && r.qty > 0) {
            // Side column and signed qty agree when qty is already positive.
            r.qty = stmt_detail::abs64(r.qty);
        }
        if (r.qty < 0) r.qty = -r.qty;
        if (r.name == 0) {
            bool digits = r.symbol[0] != 0;
            for (int i = 0; r.symbol[i]; ++i) {
                if (r.symbol[i] < '0' || r.symbol[i] > '9') {
                    digits = false;
                    break;
                }
            }
            if (digits) {
                const unsigned long id = std::strtoul(r.symbol, nullptr, 10);
                if (id > 0 && id <= 0xffffffffull) r.name = static_cast<uint32_t>(id);
            }
        }
        if (r.amount == 0 && r.qty > 0 && r.price > 0) {
            // Amount in cents: px is 1e-4 and qty is whole units; px * qty / 100
            // gives cents when the instrument multiplier is 1.
            const int64_t raw = r.price * r.qty;
            r.amount = raw >= 0 ? (raw + 50) / 100 : 0;
        }
        rows_[n_rows_++] = r;
        return true;
    }

    void rebuild() noexcept {
        n_sym_ = 0;
        for (int i = 0; i < n_rows_; ++i) {
            const StmtDetailRow& r = rows_[i];
            StmtSymbolAgg* a = nullptr;
            for (int k = 0; k < n_sym_; ++k) {
                if (std::strcmp(syms_[k].symbol, r.symbol) == 0) {
                    a = &syms_[k];
                    break;
                }
            }
            if (!a) {
                if (n_sym_ >= kStmtDetailMaxSymbols) continue;
                a = &syms_[n_sym_++];
                *a = StmtSymbolAgg{};
                std::snprintf(a->symbol, sizeof a->symbol, "%s", r.symbol);
                std::snprintf(a->acct, sizeof a->acct, "%s", r.acct);
                std::snprintf(a->trader, sizeof a->trader, "%s", r.trader);
                std::snprintf(a->product, sizeof a->product, "%s", r.product);
                std::snprintf(a->strategy, sizeof a->strategy, "%s", r.strategy);
            }
            if (a->name == 0) a->name = r.name;
            ++a->rows;
            if (r.side == 1) {
                a->buy_qty += r.qty;
                a->buy_amount += stmt_detail::abs64(r.amount);
            } else if (r.side == 2) {
                a->sell_qty += r.qty;
                a->sell_amount += stmt_detail::abs64(r.amount);
            }
            a->net_qty = a->buy_qty - a->sell_qty;
            a->commission += r.commission;
            a->stamp += r.stamp;
            a->transfer += r.transfer;
            a->other_fee += r.other_fee;
            a->fee += r.fee;
        }
    }

    StmtDetailRow rows_[kStmtDetailMaxRows]{};
    StmtSymbolAgg syms_[kStmtDetailMaxSymbols]{};
    int n_rows_{0};
    int n_sym_{0};
    int cols_[16]{};
    bool loaded_{false};
};

// ---- detail reconciliation ---------------------------------------------------

struct DetailReconLine {
    char symbol[32]{};
    uint32_t name{0};
    uint8_t present{0};  // bit0 clearing, bit1 statement
    int64_t clr_qty{0};
    int64_t stmt_qty{0};
    int64_t dqty{0};
    int64_t clr_fee{0};       // cents
    int64_t stmt_fee{0};      // cents
    int64_t dfee{0};          // cents
    int64_t clr_amount{0};    // cents (clearing turnover)
    int64_t stmt_amount{0};   // cents
    int64_t damount{0};       // cents
    bool qty_bad{false};
    bool fee_bad{false};
    bool amount_bad{false};
};

struct DetailReconOut {
    int count{0};
    int checked{0};
    int qty_breaks{0};
    int fee_breaks{0};
    int amount_breaks{0};
    DetailReconLine line[kStmtDetailMaxSymbols]{};
};

// Compares clearing positions/fees/turnover with a statement. Tolerances are
// inclusive and expressed in the unit of the column: shares for qty, cents for
// money. Missing rows are reported with the presence bit unset, never as zero.
inline bool recon_detail(const ClearingReport& rep, const StmtDetailBook& book, int64_t qty_tol,
                         int64_t fee_tol_cents, int64_t amount_tol_cents, DetailReconOut& out) noexcept {
    out = DetailReconOut{};
    if (qty_tol < 0) qty_tol = 0;
    if (fee_tol_cents < 0) fee_tol_cents = 0;
    if (amount_tol_cents < 0) amount_tol_cents = 0;
    auto pick = [&out](uint32_t name, const char* sym) -> DetailReconLine* {
        for (int i = 0; i < out.count; ++i) {
            if (name != 0 && out.line[i].name == name) return &out.line[i];
            if (name == 0 && out.line[i].name == 0 && std::strcmp(out.line[i].symbol, sym) == 0)
                return &out.line[i];
        }
        if (out.count >= kStmtDetailMaxSymbols) return nullptr;
        DetailReconLine& l = out.line[out.count++];
        l = DetailReconLine{};
        l.name = name;
        std::snprintf(l.symbol, sizeof l.symbol, "%s", sym ? sym : "");
        return &l;
    };
    for (int i = 0; i < rep.rows; ++i) {
        const ClearingRow& row = rep.row[i];
        DetailReconLine* l = pick(row.name, "");
        if (!l) break;
        l->present |= 1u;
        l->clr_qty = row.long_qty - row.short_qty;
        l->clr_fee = row.fees * 100;
        l->clr_amount = row.turnover * 100;
        ++out.checked;
    }
    for (int i = 0; i < book.symbols(); ++i) {
        const StmtSymbolAgg& a = book.symbol(i);
        DetailReconLine* l = pick(a.name, a.symbol);
        if (!l) break;
        l->present |= 2u;
        if (!l->symbol[0]) std::snprintf(l->symbol, sizeof l->symbol, "%s", a.symbol);
        l->stmt_qty = a.net_qty;
        l->stmt_fee = a.total_fee();
        l->stmt_amount = a.amount();
    }
    for (int i = 0; i < out.count; ++i) {
        DetailReconLine& l = out.line[i];
        if ((l.present & 1u) && (l.present & 2u)) {
            l.dqty = l.clr_qty - l.stmt_qty;
            l.dfee = l.clr_fee - l.stmt_fee;
            l.damount = l.clr_amount - l.stmt_amount;
            if (l.dqty > qty_tol || l.dqty < -qty_tol) l.qty_bad = true;
            if (l.dfee > fee_tol_cents || l.dfee < -fee_tol_cents) l.fee_bad = true;
            if (l.damount > amount_tol_cents || l.damount < -amount_tol_cents) l.amount_bad = true;
        } else {
            l.qty_bad = l.fee_bad = l.amount_bad = true;
        }
        if (l.qty_bad) ++out.qty_breaks;
        if (l.fee_bad) ++out.fee_breaks;
        if (l.amount_bad) ++out.amount_breaks;
    }
    return true;
}

inline bool detail_recon_csv(const DetailReconOut& out, const char* path) noexcept {
    if (!path || !path[0]) return false;
    std::FILE* f = std::fopen(path, "w");
    if (!f) return false;
    std::fprintf(f,
                 "symbol,name,present,clr_qty,stmt_qty,dqty,clr_fee_cents,stmt_fee_cents,dfee_cents,"
                 "clr_amount_cents,stmt_amount_cents,damount_cents,qty_bad,fee_bad,amount_bad\n");
    for (int i = 0; i < out.count; ++i) {
        const DetailReconLine& l = out.line[i];
        std::fprintf(f, "%s,%u,%u,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%d,%d,%d\n", l.symbol,
                     static_cast<unsigned>(l.name), static_cast<unsigned>(l.present),
                     static_cast<long long>(l.clr_qty), static_cast<long long>(l.stmt_qty),
                     static_cast<long long>(l.dqty), static_cast<long long>(l.clr_fee),
                     static_cast<long long>(l.stmt_fee), static_cast<long long>(l.dfee),
                     static_cast<long long>(l.clr_amount), static_cast<long long>(l.stmt_amount),
                     static_cast<long long>(l.damount), l.qty_bad ? 1 : 0, l.fee_bad ? 1 : 0,
                     l.amount_bad ? 1 : 0);
    }
    std::fclose(f);
    return true;
}

// ---- custody valuation report ------------------------------------------------

struct CustodyAsset {
    char symbol[32]{};
    uint32_t name{0};
    int64_t qty{0};
    int64_t price{0};       // 1e-4
    int64_t market_value{0};  // whole currency units
};

struct CustodyReport {
    int32_t date{0};
    char product[48]{};
    int64_t total_asset{0};
    int64_t net_asset{0};
    int64_t shares{0};
    int64_t unit_nav_ppm{0};
    int64_t cash{0};
    int64_t market_value{0};
    int64_t class_a_shares{0};
    int64_t class_b_shares{0};
    int64_t class_a_nav_ppm{0};
    int64_t class_b_nav_ppm{0};
    int assets{0};
    CustodyAsset asset[kCustodyMaxAssets]{};
    bool loaded{false};
};

class CustodyBook {
public:
    bool load(const char* path) noexcept {
        rep_ = CustodyReport{};
        if (!path || !path[0]) return false;
        std::FILE* f = std::fopen(path, "r");
        if (!f) return false;
        char line[1024];
        int map[8];
        for (int i = 0; i < 8; ++i) map[i] = -1;
        bool have_header = false;
        while (std::fgets(line, sizeof line, f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (!*p || *p == '\n' || *p == '\r' || *p == '#') continue;
            // key = value summaries are accepted anywhere in the file.
            char* eq = std::strchr(p, '=');
            char* comma = std::strchr(p, ',');
            char* tab = std::strchr(p, '\t');
            if (eq && (!comma || eq < comma) && (!tab || eq < tab)) {
                *eq = 0;
                char* key = p;
                char* val = eq + 1;
                stmt_detail::trim(key);
                stmt_detail::trim(val);
                apply_kv(key, val);
                continue;
            }
            char buf[1024];
            std::snprintf(buf, sizeof buf, "%s", p);
            char* cells[32]{};
            const int nc = stmt_detail::split_csv(buf, cells, 32);
            if (nc <= 0) continue;
            for (int c = 0; c < nc; ++c) stmt_detail::trim(cells[c]);
            if (!have_header) {
                have_header = true;
                map[kSym] = stmt_detail::col_match(cells, nc, {"symbol", "code", "stock_code", "证券代码", "合约"});
                map[kQty] = stmt_detail::col_match(cells, nc, {"qty", "quantity", "数量", "持仓数量"});
                map[kPrice] = stmt_detail::col_match(cells, nc, {"price", "px", "价格", "市价", "收盘价"});
                map[kMv] = stmt_detail::col_match(cells, nc, {"mv", "market_value", "市值", "市值本币"});
                map[kTotal] = stmt_detail::col_match(cells, nc, {"total_asset", "总资产"});
                map[kNet] = stmt_detail::col_match(cells, nc, {"net_asset", "nav", "净资产"});
                map[kShares] = stmt_detail::col_match(cells, nc, {"shares", "份额", "总份额"});
                map[kNav] = stmt_detail::col_match(cells, nc, {"unit_nav", "单位净值", "累计净值"});
                if (map[kQty] >= 0 && (map[kSym] >= 0 || map[kMv] >= 0)) continue;  // header row
                // Not a header: treat as positional asset row.
                map[kSym] = 0;
                map[kQty] = 1;
                map[kPrice] = 2;
                map[kMv] = 3;
            }
            auto cell = [&](int col) -> const char* { return col >= 0 && col < nc ? cells[col] : ""; };
            const char* sym = cell(map[kSym]);
            const char* qty_s = cell(map[kQty]);
            if (!sym[0] || !qty_s[0]) {
                if (map[kTotal] >= 0) rep_.total_asset = stmt_detail::parse_fixed(cell(map[kTotal]), 0);
                if (map[kNet] >= 0) rep_.net_asset = stmt_detail::parse_fixed(cell(map[kNet]), 0);
                if (map[kShares] >= 0) rep_.shares = stmt_detail::parse_fixed(cell(map[kShares]), 0);
                if (map[kNav] >= 0) rep_.unit_nav_ppm = stmt_detail::parse_fixed(cell(map[kNav]), 6);
                continue;
            }
            if (rep_.assets >= kCustodyMaxAssets) continue;
            CustodyAsset& a = rep_.asset[rep_.assets++];
            a = CustodyAsset{};
            std::snprintf(a.symbol, sizeof a.symbol, "%s", sym);
            a.qty = std::strtoll(qty_s, nullptr, 10);
            a.price = stmt_detail::parse_fixed(cell(map[kPrice]), 4);
            a.market_value = stmt_detail::parse_fixed(cell(map[kMv]), 0);
            if (a.market_value == 0 && a.qty > 0 && a.price > 0) a.market_value = a.qty * a.price / 10000;
            bool digits = sym[0] != 0;
            for (int i = 0; sym[i]; ++i) {
                if (sym[i] < '0' || sym[i] > '9') {
                    digits = false;
                    break;
                }
            }
            if (digits) a.name = static_cast<uint32_t>(std::strtoul(sym, nullptr, 10));
        }
        std::fclose(f);
        if (rep_.market_value == 0) {
            for (int i = 0; i < rep_.assets; ++i) rep_.market_value += rep_.asset[i].market_value;
        }
        if (rep_.total_asset == 0) rep_.total_asset = rep_.cash + rep_.market_value;
        if (rep_.net_asset == 0) rep_.net_asset = rep_.total_asset;
        if (rep_.unit_nav_ppm == 0 && rep_.shares > 0 && rep_.net_asset > 0)
            rep_.unit_nav_ppm = rep_.net_asset * 1000000ll / rep_.shares;
        rep_.loaded = rep_.assets > 0 || rep_.net_asset > 0 || rep_.total_asset > 0 || rep_.unit_nav_ppm > 0;
        return rep_.loaded;
    }

    const CustodyReport& report() const noexcept { return rep_; }
    CustodyReport& report_mut() noexcept { return rep_; }

    template <typename Fn>
    int resolve_names(Fn resolve) noexcept {
        int changed = 0;
        for (int i = 0; i < rep_.assets; ++i) {
            if (rep_.asset[i].name == 0) {
                const uint32_t id = resolve(rep_.asset[i].symbol);
                if (id != 0) {
                    rep_.asset[i].name = id;
                    ++changed;
                }
            }
        }
        return changed;
    }

private:
    enum CustodyCol { kSym = 0, kQty, kPrice, kMv, kTotal, kNet, kShares, kNav };

    void apply_kv(const char* key, const char* val) noexcept {
        char k[64]{};
        stmt_detail::lower(k, sizeof k, key);
        for (char* z = k; *z; ++z) {
            if (*z == ' ' || *z == '\t') *z = '_';
        }
        auto is = [&](const char* a) { return std::strcmp(k, a) == 0; };
        if (is("date") || is("日期")) rep_.date = static_cast<int32_t>(stmt_detail::parse_fixed(val, 0));
        else if (is("product") || is("产品")) std::snprintf(rep_.product, sizeof rep_.product, "%s", val);
        else if (is("total_asset") || is("总资产")) rep_.total_asset = stmt_detail::parse_fixed(val, 0);
        else if (is("net_asset") || is("nav") || is("净资产")) rep_.net_asset = stmt_detail::parse_fixed(val, 0);
        else if (is("shares") || is("份额")) rep_.shares = stmt_detail::parse_fixed(val, 0);
        else if (is("unit_nav") || is("单位净值")) rep_.unit_nav_ppm = stmt_detail::parse_fixed(val, 6);
        else if (is("cash") || is("现金")) rep_.cash = stmt_detail::parse_fixed(val, 0);
        else if (is("market_value") || is("市值")) rep_.market_value = stmt_detail::parse_fixed(val, 0);
        else if (is("class_a_shares") || is("a份额") || is("a类份额"))
            rep_.class_a_shares = stmt_detail::parse_fixed(val, 0);
        else if (is("class_b_shares") || is("b份额") || is("b类份额"))
            rep_.class_b_shares = stmt_detail::parse_fixed(val, 0);
        else if (is("class_a_nav") || is("a单位净值") || is("a类净值"))
            rep_.class_a_nav_ppm = stmt_detail::parse_fixed(val, 6);
        else if (is("class_b_nav") || is("b单位净值") || is("b类净值"))
            rep_.class_b_nav_ppm = stmt_detail::parse_fixed(val, 6);
    }

    CustodyReport rep_{};
};

struct CustodyReconLine {
    uint32_t name{0};
    char symbol[32]{};
    uint8_t present{0};  // bit0 clearing, bit1 custody
    int64_t clr_qty{0};
    int64_t custody_qty{0};
    int64_t dqty{0};
    bool bad{false};
};

struct CustodyReconOut {
    bool loaded{false};
    bool nav_bad{false};
    bool shares_bad{false};
    bool asset_bad{false};
    int64_t c_nav_ppm{0};
    int64_t k_nav_ppm{0};
    int64_t nav_diff_ppm{0};
    int64_t c_equity{0};
    int64_t k_net_asset{0};
    int64_t equity_diff{0};
    int64_t c_shares{0};
    int64_t k_shares{0};
    int64_t shares_diff{0};
    int64_t c_assets{0};
    int64_t k_assets{0};
    int64_t assets_diff{0};
    int count{0};
    int breaks{0};
    CustodyReconLine line[kCustodyMaxAssets]{};
};

inline bool custody_reconcile(const ClearingReport& rep, const CustodyReport& cust, int64_t nav_tol_ppm,
                              int64_t equity_tol, int64_t asset_tol, CustodyReconOut& out) noexcept {
    out = CustodyReconOut{};
    if (!cust.loaded) return false;
    out.loaded = true;
    out.c_nav_ppm = rep.unit_nav;
    out.k_nav_ppm = cust.unit_nav_ppm;
    out.nav_diff_ppm = out.c_nav_ppm - out.k_nav_ppm;
    const int64_t ad = out.nav_diff_ppm < 0 ? -out.nav_diff_ppm : out.nav_diff_ppm;
    out.nav_bad = ad > nav_tol_ppm;
    out.c_equity = rep.equity;
    out.k_net_asset = cust.net_asset > 0 ? cust.net_asset : cust.total_asset;
    out.equity_diff = out.c_equity - out.k_net_asset;
    const int64_t ed = out.equity_diff < 0 ? -out.equity_diff : out.equity_diff;
    if (ed > equity_tol) out.nav_bad = true;
    out.c_shares = rep.shares;
    out.k_shares = cust.shares;
    out.shares_diff = out.c_shares - out.k_shares;
    const int64_t sd = out.shares_diff < 0 ? -out.shares_diff : out.shares_diff;
    out.shares_bad = cust.shares > 0 && sd > asset_tol;
    out.c_assets = rep.equity;
    out.k_assets = cust.total_asset;
    out.assets_diff = out.c_assets - out.k_assets;

    auto pick = [&out](uint32_t name, const char* sym) -> CustodyReconLine* {
        for (int i = 0; i < out.count; ++i) {
            if (name != 0 && out.line[i].name == name) return &out.line[i];
            if (name == 0 && std::strcmp(out.line[i].symbol, sym ? sym : "") == 0) return &out.line[i];
        }
        if (out.count >= kCustodyMaxAssets) return nullptr;
        CustodyReconLine& l = out.line[out.count++];
        l = CustodyReconLine{};
        l.name = name;
        std::snprintf(l.symbol, sizeof l.symbol, "%s", sym ? sym : "");
        return &l;
    };
    for (int i = 0; i < rep.rows; ++i) {
        const ClearingRow& row = rep.row[i];
        CustodyReconLine* l = pick(row.name, "");
        if (!l) break;
        l->present |= 1u;
        l->clr_qty = row.long_qty - row.short_qty;
    }
    for (int i = 0; i < cust.assets; ++i) {
        const CustodyAsset& a = cust.asset[i];
        CustodyReconLine* l = pick(a.name, a.symbol);
        if (!l) break;
        l->present |= 2u;
        if (!l->symbol[0]) std::snprintf(l->symbol, sizeof l->symbol, "%s", a.symbol);
        l->custody_qty = a.qty;
    }
    for (int i = 0; i < out.count; ++i) {
        CustodyReconLine& l = out.line[i];
        if ((l.present & 3u) != 3u) {
            l.bad = true;
        } else {
            l.dqty = l.clr_qty - l.custody_qty;
            const int64_t d = l.dqty < 0 ? -l.dqty : l.dqty;
            l.bad = d > asset_tol;
        }
        if (l.bad) {
            out.asset_bad = true;
            ++out.breaks;
        }
    }
    return true;
}

}  // namespace pitlane
