#pragma once

// Strategy role: reads quotes and writes intents. It never talks to a counter.

#include "roles_common.hpp"

namespace trading_mp {

inline int run_strat_role(const pitlane::Account& acct, const pitlane::StratCfg& strat,
                          pitlane::Desk* desk, uint32_t strat_acct, int seat,
                          std::atomic<bool>* stop) {
    if (!role_mkdir(acct.work_dir.c_str())) {
        std::fprintf(stderr, "[strat] work dir %s\n", acct.work_dir.c_str());
        return 2;
    }
    char role[32];
    std::snprintf(role, sizeof role, "strat%d", seat);
    char log_path[600];
    role_log_path(acct.log_path.c_str(), role, log_path, sizeof log_path);
    pitlane::WireLog log(log_path, 3);
    log.log(2, pitlane::lit("[mp] strategy role start seat="), seat, pitlane::lit(" work="),
            acct.work_dir.c_str());

    const uint32_t name = 1;  // first configured instrument
    // One site per seat so several strategy processes never mint the same tag;
    // seat 0 keeps the historical site 2 (the engine mints site 1).
    pitlane::IdMint mint(static_cast<uint16_t>(pitlane::kStrategySiteBase + seat), 1);
    mint.seed_serial(static_cast<uint32_t>(now_us() & 0x00ffff00u));

    // Each seat reads the broadcast mirrors with its own cursor, starting at the
    // current tail so a restarted strategy never replays history.
    pitlane::BroadcastRing<pitlane::QuoteLite, pitlane::kQuoteLiteCap>::Reader qreader =
        desk->quote_lites.reader();
    pitlane::BroadcastRing<pitlane::Report, pitlane::kReportCap>::Reader rreader =
        desk->strat_reports.reader();

    // Short-window momentum over the quoted mid.
    constexpr int kWindow = 16;
    int64_t mids[kWindow]{};
    int n_mid = 0;
    int mid_at = 0;
    int64_t sum_mid = 0;
    int64_t last_px = 0;
    int64_t last_emit_us = 0;
    uint64_t working_tag = 0;
    uint8_t pos_side = 0;

    const uint8_t src = strat.strategy_manual ? static_cast<uint8_t>(pitlane::Src::Manual)
                                              : static_cast<uint8_t>(pitlane::Src::Auto);
    while (!stop->load(std::memory_order_acquire)) {
        int moved = 0;
        pitlane::QuoteLite q{};
        while (desk->quote_lites.read(qreader, q)) {
            ++moved;
            if (q.name != name) continue;
            const int64_t bid = q.bid_px;
            const int64_t ask = q.ask_px;
            int64_t mid = 0;
            if (bid > 0 && ask > 0) mid = (bid + ask) / 2;
            else if (q.last_px > 0) mid = q.last_px;
            if (mid <= 0) continue;
            if (bid > 0 && ask > 0) last_px = mid;
            if (n_mid < kWindow) {
                mids[mid_at] = mid;
                sum_mid += mid;
                ++n_mid;
            } else {
                sum_mid -= mids[mid_at];
                mids[mid_at] = mid;
                sum_mid += mid;
            }
            mid_at = (mid_at + 1) % kWindow;
        }
        // A terminal report frees the one outstanding ticket.
        pitlane::Report rep{};
        while (desk->strat_reports.read(rreader, rep)) {
            ++moved;
            if (rep.tag != working_tag) continue;
            const auto ph = static_cast<pitlane::Phase>(rep.phase);
            if (ph == pitlane::Phase::Filled) {
                pos_side = rep.side != 0 ? rep.side : pos_side;
                working_tag = 0;
            } else if (ph == pitlane::Phase::Denied) {
                // Nothing reached the venue; the previous position is intact.
                pos_side = 0;
                working_tag = 0;
            } else if (ph == pitlane::Phase::Cancelled || ph == pitlane::Phase::Expired) {
                working_tag = 0;
            }
        }

        const int64_t now = now_us();
        if (working_tag == 0 && n_mid >= kWindow && last_px > 0 &&
            now - last_emit_us >= strat.strategy_cooldown_us && strat.strategy_threshold_ppm > 0) {
            const int64_t avg = sum_mid / n_mid;
            if (avg > 0) {
                const int64_t mom_ppm = (last_px - avg) * 1000000 / avg;
                uint8_t side = 0;
                if (mom_ppm >= strat.strategy_threshold_ppm && pos_side != static_cast<uint8_t>(pitlane::Side::Buy))
                    side = static_cast<uint8_t>(pitlane::Side::Buy);
                else if (mom_ppm <= -strat.strategy_threshold_ppm &&
                         pos_side != static_cast<uint8_t>(pitlane::Side::Sell))
                    side = static_cast<uint8_t>(pitlane::Side::Sell);
                if (side != 0) {
                    const int64_t sec = now / 1000000;
                    pitlane::Intent in{};
                    in.tag = mint.next(static_cast<int>(sec / 86400), static_cast<int>(sec % 86400));
                    in.name = name;
                    in.acct = strat_acct;
                    in.px = last_px;
                    in.qty = strat.strategy_qty;
                    in.stamp_us = now;
                    in.side = side;
                    in.act = static_cast<uint8_t>(pitlane::Act::Enter);
                    in.style = static_cast<uint8_t>(pitlane::Style::Immediate);
                    in.src = src;
                    if (desk->seat_intents[seat].publish(in, 0)) {
                        working_tag = in.tag;
                        last_emit_us = now;
                        pos_side = side;
                        log.log(2, pitlane::lit("[strat] intent tag="), in.tag, pitlane::lit(" side="),
                                static_cast<int>(side), pitlane::lit(" px="), in.px);
                    }
                }
            }
        }

        if (moved == 0) {
            timespec ts{0, 200000};
            nanosleep(&ts, nullptr);
        }
    }
    log.log(2, pitlane::lit("[mp] strategy role stop"));
    log.flush();
    return 0;
}

}  // namespace trading_mp
