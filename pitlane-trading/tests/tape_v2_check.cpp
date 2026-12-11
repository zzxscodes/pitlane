#include "../research.hpp"

#include <cstdio>
#include <vector>

namespace {

int write_file(const char* path, const char* body) {
    std::FILE* f = std::fopen(path, "w");
    if (!f) return 1;
    const int rc = std::fputs(body, f) < 0 ? 1 : 0;
    std::fclose(f);
    return rc;
}

} // namespace

int main() {
    const char* v2 = "/tmp/pitlane_tape_v2_check.csv";
    if (write_file(v2,
                    "exch_us,name,bid_px,ask_px,last_px,bid_qty,ask_qty,last_qty,phase\n"
                    "1000000,1,999900,1000100,1000000,10,20,5,1\n"
                    "1100000,1,999900,1000100,1000000,10,20,0,2\n"
                    "1200000,1,999900,1000100,1000000,10,20,7,0\n"))
        return 1;
    std::vector<pitlane::Quote> rows;
    trading_study::TapeStats st{};
    if (!trading_study::tape_load_csv(v2, rows, st, 1) || rows.size() != 3) return 2;
    if (rows[0].phase != static_cast<uint8_t>(pitlane::MarketPhase::Call) || rows[0].last_qty != 5)
        return 3;
    if (rows[1].phase != static_cast<uint8_t>(pitlane::MarketPhase::Halted)) return 4;
    if (rows[2].phase != static_cast<uint8_t>(pitlane::MarketPhase::Continuous) ||
        rows[2].last_qty != 7)
        return 5;

    const char* v1 = "/tmp/pitlane_tape_v1_check.csv";
    if (write_file(v1,
                    "1000000,1,999900,1000100,1000000,10,20\n"
                    "1100000,1,999900,1000100,1000000,10,20\n"))
        return 6;
    rows.clear();
    st = trading_study::TapeStats{};
    if (!trading_study::tape_load_csv(v1, rows, st, 1) || rows.size() != 2) return 7;
    if (rows[0].phase != static_cast<uint8_t>(pitlane::MarketPhase::Continuous) ||
        rows[0].last_qty != 0)
        return 8;

    std::printf("tape v1/v2 ok\n");
    return 0;
}
