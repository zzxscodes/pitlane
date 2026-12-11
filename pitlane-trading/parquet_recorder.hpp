#pragma once

// Tape recorder facade that accepts .csv (hot path unchanged) and .parquet
// destinations. Parquet recording keeps the lock-free CSV writer on the hot
// path and converts the completed tape once at close() through the Arrow
// backend, renaming the result onto the requested .parquet path. Nothing on
// note() allocates, blocks or enters Arrow.

#include "pitlane/desk/tape_rec.hpp"
#include "pitlane/study/parquet.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace trading_io {

class TapeRecorder {
public:
    static constexpr uint32_t kRing = pitlane::TapeRecorder::kRing;

    TapeRecorder() = default;
    ~TapeRecorder() { close(); }
    TapeRecorder(const TapeRecorder&) = delete;
    TapeRecorder& operator=(const TapeRecorder&) = delete;

    bool open(const char* path) noexcept {
        close();
        if (!path || !path[0])
            return false;
        final_path_ = path;
        parquet_ = ends_with_parquet(path);
        if (parquet_) {
            if (!pitlane::parquet_available()) {
                final_path_.clear();
                return false;
            }
            raw_path_ = final_path_ + ".csv.raw";
            if (!csv_.open(raw_path_.c_str())) {
                raw_path_.clear();
                final_path_.clear();
                return false;
            }
        } else if (!csv_.open(final_path_.c_str())) {
            final_path_.clear();
            parquet_ = false;
            return false;
        }
        opened_ = true;
        return true;
    }

    void close() noexcept {
        if (!opened_)
            return;
        csv_.close();
        opened_ = false;
        if (parquet_) {
            std::vector<pitlane::Quote> rows;
            const bool read = load_raw(raw_path_.c_str(), rows);
            char err[256]{};
            bool wrote = false;
            if (read && !rows.empty()) {
                const std::string inst = std::to_string(rows.front().name);
                wrote = pitlane::parquet_write_quotes(final_path_.c_str(), rows.data(), rows.size(), inst.c_str(), err,
                                                      sizeof err);
                if (wrote)
                    converted_ += rows.size();
            }
            if (!wrote) {
                // Never lose the rows: keep the raw CSV next to the requested
                // destination if the Parquet conversion could not complete.
                const std::string fallback = final_path_ + ".csv";
                if (std::rename(raw_path_.c_str(), fallback.c_str()) != 0)
                    std::remove(raw_path_.c_str());
            } else {
                std::remove(raw_path_.c_str());
            }
        }
        raw_path_.clear();
    }

    PITLANE_HOT bool note(const pitlane::Quote& q) noexcept { return csv_.note(q); }
    bool active() const noexcept { return csv_.active(); }
    const char* path() const noexcept { return opened_ ? final_path_.c_str() : csv_.path(); }
    uint64_t written() const noexcept { return csv_.written(); }
    uint64_t dropped() const noexcept { return csv_.dropped(); }
    bool parquet() const noexcept { return parquet_; }
    uint64_t converted() const noexcept { return converted_; }

private:
    static bool ends_with_parquet(const char* path) noexcept {
        const std::size_t n = std::strlen(path);
        return n > 8 && std::strcmp(path + n - 8, ".parquet") == 0;
    }
    static bool ends_with_parquet(const std::string& path) noexcept { return ends_with_parquet(path.c_str()); }

    static bool load_raw(const char* path, std::vector<pitlane::Quote>& out) noexcept {
        std::FILE* f = std::fopen(path, "rb");
        if (!f)
            return false;
        char line[512];
        while (std::fgets(line, sizeof line, f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t')
                ++p;
            if (*p == '\0' || *p == '\n' || *p == '\r' || *p == '#')
                continue;
            long long ts = 0, bid = 0, ask = 0, last = 0, bq = 0, aq = 0, lq = 0;
            unsigned name = 0, phase = 0;
            const int got = std::sscanf(p, "%lld,%u,%lld,%lld,%lld,%lld,%lld,%lld,%u", &ts, &name, &bid, &ask, &last,
                                        &bq, &aq, &lq, &phase);
            if (got != 9 && got != 7)
                continue;
            if (got == 7) {
                lq = 0;
                phase = 0;
            }
            pitlane::Quote q{};
            q.exch_us = ts;
            q.local_us = ts;
            q.name = name;
            q.bid_px = bid;
            q.ask_px = ask;
            q.last_px = last;
            q.bid_qty = bq;
            q.ask_qty = aq;
            q.last_qty = lq;
            q.phase = static_cast<uint8_t>(phase > 3 ? 0 : phase);
            out.push_back(q);
        }
        std::fclose(f);
        return !out.empty();
    }

    pitlane::TapeRecorder csv_;
    std::string final_path_;
    std::string raw_path_;
    bool opened_{false};
    bool parquet_{false};
    uint64_t converted_{0};
};

} // namespace trading_io
