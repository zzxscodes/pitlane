#pragma once

#include "pitlane/desk/types.hpp"

#include <cstdint>

namespace pitlane {

enum class Product : int8_t {
    Unknown = -1,
    Stock = 0,
    Future = 1,
    Bond = 2,
    Option = 3,
    Fund = 4,
    Tech = 5,
    Index = 6,
    Repo = 7
};

enum class BookDir : int8_t { Long = 0, Short = 1 };

// Price condition. Limit needs a price; Market, OppBest (对方最优), and
// OwnBest (本方最优) let the venue or the paper book pick one.
enum class PxMode : int8_t { Unknown = -1, Limit = 0, Market = 1, OppBest = 2, OwnBest = 3 };

enum class CloseStyle : int8_t { Plain = 0, SplitYday = 1 };

struct GateForm {
    char symbol[32]{};
    // 0 buy, 1 sell, 2 margin buy, 3 short sell, 4 sell-to-repay, 5 buy-to-cover,
    // 6 subscribe, 7 redeem, 8 cash repay, 9 return stock, 10 odd-lot transfer,
    // 11 collateral in, 12 collateral out, 13 lock, 14 unlock, 17 split, 18 merge.
    int wire_side{-1};
    uint8_t side{0};    // used when wire_side < 0: 1 buy, 2 sell
    int8_t biz{-1};     // used when wire_side < 0: Biz, -1 keeps Trade
    int8_t off{0};
    int8_t px_mode{-1};
    int64_t px{0};
    int64_t qty{0};
};

struct GateResult {
    Why why{Why::None};
    Product product{Product::Unknown};
    Off off{Off::Open};
    BookDir dir{BookDir::Long};
    PxMode mode{PxMode::Unknown};
    Biz biz{Biz::Trade};
    int64_t px{0};
    int64_t qty{0};
};

bool cash_product(Product product) noexcept;
Product classify_symbol(const char* symbol) noexcept;
bool product_root(const char* symbol, char* out, int cap) noexcept;
CloseStyle close_style_of(const char* symbol) noexcept;
// Market rule by exchange code (the suffix or catalog exchange field): venues
// that require closing yesterday's and today's lots separately return true.
bool exchange_split_close(const char* exchange) noexcept;
int wire_to_dir(int wire_side) noexcept;
Biz wire_to_biz(int wire_side) noexcept;
GateResult normalize_gate(const GateForm& in) noexcept;

// Price a non-limit mode resolves to against the top of the book. Market and
// OppBest take the opposite touch; OwnBest takes the own-side touch. A missing
// touch keeps the caller's limit.
int64_t resolve_px(PxMode mode, uint8_t side, int64_t px, int64_t bid_px, int64_t ask_px) noexcept;

bool final_phase(uint8_t phase) noexcept;
bool hanging_phase(uint8_t phase) noexcept;
bool running_phase(uint8_t phase) noexcept;
const char* phase_text(uint8_t phase) noexcept;
const char* why_text(Why why) noexcept;

int exchange_id(const char* code) noexcept;
const char* exchange_text(int id) noexcept;
const char* holder_for(const char* symbol, const char* sh_holder, const char* sz_holder) noexcept;

}  // namespace pitlane
