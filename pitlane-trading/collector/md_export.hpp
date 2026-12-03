#pragma once

// Offline bridge from the raw collector log (.plmd) to the v2 CSV tape that
// --research / --backtest already consume. The collector keeps all depth
// frames; this exporter turns the valid top-of-book frames of one instrument
// into a chronological CSV and derives last_qty from the volume delta.

#include <cstdint>

namespace pitlane {

struct MdExportStats {
    int files{0};
    int instruments{0};
    int rows{0};
    int prints{0};
    int skipped{0};
};

// src may be one .plmd file or a directory tree (the collector layout
// <dir>/<name>/<trading_day>/*.plmd). out is either a directory (one CSV per
// instrument) or a single file when the input holds exactly one instrument.
// Each instrument also gets a `<code>.prints.csv` sidecar with the raw
// reconstructed prints, sorted on the same receive clock as the quote CSV, so
// microstructure work sees every trade even though research/backtest read the
// snapshot tape.
bool md_export(const char* src, const char* out, MdExportStats& st, char* err, int err_cap) noexcept;

} // namespace pitlane
