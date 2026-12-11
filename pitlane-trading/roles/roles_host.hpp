#pragma once

// Local multi-gateway host control plane.
//
// The host process owns the core Desk and MpShare. Each MD/TD process has its
// own single-writer shared-memory shard lane; the engine reads/writes those
// lanes directly on the hot path (quotes, ladders, approved orders, reports,
// ledger snapshots), so no process relays market or order traffic here. This
// bridge only maintains the console-facing control plane: merged market board,
// seat board, subscription routing, ledger refresh and aggregated recovery
// status. Strategies and the signal role attach the core desk directly through
// their per-seat intent lanes and broadcast mirrors.

#include "../local_gateways.hpp"
#include "../mp_share.hpp"

#include "pitlane/desk/region.hpp"
#include "pitlane/ops/accounts.hpp"
#include "pitlane/ops/gateway.hpp"
#include "pitlane/ops/instruments.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace trading_mp {

class LocalGwBridge {
public:
    bool open(pitlane::Desk* desk, MpShare* share, const pitlane::Account& base,
              const pitlane::StratCfg& strat, const char* ops_conf, const char* sys_conf = nullptr) noexcept {
        desk_ = desk;
        share_ = share;
        base_ = base;
        ops_conf_ = ops_conf ? ops_conf : "run/ops.conf";
        sys_conf_ = sys_conf ? sys_conf : "";
        (void)strat;
        trading_ops::conf_sibling(ops_conf_.c_str(), "gateways.conf", gw_path_, sizeof gw_path_);
        trading_ops::conf_sibling(ops_conf_.c_str(), "accounts.conf", acc_path_, sizeof acc_path_);
        trading_ops::conf_sibling(ops_conf_.c_str(), "instruments.conf", instr_path_, sizeof instr_path_);
        (void)file_stamp(gw_path_, st_gw_);
        (void)file_stamp(acc_path_, st_acc_);
        (void)file_stamp(instr_path_, st_instr_);
        if (sys_conf_[0]) (void)file_stamp(sys_conf_.c_str(), st_sys_);
        if (!gwr_.load(gw_path_)) {
            std::fprintf(stderr, "[host] gateways.conf %s missing or empty\n", gw_path_);
            return false;
        }
        if (!ar_.load(acc_path_)) std::fprintf(stderr, "[host] accounts.conf %s missing\n", acc_path_);
        have_acc_ = ar_.count() > 0;
        {
            std::vector<std::string> codes;
            if (sys_conf_[0] && conf_instrument_list(sys_conf_.c_str(), codes) && !codes.empty())
                base_.instruments = codes;
        }
        refresh_gateway_slices();
        // Seed the desk-wide seat board with the system-conf names. Child MD
        // processes publish their own dynamic seats into their shard; the host
        // mirrors those additions here (the host is the only SeatBoard writer).
        share_->seats.clear();
        for (std::size_t i = 0; i < base_.instruments.size(); ++i) {
            (void)share_->seats.add(static_cast<uint32_t>(i + 1), base_.instruments[i].c_str());
        }
        // The host is control-plane only in the direct shared-memory topology:
        // engine reads MD shards and TD report/ledger shards itself, and writes
        // approved orders straight into each TD shard. The host only mirrors
        // live market boards, seats, subscriptions and gateway recovery state
        // for the console, so it never touches the hot ring cursors.
        for (int i = 0; i < kLocalGwCap; ++i) md_live_ver_[i] = share_->md_slots[i].live.version();
        if (share_->seats.count() > 0) {
            std::printf("[host] local gateway bridge ready gateways=%d instruments=%zu\n", gwr_.count(),
                        base_.instruments.size());
            std::fflush(stdout);
        }
        return true;
    }

    void tick(int64_t now) noexcept {
        if (!desk_ || !share_) return;
        hot_reload_tick(now);
        // Control-plane bridge only: hot quotes/ladders/orders/reports/ledger
        // travel directly between engine and gateway processes over shard rings.
        route_subs(now);
        refresh_boards(now);
        aggregate_recovery(now);
        if (share_->ledger_req.exchange(0, std::memory_order_acq_rel) != 0) {
            share_->ledger_pull.fetch_add(1, std::memory_order_release);
        }
    }

    // Pull each MD shard's published market snapshot and dynamic seat list into
    // the shared console boards. Depth comes from the snapshot, not from a
    // per-tick ladder copy, so this path stays off the engine hot loop.
    void refresh_boards(int64_t now) noexcept {
        for (int i = 0; i < gwr_.count() && i < kLocalGwCap; ++i) {
            if (gwr_.spec(i).kind != pitlane::kGwMd) continue;
            merge_live(i, now);
            sync_seats(i);
        }
    }

private:
    void refresh_gateway_slices() noexcept {
        (void)load_instrument_gateway_map(ops_conf_.c_str(), instr_gw_, instr_cap_);
        for (int i = 0; i < kLocalGwCap; ++i) {
            md_slice_[i] = GatewaySlice{};
        }
        for (int i = 0; i < gwr_.count() && i < kLocalGwCap; ++i) {
            const pitlane::GwSpec& s = gwr_.spec(i);
            uint32_t num = have_acc_ ? ar_.resolve(s.acct) : 0;
            if (num == 0) num = static_cast<uint32_t>(std::strtoul(s.acct, nullptr, 10));
            gw_acct_[i] = num;
            if (s.kind == pitlane::kGwMd) {
                std::string err;
                (void)gateway_instrument_slice(gwr_, instr_gw_, instr_cap_, base_, i, md_slice_[i], err);
            }
        }
    }

    void hot_reload_tick(int64_t now) noexcept {
        if (now - last_conf_us_ < 200000) return;
        last_conf_us_ = now;
        FileStamp s{};
        const bool cg = file_stamp(gw_path_, s) && !same_stamp(s, st_gw_);
        if (cg) st_gw_ = s;
        const bool ca = file_stamp(acc_path_, s) && !same_stamp(s, st_acc_);
        if (ca) st_acc_ = s;
        const bool ci = file_stamp(instr_path_, s) && !same_stamp(s, st_instr_);
        if (ci) st_instr_ = s;
        const bool cs = sys_conf_[0] && file_stamp(sys_conf_.c_str(), s) && !same_stamp(s, st_sys_);
        if (cs) st_sys_ = s;
        if (!cg && !ca && !ci && !cs) return;
        pitlane::GatewayRegistry ng = gwr_;
        pitlane::AccountRegistry na = ar_;
        if (cg && !ng.load(gw_path_)) return;
        if (ca && !na.load(acc_path_)) return;
        for (int i = 0; i < kLocalGwCap; ++i)
            if (i >= static_cast<int>(gwr_.count()) || i >= ng.count()) md_seen_[i].clear();
        gwr_ = ng;
        ar_ = na;
        have_acc_ = ar_.count() > 0;
        if (cs) {
            std::vector<std::string> codes;
            if (conf_instrument_list(sys_conf_.c_str(), codes) && !codes.empty()) {
                for (std::size_t i = base_.instruments.size(); i < codes.size(); ++i)
                    (void)share_->seats.add(static_cast<uint32_t>(i + 1), codes[i].c_str());
                base_.instruments = codes;
            }
        }
        refresh_gateway_slices();
        for (int i = 0; i < kLocalGwCap; ++i) md_live_ver_[i] = share_->md_slots[i].live.version();
    }

    static bool active_row(MpShare* sh, const char* id, uint8_t kind) noexcept {
        trading_mp::GwShare rows[trading_mp::kGwCap];
        const int n = sh->local_gw.snapshot(rows, trading_mp::kGwCap);
        for (int i = 0; i < n; ++i) {
            if (rows[i].kind != kind || std::strcmp(rows[i].id, id) != 0) continue;
            return rows[i].state == static_cast<uint8_t>(pitlane::kGwRunning);
        }
        return false;
    }

    int find_md_for_code(const char* code) const noexcept {
        if (!code || !code[0]) return -1;
        for (int i = 0; i < gwr_.count() && i < kLocalGwCap; ++i) {
            if (gwr_.spec(i).kind != pitlane::kGwMd) continue;
            for (const std::string& c : md_slice_[i].codes) {
                if (c == code) return i;
            }
        }
        for (int i = 0; i < gwr_.count() && i < kLocalGwCap; ++i) {
            if (gwr_.spec(i).kind != pitlane::kGwMd) continue;
            MdShard& m = share_->md_slots[i];
            const uint32_t nm = m.seats.find_name(code);
            if (nm != 0) return i;
        }
        const bool stock = gw_looks_like_stock(code);
        int first = -1;
        for (int i = 0; i < gwr_.count() && i < kLocalGwCap; ++i) {
            const pitlane::GwSpec& s = gwr_.spec(i);
            if (s.kind != pitlane::kGwMd) continue;
            if (first < 0) first = i;
            if (stock == (std::strcmp(s.adapter, "xtp") == 0)) return i;
        }
        return first;
    }

    int find_md_for_name(uint32_t name) const noexcept {
        if (name == 0) return -1;
        for (int i = 0; i < gwr_.count() && i < kLocalGwCap; ++i) {
            if (gwr_.spec(i).kind != pitlane::kGwMd) continue;
            for (uint32_t n : md_slice_[i].names) {
                if (n == name) return i;
            }
            if (share_->md_slots[i].seats.find_code(name)[0]) return i;
        }
        return -1;
    }

    void route_subs(int64_t) noexcept {
        pitlane::SubReq req{};
        for (int guard = 0; guard < 64 && share_->subs.pop(req); ++guard) {
            int target = -1;
            if (req.action == 1 || req.action == 4) {
                target = find_md_for_code(req.code);
            } else if (req.action == 2 || req.action == 3) {
                target = find_md_for_name(req.name);
            }
            if (target < 0) {
                for (int i = 0; i < gwr_.count() && i < kLocalGwCap; ++i) {
                    if (gwr_.spec(i).kind == pitlane::kGwMd) {
                        target = i;
                        break;
                    }
                }
            }
            if (target >= 0 && target < kLocalGwCap) {
                MdShard& m = share_->md_slots[target];
                if (m.active.load(std::memory_order_acquire) != 0)
                    (void)m.subs.push(req.name, req.action, req.code);
            }
        }
    }

    void merge_live(int slot, int64_t now) noexcept {
        if (slot < 0 || slot >= kLocalGwCap) return;
        MdShard& sh = share_->md_slots[slot];
        const uint64_t ver = sh.live.version();
        if (ver == md_live_ver_[slot]) return;
        md_live_ver_[slot] = ver;
        pitlane::MarketSnap s{};
        if (!sh.live.read(s)) return;
        if (s.stamp_us == 0 && s.books == 0 && s.print_n == 0) return;
        merged_.stamp_us = s.stamp_us > 0 ? s.stamp_us : now;
        merged_.decoded += s.decoded;
        merged_.decode_err += s.decode_err;
        merged_.prints += s.prints;
        merged_.stale += s.stale;
        merged_.crossed += s.crossed;
        merged_.rebuilds += s.rebuilds;
        merged_.fan_sinks = s.fan_sinks;
        for (uint32_t i = 0; i < s.books && i < pitlane::kMarketBooks; ++i) {
            const pitlane::MarketBook& b = s.book[i];
            if (b.name == 0) continue;
            int dst = -1;
            for (uint32_t k = 0; k < pitlane::kMarketBooks; ++k) {
                if (merged_.book[k].name == b.name) {
                    dst = static_cast<int>(k);
                    break;
                }
            }
            if (dst < 0) {
                for (uint32_t k = 0; k < pitlane::kMarketBooks; ++k) {
                    if (merged_.book[k].name == 0) {
                        dst = static_cast<int>(k);
                        break;
                    }
                }
            }
            if (dst < 0) dst = static_cast<int>(i % pitlane::kMarketBooks);
            merged_.book[dst] = b;
        }
        for (uint32_t i = 0; i < s.print_n && i < pitlane::kMarketPrints; ++i) {
            int dst = -1;
            for (uint32_t k = 0; k < pitlane::kMarketPrints; ++k) {
                if (merged_.print[k].name == s.print[i].name) {
                    dst = static_cast<int>(k);
                    break;
                }
            }
            if (dst < 0) {
                for (uint32_t k = 0; k < pitlane::kMarketPrints; ++k) {
                    if (merged_.print[k].name == 0) {
                        dst = static_cast<int>(k);
                        break;
                    }
                }
            }
            if (dst < 0) dst = static_cast<int>(i);
            merged_.print[dst] = s.print[i];
        }
        uint32_t books = 0;
        for (uint32_t k = 0; k < pitlane::kMarketBooks; ++k)
            if (merged_.book[k].name != 0) ++books;
        merged_.books = books;
        uint32_t prints = 0;
        for (uint32_t k = 0; k < pitlane::kMarketPrints; ++k)
            if (merged_.print[k].name != 0) ++prints;
        merged_.print_n = prints;
        merged_.seq = ++merged_seq_;
        share_->live.publish(merged_);
    }

    void sync_seats(int slot) noexcept {
        MdShard& m = share_->md_slots[slot];
        std::vector<std::pair<uint32_t, std::string>> now;
        const uint32_t n = m.seats.count();
        for (uint32_t i = 0; i < n && i < static_cast<uint32_t>(pitlane::kSeatCap); ++i) {
            const pitlane::SeatEntry& e = m.seats.at(i);
            if (e.name == 0 || e.code[0] == 0) continue;
            now.emplace_back(e.name, e.code);
            const char* cur = share_->seats.find_code(e.name);
            if (!cur[0] || std::strcmp(cur, e.code) != 0) (void)share_->seats.add(e.name, e.code);
        }
        for (const auto& old : md_seen_[slot]) {
            bool still = false;
            for (const auto& cur : now) {
                if (cur.first == old.first && cur.second == old.second) {
                    still = true;
                    break;
                }
            }
            if (still) continue;
            const char* cur = share_->seats.find_code(old.first);
            if (cur[0] && old.second == cur) (void)share_->seats.remove(old.first);
        }
        md_seen_[slot] = std::move(now);
    }

    void aggregate_recovery(int64_t) noexcept {
        int active = 0;
        bool all_done = true;
        uint32_t day = 0, adopted = 0, orphans = 0, gaps = 0, cancelled = 0, epoch = 0;
        bool alarm = false;
        for (int i = 0; i < gwr_.count() && i < kLocalGwCap; ++i) {
            if (gwr_.spec(i).kind != pitlane::kGwTd) continue;
            TdShard& t = share_->td_slots[i];
            if (t.active.load(std::memory_order_acquire) == 0) continue;
            ++active;
            if (t.recovery_done.load(std::memory_order_acquire) == 0) all_done = false;
            day = t.recovery_day.load(std::memory_order_relaxed);
            adopted += t.recovery_adopted.load(std::memory_order_relaxed);
            orphans += t.recovery_orphans.load(std::memory_order_relaxed);
            gaps += t.recovery_gaps.load(std::memory_order_relaxed);
            cancelled += t.recovery_cancelled.load(std::memory_order_relaxed);
            const uint32_t ep = t.recovery_epoch.load(std::memory_order_relaxed);
            if (ep > epoch) epoch = ep;
            if (t.recovery_alarm.load(std::memory_order_relaxed) != 0) alarm = true;
        }
        if (active > 0) {
            share_->recovery_day.store(day, std::memory_order_relaxed);
            share_->recovery_adopted.store(adopted, std::memory_order_relaxed);
            share_->recovery_orphans.store(orphans, std::memory_order_relaxed);
            share_->recovery_gaps.store(gaps, std::memory_order_relaxed);
            share_->recovery_cancelled.store(cancelled, std::memory_order_relaxed);
            share_->recovery_alarm.store(alarm ? 1 : 0, std::memory_order_relaxed);
            share_->recovery_done.store(all_done ? 1 : 0, std::memory_order_release);
            if (epoch > share_->recovery_epoch.load(std::memory_order_relaxed))
                share_->recovery_epoch.store(epoch, std::memory_order_release);
        }
    }

    pitlane::Desk* desk_{nullptr};
    MpShare* share_{nullptr};
    pitlane::Account base_{};
    pitlane::GatewayRegistry gwr_{};
    pitlane::AccountRegistry ar_{};
    bool have_acc_{false};
    std::string ops_conf_;
    std::string sys_conf_;
    char gw_path_[512]{};
    char acc_path_[512]{};
    char instr_path_[512]{};
    FileStamp st_gw_{}, st_acc_{}, st_instr_{}, st_sys_{};
    int64_t last_conf_us_{0};
    char instr_gw_[256][24]{};
    int instr_cap_{256};
    GatewaySlice md_slice_[kLocalGwCap]{};
    uint32_t gw_acct_[kLocalGwCap]{};
    uint64_t md_live_ver_[kLocalGwCap]{};
    pitlane::MarketSnap merged_{};
    uint64_t merged_seq_{0};
    std::vector<std::pair<uint32_t, std::string>> md_seen_[kLocalGwCap]{};
};

} // namespace trading_mp
