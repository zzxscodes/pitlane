#pragma once

// One consensus daemon per host.
//
// The daemon owns the replicated log and the datagram mesh. It bridges the
// local desk edges that the operator marked as in/out, so a role that runs on
// another machine sees exactly the ring traffic it would see locally:
//
//   engine host:  orders in, reports out, quotes in
//   gateway host: orders out, reports in
//   feed host:    quotes out, subscriptions out
//
// A local producer never loses a record when this node is not the leader: the
// record stays in its ring (or in the sub queue) and the daemon retries a
// Submit to the current leader. The leader dedupes by request id, so a retry
// cannot place the same intent twice in the log.

#include "../adapters/adapter.hpp"
#include "../adapters/seat_board.hpp"
#include "../mp_share.hpp"
#include "conf_rpc.hpp"
#include "config.hpp"
#include "mesh.hpp"
#include "role_supervisor.hpp"
#include "state.hpp"
#include "pitlane/cluster/raft.hpp"
#include "pitlane/cluster/wal.hpp"
#include "pitlane/desk/runtime.hpp"
#include "pitlane/desk/session.hpp"
#include "pitlane/ops/gateway.hpp"
#include "pitlane/util/spin.hpp"

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <new>
#include <unistd.h>

namespace trading_cluster {

inline constexpr unsigned kRelayReader = trading_mp::kRelayReader;
inline constexpr int kRaftEntries = 65536;
inline constexpr int kRecentReqs = 128;

inline int64_t now_us() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
}

class ClusterDaemon {
public:
    ClusterDaemon() = default;
    ~ClusterDaemon() { close(); }
    ClusterDaemon(const ClusterDaemon&) = delete;
    ClusterDaemon& operator=(const ClusterDaemon&) = delete;

    bool open(const ClusterCfg& cfg, const pitlane::Account& acct) {
        cfg_ = cfg;
        work_dir_ = acct.work_dir;
        if (cfg_.work_dir[0]) work_dir_ = cfg_.work_dir;

        char share_path[700];
        std::snprintf(share_path, sizeof share_path, "%s/mp_share.bin", work_dir_.c_str());
        desk_ = trading_mp::desk_open(acct.desk_path.c_str(), false, &desk_map_);
        if (!desk_) {
            std::fprintf(stderr, "[cluster] desk %s open failed\n", acct.desk_path.c_str());
            return false;
        }
        share_ = trading_mp::mp_share_open(share_path, true, &share_map_);
        if (!share_) {
            std::fprintf(stderr, "[cluster] share %s open failed\n", share_path);
            return false;
        }
        share_->cluster_node.store(static_cast<uint32_t>(cfg_.node), std::memory_order_relaxed);

        char log_path[700];
        char meta_path[700];
        std::snprintf(log_path, sizeof log_path, "%s/cluster.log", work_dir_.c_str());
        std::snprintf(meta_path, sizeof meta_path, "%s/cluster.meta", work_dir_.c_str());
        if (!wal_->open(log_path, meta_path)) {
            std::fprintf(stderr, "[cluster] wal %s open failed\n", log_path);
            return false;
        }

        raft_->init(cfg_.node, cfg_.nodes, static_cast<uint64_t>(now_us()) ^ 0x51ED270Bu);
        raft_->set_timings(cfg_.election_ms * 1000, cfg_.election_ms * 2000, cfg_.heartbeat_ms * 1000);
        raft_->set_sinks(&ClusterDaemon::on_meta, &ClusterDaemon::on_entry, &ClusterDaemon::on_apply, this);

        int64_t term = 0;
        int64_t vote = -1;
        if (wal_->load_meta(term, vote)) raft_->restore_meta(term, vote);
        const int restored = wal_->load(*raft_);
        if (restored < 0) {
            std::fprintf(stderr, "[cluster] wal replay failed\n");
            return false;
        }

        for (int i = 0; i < cfg_.nodes; ++i) {
            if (!cfg_.peer_ok[i]) {
                std::fprintf(stderr, "[cluster] peer%d missing\n", i);
                return false;
            }
        }
        if (!mesh_.open(cfg_)) {
            std::fprintf(stderr, "[cluster] transport open failed (listen port %u)\n",
                         static_cast<unsigned>(cfg_.listen.port));
            return false;
        }

        // A daemon restart starts each bridged edge at the ring tail; the old
        // reader never acked the slots it was holding.
        if (cfg_.order_in) {
            desk_->orders.release_backlog(kRelayReader);
            intent_cur_ = desk_->orders.tail();
            desk_->execs.release_backlog(kRelayReader);
            exec_cur_ = desk_->execs.tail();
        }
        if (cfg_.report_in) {
            desk_->reports.release_backlog(kRelayReader);
            report_cur_ = desk_->reports.tail();
            desk_->ledger_assets.release_backlog(kRelayReader);
            desk_->ledger_positions.release_backlog(kRelayReader);
            la_cur_ = desk_->ledger_assets.tail();
            lp_cur_ = desk_->ledger_positions.tail();
        }
        if (cfg_.quote_out) {
            desk_->quotes.release_backlog(kRelayReader);
            quote_cur_ = desk_->quotes.tail();
        }
        // The host role supervisor owns the processes declared in this node's
        // cluster_roles.conf. A host with no manifest spawns nothing.
        (void)roles_.init(cfg_, cfg_.cluster_conf_path, cfg_.sys_conf, cfg_.ops_conf, cfg_.trading_bin,
                          cfg_.roles_conf, work_dir_.c_str());
        std::printf("[cluster] node %d/%d listen=%u restored=%d desk=%s\n", cfg_.node, cfg_.nodes,
                    static_cast<unsigned>(cfg_.listen.port), restored, acct.desk_path.c_str());
        std::fflush(stdout);
        return true;
    }

    int run(std::atomic<bool>* stop) {
        if (!desk_ || !share_) return 1;
        int64_t last_sync = 0;
        uint8_t buf[pitlane::cluster::kMaxFrame];
        while (!stop->load(std::memory_order_acquire)) {
            const int64_t now = now_us();
            for (;;) {
                const int n = mesh_.recv(buf, sizeof buf);
                if (n <= 0) break;
                handle(buf, static_cast<std::size_t>(n), now);
            }
            drain_outbox();
            raft_->tick(now);
            drain_outbox();
            const int lead = raft_->leader();
            leader_now_.store(lead, std::memory_order_relaxed);
            if (lead != last_lead_log_) {
                std::printf("[cluster] node %d leader=%d term=%lld commit=%lld\n", cfg_.node, lead,
                            static_cast<long long>(raft_->term()), static_cast<long long>(raft_->commit_index()));
                std::fflush(stdout);
                last_lead_log_ = lead;
            }
            if (cfg_.local_engine) {
                share_->cluster_term.store(static_cast<uint32_t>(raft_->term()), std::memory_order_relaxed);
                share_->cluster_leader.store(raft_->leader() == cfg_.node ? 1u : 0u, std::memory_order_release);
            }
            feed(now);
            roles_.tick(now, share_);
            feed_gateways(now);
            feed_exec_log(now);
            if (now - last_conf_scan_us_ >= 100000) {
                last_conf_scan_us_ = now;
                feed_conf_rpc(now);
            }
            // A restarted engine asks for one fresh counter snapshot. Relay the
            // request through the log so whichever host runs the gateway polls
            // its counter promptly instead of waiting for the next cadence.
            if (cfg_.local_engine && !pend_[5].active &&
                share_->ledger_req.exchange(0, std::memory_order_acq_rel) != 0) {
                start(pend_[5], EntryKind::LedgerReq, nullptr, 0, 0, now);
            }
            retry(now);
            if (now - last_sync >= 10000) {
                wal_->sync();
                last_sync = now;
            }
            timespec ts{0, 200000};
            nanosleep(&ts, nullptr);
        }
        wal_->sync();
        roles_.shutdown();
        std::printf("[cluster] node %d stop term=%lld commit=%lld\n", cfg_.node,
                    static_cast<long long>(raft_->term()), static_cast<long long>(raft_->commit_index()));
        std::fflush(stdout);
        return 0;
    }

    void close() {
        roles_.shutdown();
        delete raft_;
        raft_ = nullptr;
        delete wal_;
        wal_ = nullptr;
        mesh_.close();
        if (share_) {
            pitlane::map_release(&share_map_);
            share_ = nullptr;
        }
        if (desk_) {
            pitlane::map_release(&desk_map_);
            desk_ = nullptr;
        }
    }

    bool leader() const noexcept { return leader_now_.load(std::memory_order_relaxed) >= 0; }
    int leader_id() const noexcept { return leader_now_.load(std::memory_order_relaxed); }
    int64_t term() const noexcept { return raft_ ? raft_->term() : 0; }
    int64_t commit_index() const noexcept { return raft_ ? raft_->commit_index() : 0; }

private:
    using Entry = pitlane::cluster::Entry;
    using EntryKind = pitlane::cluster::EntryKind;

    struct Pend {
        bool active{false};
        uint8_t kind{0};
        uint64_t req{0};
        uint64_t pos{0};
        int64_t sent_us{0};
        int64_t index{0};  // log index the leader assigned, 0 before acceptance
        uint32_t len{0};
        uint8_t data[pitlane::cluster::kMaxPayload]{};
    };

    struct Recent {
        uint64_t req{0};
        int64_t index{0};
    };

    // A remote Submit is acknowledged only after its entry commits. The reply
    // waits here until the apply pass sees that index.
    struct Reply {
        bool used{false};
        uint64_t req{0};
        uint8_t to{0};
        int64_t index{0};
    };

    static void on_meta(void* user, int64_t term, int64_t voted_for) {
        auto* d = static_cast<ClusterDaemon*>(user);
        d->wal_->save_meta(term, voted_for);
    }

    static void on_entry(void* user, const Entry& e) {
        auto* d = static_cast<ClusterDaemon*>(user);
        d->wal_->append(e);
    }

    static void on_apply(void* user, const Entry& e) {
        static_cast<ClusterDaemon*>(user)->apply(e);
    }

    void apply(const Entry& e) {
        resolve(e.index);
        if (e.kind == static_cast<uint8_t>(EntryKind::Intent)) {
            if (cfg_.order_out && e.len == sizeof(pitlane::Intent)) {
                pitlane::Intent in{};
                std::memcpy(&in, e.data, sizeof in);
                (void)desk_->orders.publish(in, 1ull << pitlane::kGateReader);
            }
        } else if (e.kind == static_cast<uint8_t>(EntryKind::Exec)) {
            if (cfg_.order_out && e.len == sizeof(pitlane::ExecNote)) {
                pitlane::ExecNote en{};
                std::memcpy(&en, e.data, sizeof en);
                (void)desk_->execs.publish(en, 1ull << pitlane::kGateReader);
            }
        } else if (e.kind == static_cast<uint8_t>(EntryKind::Report)) {
            if (cfg_.report_out && e.len == sizeof(pitlane::Report)) {
                pitlane::Report r{};
                std::memcpy(&r, e.data, sizeof r);
                (void)desk_->reports.publish(r, 1ull << pitlane::kStratReader);
            }
        } else if (e.kind == static_cast<uint8_t>(EntryKind::Sub)) {
            if (cfg_.sub_out && e.len == sizeof(pitlane::SubReq)) {
                pitlane::SubReq r{};
                std::memcpy(&r, e.data, sizeof r);
                (void)share_->subs.push(r.name, r.action, r.code);
            }
        } else if (e.kind == static_cast<uint8_t>(EntryKind::LedgerAsset)) {
            if (cfg_.report_out && e.len == sizeof(pitlane::LedgerAssetNote)) {
                pitlane::LedgerAssetNote note{};
                std::memcpy(&note, e.data, sizeof note);
                (void)desk_->ledger_assets.publish(note, 1ull << pitlane::kStratReader);
            }
        } else if (e.kind == static_cast<uint8_t>(EntryKind::LedgerPosition)) {
            if (cfg_.report_out && e.len == sizeof(pitlane::LedgerPositionNote)) {
                pitlane::LedgerPositionNote note{};
                std::memcpy(&note, e.data, sizeof note);
                (void)desk_->ledger_positions.publish(note, 1ull << pitlane::kStratReader);
            }
        } else if (e.kind == static_cast<uint8_t>(EntryKind::LedgerReq)) {
            // This host owns the gateway: pull the counter now. The gateway
            // process polls ledger_pull and issues the query at once.
            if (cfg_.report_in) {
                share_->ledger_pull.fetch_add(1, std::memory_order_release);
                std::printf("[cluster] node %d ledger pull requested\n", cfg_.node);
                std::fflush(stdout);
            }
        }
    }

    void handle(const uint8_t* buf, std::size_t len, int64_t now) {
        pitlane::cluster::Head h{};
        std::memcpy(&h, buf, sizeof h);
        const auto type = static_cast<pitlane::cluster::Msg>(h.type);
        if (type == pitlane::cluster::Msg::Submit) {
            on_submit(buf, len, h, now);
            return;
        }
        if (type == pitlane::cluster::Msg::SubmitRsp) {
            on_submit_rsp(buf, len, now);
            return;
        }
        if (type == pitlane::cluster::Msg::Quote) {
            on_quote(buf, len);
            return;
        }
        if (type == pitlane::cluster::Msg::SnapChunk) {
            on_snap_chunk(buf, len);
            return;
        }
        if (type == pitlane::cluster::Msg::Seat) {
            on_seat(buf, len);
            return;
        }
        if (type == pitlane::cluster::Msg::GwState) {
            on_gw_state(buf, len);
            return;
        }
        if (type == pitlane::cluster::Msg::GwCmd) {
            on_gw_cmd(buf, len);
            return;
        }
        if (type == pitlane::cluster::Msg::ExecLog) {
            on_exec_log(buf, len);
            return;
        }
        if (type == pitlane::cluster::Msg::GwConf) {
            on_gw_conf(buf, len);
            return;
        }
        raft_->on_datagram(buf, len, now);
    }

    void on_submit(const uint8_t* buf, std::size_t len, pitlane::cluster::Head& h, int64_t now) {
        (void)now;
        if (raft_->role() != pitlane::cluster::Role::Leader) return;
        pitlane::cluster::Submit m{};
        if (!pitlane::cluster::unpack_msg(buf, len, h, m)) return;

        int64_t index = 0;
        for (int i = 0; i < kRecentReqs; ++i) {
            if (recent_[i].req == m.req && m.req != 0) {
                index = recent_[i].index;
                break;
            }
        }
        if (index <= 0) {
            index = raft_->submit(static_cast<EntryKind>(m.kind), m.data, m.len, now_us());
            if (index <= 0) return;
            recent_[recent_head_].req = m.req;
            recent_[recent_head_].index = index;
            recent_head_ = (recent_head_ + 1) % kRecentReqs;
        }
        if (index <= raft_->apply_index()) {
            send_rsp(m.req, h.from, index);
            return;
        }
        for (Reply& rp : replies_) {
            if (rp.used && rp.req == m.req && rp.to == h.from) return;
        }
        for (Reply& rp : replies_) {
            if (rp.used) continue;
            rp.used = true;
            rp.req = m.req;
            rp.to = h.from;
            rp.index = index;
            return;
        }
    }

    void send_rsp(uint64_t req, uint8_t to, int64_t index) {
        pitlane::cluster::SubmitRsp r{};
        r.req = req;
        r.term = static_cast<uint32_t>(raft_->term());
        r.index = index;
        r.ok = 1;
        uint8_t out[pitlane::cluster::kMaxFrame];
        std::size_t n = 0;
        if (pitlane::cluster::pack_msg(pitlane::cluster::Msg::SubmitRsp, static_cast<uint8_t>(cfg_.node), now_us(),
                                       r, out, sizeof out, &n)) {
            (void)mesh_.send(to, out, n);
        }
    }

    // Called from the apply pass. Completes local ring slots and answers remote
    // submitters only for an index that has actually committed.
    void resolve(int64_t index) {
        for (Pend& p : pend_) {
            if (p.active && p.index == index) complete(p);
        }
        for (Reply& rp : replies_) {
            if (!rp.used || rp.index != index) continue;
            send_rsp(rp.req, rp.to, index);
            rp.used = false;
        }
    }

    void on_submit_rsp(const uint8_t* buf, std::size_t len, int64_t now) {
        pitlane::cluster::Head h{};
        pitlane::cluster::SubmitRsp r{};
        if (!pitlane::cluster::unpack_msg(buf, len, h, r)) return;
        Pend* p = find_pending(r.req);
        if (!p) return;
        (void)now;
        if (r.ok) {
            complete(*p);
        } else {
            p->sent_us = 0;  // retry immediately
        }
    }

    void on_quote(const uint8_t* buf, std::size_t len) {
        if (!cfg_.quote_in) return;
        pitlane::cluster::Head h{};
        pitlane::cluster::QuoteMsg m{};
        if (!pitlane::cluster::unpack_msg(buf, len, h, m)) return;
        (void)desk_->quotes.publish(m.quote, 1ull << pitlane::kStratReader);
    }

    // A board snapshot arrives in fixed chunks. One sequence fills the staging
    // buffer; a newer sequence abandons a partial older one.
    void on_snap_chunk(const uint8_t* buf, std::size_t len) {
        if (!cfg_.quote_in) return;
        pitlane::cluster::Head h{};
        SnapChunkMsg m{};
        if (!pitlane::cluster::unpack_msg(buf, len, h, m)) return;
        const std::size_t total = sizeof(pitlane::MarketSnap);
        if (m.total != total || m.len > kSnapChunk) return;
        if (static_cast<std::size_t>(m.off) + m.len > total) return;
        if (m.off % kSnapChunk != 0) return;
        if (m.seq != snap_seq_) {
            snap_seq_ = m.seq;
            snap_have_ = 0;
        }
        std::memcpy(snap_buf_ + m.off, m.data, m.len);
        snap_have_ |= 1u << (m.off / kSnapChunk);
        const uint32_t chunks = static_cast<uint32_t>((total + kSnapChunk - 1) / kSnapChunk);
        const uint32_t full = chunks >= 32 ? 0xFFFFFFFFu : ((1u << chunks) - 1u);
        if ((snap_have_ & full) != full) return;
        pitlane::MarketSnap snap{};
        std::memcpy(&snap, snap_buf_, sizeof snap);
        merge_board(snap);
        snap_have_ = 0;
    }

    // Two feed hosts may each own part of the board. Merge by instrument name
    // instead of replacing the whole snapshot, or the second feed would erase
    // the names the first one published.
    void merge_board(const pitlane::MarketSnap& s) {
        merged_.stamp_us = s.stamp_us;
        merged_.decoded = s.decoded;
        merged_.decode_err = s.decode_err;
        merged_.prints = s.prints;
        merged_.stale = s.stale;
        merged_.crossed = s.crossed;
        merged_.rebuilds = s.rebuilds;
        merged_.fan_sinks = s.fan_sinks;
        merged_.print_n = s.print_n;
        for (uint32_t i = 0; i < s.print_n && i < pitlane::kMarketPrints; ++i) merged_.print[i] = s.print[i];
        for (uint32_t i = 0; i < s.books && i < pitlane::kMarketBooks; ++i) {
            const pitlane::MarketBook& b = s.book[i];
            if (b.name == 0) continue;
            int slot = -1;
            for (uint32_t k = 0; k < pitlane::kMarketBooks; ++k) {
                if (merged_.book[k].name == b.name) {
                    slot = static_cast<int>(k);
                    break;
                }
            }
            if (slot < 0) {
                for (uint32_t k = 0; k < pitlane::kMarketBooks; ++k) {
                    if (merged_.book[k].name == 0) {
                        slot = static_cast<int>(k);
                        break;
                    }
                }
            }
            if (slot < 0) slot = static_cast<int>(i % pitlane::kMarketBooks);
            merged_.book[slot] = b;
        }
        uint32_t books = 0;
        for (uint32_t k = 0; k < pitlane::kMarketBooks; ++k) {
            if (merged_.book[k].name != 0) ++books;
        }
        merged_.books = books;
        // A single feed's sequence carries meaning to the console; keep it when
        // present and fall back to a local counter for an unnumbered snapshot.
        merged_.seq = s.seq != 0 ? s.seq : ++merged_seq_;
        share_->live.publish(merged_);
    }

    void on_seat(const uint8_t* buf, std::size_t len) {
        if (!cfg_.quote_in) return;
        pitlane::cluster::Head h{};
        SeatMsg m{};
        if (!pitlane::cluster::unpack_msg(buf, len, h, m)) return;
        if (m.op == 1) {
            (void)share_->seats.add(m.name, m.code);
        } else if (m.op == 2) {
            (void)share_->seats.remove(m.name);
        }
    }

    void send_board(int64_t now) {
        pitlane::MarketSnap snap{};
        if (!share_->live.read(snap)) return;
        const uint8_t* src = reinterpret_cast<const uint8_t*>(&snap);
        const std::size_t total = sizeof snap;
        for (std::size_t off = 0; off < total; off += kSnapChunk) {
            SnapChunkMsg m{};
            m.seq = snap.seq != 0 ? snap.seq : share_->live.version();
            m.off = static_cast<uint16_t>(off);
            m.total = static_cast<uint16_t>(total);
            m.len = static_cast<uint16_t>(total - off < kSnapChunk ? total - off : kSnapChunk);
            std::memcpy(m.data, src + off, m.len);
            uint8_t out[pitlane::cluster::kMaxFrame];
            std::size_t n = 0;
            if (pitlane::cluster::pack_msg(pitlane::cluster::Msg::SnapChunk, static_cast<uint8_t>(cfg_.node),
                                           now, m, out, sizeof out, &n)) {
                for (int i = 0; i < cfg_.nodes; ++i) {
                    if (i != cfg_.node) (void)mesh_.send(i, out, n);
                }
            }
        }
    }

    void send_seats(int64_t now) {
        const uint32_t n = share_->seats.count();
        if (n > static_cast<uint32_t>(pitlane::kSeatCap)) return;
        for (uint32_t i = 0; i < n; ++i) {
            const pitlane::SeatEntry& e = share_->seats.at(i);
            if (e.name == 0) continue;
            SeatMsg m{};
            m.op = 1;
            m.name = e.name;
            std::memcpy(m.code, e.code, sizeof m.code);
            uint8_t out[pitlane::cluster::kMaxFrame];
            std::size_t used = 0;
            if (pitlane::cluster::pack_msg(pitlane::cluster::Msg::Seat, static_cast<uint8_t>(cfg_.node), now, m,
                                           out, sizeof out, &used)) {
                for (int p = 0; p < cfg_.nodes; ++p) {
                    if (p != cfg_.node) (void)mesh_.send(p, out, used);
                }
            }
        }
    }

    void drain_outbox() {
        pitlane::cluster::Raft<kRaftEntries>::Out out{};
        while (raft_->poll_out(out)) (void)mesh_.send(out.to, out.buf, out.len);
    }

    void feed(int64_t now) {
        // A host that runs the engine trades only while its own node leads. On
        // a follower the intent ring is left untouched, so the engine that lost
        // leadership cannot have its orders forwarded by a standby machine.
        const bool lead_ok = !(cfg_.order_in && cfg_.local_engine && cfg_.engine_hosts > 1) ||
                             raft_->leader() == cfg_.node;
        if (cfg_.order_in && lead_ok) {
            Pend& p = pend_[0];
            if (!p.active) {
                const uint64_t end = desk_->orders.tail();
                while (intent_cur_ < end) {
                    pitlane::Intent in{};
                    const int st = desk_->orders.poll(intent_cur_, kRelayReader, in, false);
                    if (st < 0) break;
                    if (st == 0) {
                        ++intent_cur_;
                        continue;
                    }
                    start(p, EntryKind::Intent, &in, sizeof in, intent_cur_, now);
                    break;
                }
            }
        }
        if (cfg_.order_in && lead_ok) {
            Pend& p = pend_[6];
            if (!p.active) {
                const uint64_t end = desk_->execs.tail();
                while (exec_cur_ < end) {
                    pitlane::ExecNote en{};
                    const int st = desk_->execs.poll(exec_cur_, kRelayReader, en, false);
                    if (st < 0) break;
                    if (st == 0) {
                        ++exec_cur_;
                        continue;
                    }
                    start(p, EntryKind::Exec, &en, sizeof en, exec_cur_, now);
                    break;
                }
            }
        }
        if (cfg_.report_in) {
            Pend& p = pend_[1];
            if (!p.active) {
                const uint64_t end = desk_->reports.tail();
                while (report_cur_ < end) {
                    pitlane::Report r{};
                    const int st = desk_->reports.poll(report_cur_, kRelayReader, r, false);
                    if (st < 0) break;
                    if (st == 0) {
                        ++report_cur_;
                        continue;
                    }
                    start(p, EntryKind::Report, &r, sizeof r, report_cur_, now);
                    break;
                }
            }
        }
        if (cfg_.report_in) {
            Pend& p = pend_[3];
            if (!p.active) {
                const uint64_t end = desk_->ledger_assets.tail();
                while (la_cur_ < end) {
                    pitlane::LedgerAssetNote note{};
                    const int st = desk_->ledger_assets.poll(la_cur_, kRelayReader, note, false);
                    if (st < 0) break;
                    if (st == 0) {
                        ++la_cur_;
                        continue;
                    }
                    start(p, EntryKind::LedgerAsset, &note, sizeof note, la_cur_, now);
                    break;
                }
            }
            Pend& q = pend_[4];
            if (!q.active) {
                const uint64_t end = desk_->ledger_positions.tail();
                while (lp_cur_ < end) {
                    pitlane::LedgerPositionNote note{};
                    const int st = desk_->ledger_positions.poll(lp_cur_, kRelayReader, note, false);
                    if (st < 0) break;
                    if (st == 0) {
                        ++lp_cur_;
                        continue;
                    }
                    start(q, EntryKind::LedgerPosition, &note, sizeof note, lp_cur_, now);
                    break;
                }
            }
        }
        if (cfg_.sub_in) {
            Pend& p = pend_[2];
            if (!p.active) {
                pitlane::SubReq r{};
                if (share_->subs.pop(r)) start(p, EntryKind::Sub, &r, sizeof r, 0, now);
            }
        }
        if (cfg_.quote_out) {
            const uint64_t end = desk_->quotes.tail();
            while (quote_cur_ < end) {
                pitlane::Quote q{};
                const int st = desk_->quotes.poll(quote_cur_, kRelayReader, q, false);
                if (st < 0) break;
                if (st == 0) {
                    ++quote_cur_;
                    continue;
                }
                pitlane::cluster::QuoteMsg m{};
                m.quote = q;
                uint8_t out[pitlane::cluster::kMaxFrame];
                std::size_t n = 0;
                if (pitlane::cluster::pack_msg(pitlane::cluster::Msg::Quote, static_cast<uint8_t>(cfg_.node), now,
                                               m, out, sizeof out, &n)) {
                    for (int i = 0; i < cfg_.nodes; ++i) {
                        if (i != cfg_.node) (void)mesh_.send(i, out, n);
                    }
                }
                (void)desk_->quotes.ack(quote_cur_, kRelayReader);
                ++quote_cur_;
            }
            if (now - last_board_us_ >= 50000) {
                const uint64_t ver = share_->live.version();
                if (ver != board_ver_) {
                    send_board(now);
                    board_ver_ = ver;
                }
                last_board_us_ = now;
            }
            if (now - last_seat_us_ >= 1000000) {
                send_seats(now);
                last_seat_us_ = now;
            }
        }
    }

    void on_gw_state(const uint8_t* buf, std::size_t len) {
        pitlane::cluster::Head h{};
        pitlane::cluster::GwStateMsg m{};
        if (!pitlane::cluster::unpack_msg(buf, len, h, m)) return;
        if (m.node == static_cast<uint32_t>(cfg_.node)) return;
        trading_mp::GwShare row{};
        std::memcpy(row.id, m.id, sizeof row.id);
        row.acct = m.acct;
        row.kind = m.kind;
        row.state = m.state;
        row.stamp_us = m.stamp_us;
        row.node = m.node;
        row.seq = m.seq;
        row.events = m.events;
        row.prints = m.prints;
        row.dropped = m.dropped;
        row.bytes = m.bytes;
        std::memcpy(row.conf, m.conf, sizeof row.conf);
        (void)share_->remote_gw.upsert(row);
    }

    void on_gw_cmd(const uint8_t* buf, std::size_t len) {
        pitlane::cluster::Head h{};
        pitlane::cluster::GwCmdMsg m{};
        if (!pitlane::cluster::unpack_msg(buf, len, h, m)) return;
        if (m.node == static_cast<uint32_t>(cfg_.node)) return;
        trading_mp::GwCmdShare c{};
        std::memcpy(c.id, m.id, sizeof c.id);
        c.action = m.action;
        c.seq = m.seq;
        c.stamp_us = m.stamp_us;
        c.origin = m.node;
        (void)share_->gw_cmds.upsert(c);
    }

    static bool exec_row_same(const trading_mp::ExecLogRow& a, const trading_mp::ExecLogRow& b) noexcept {
        return a.tag == b.tag && a.name == b.name && a.acct == b.acct && a.qty == b.qty &&
               a.stamp_us == b.stamp_us && a.code == b.code && a.kind == b.kind && a.phase == b.phase &&
               a.origin == b.origin && std::strncmp(a.msg, b.msg, sizeof a.msg) == 0;
    }

    // Exercise progress rows are written on the gateway host's shared block.
    // Merge them into every peer's block so the engine console sees the same
    // timeline it would see in a single-host deployment. Rows carry the writer
    // node so only that node forwards them and peers never echo them back.
    void on_exec_log(const uint8_t* buf, std::size_t len) {
        pitlane::cluster::Head h{};
        pitlane::cluster::ExecLogMsg m{};
        if (!pitlane::cluster::unpack_msg(buf, len, h, m)) return;
        if (m.origin == static_cast<uint8_t>(cfg_.node + 1)) return;
        trading_mp::ExecLogRow row{};
        row.tag = m.tag;
        row.name = m.name;
        row.acct = m.acct;
        row.qty = m.qty;
        row.stamp_us = m.stamp_us;
        row.code = m.code;
        row.kind = m.kind;
        row.phase = m.phase;
        row.origin = m.origin;
        std::memcpy(row.msg, m.msg, sizeof row.msg);
        (void)share_->exec_log.upsert(row);
    }

    void feed_exec_log(int64_t now) {
        if (cfg_.nodes <= 1) return;
        if (now - last_exec_scan_us_ < 50000) return;
        last_exec_scan_us_ = now;
        trading_mp::ExecLogRow rows[trading_mp::kExecLogCap]{};
        const int n = share_->exec_log.recent(rows, trading_mp::kExecLogCap);
        const uint8_t local = static_cast<uint8_t>(cfg_.node + 1);
        for (int i = 0; i < n; ++i) {
            const trading_mp::ExecLogRow& row = rows[i];
            if (row.origin != local) continue;
            ExecTrack* t = exec_track(row.tag);
            if (t && exec_row_same(t->row, row)) continue;
            if (t) {
                t->row = row;
            }
            pitlane::cluster::ExecLogMsg m{};
            m.tag = row.tag;
            m.name = row.name;
            m.acct = row.acct;
            m.qty = row.qty;
            m.stamp_us = row.stamp_us;
            m.code = row.code;
            m.kind = row.kind;
            m.phase = row.phase;
            m.origin = row.origin;
            std::memcpy(m.msg, row.msg, sizeof m.msg);
            uint8_t out[pitlane::cluster::kMaxFrame];
            std::size_t used = 0;
            if (!pitlane::cluster::pack_msg(pitlane::cluster::Msg::ExecLog, static_cast<uint8_t>(cfg_.node), now,
                                            m, out, sizeof out, &used)) {
                continue;
            }
            for (int p = 0; p < cfg_.nodes; ++p) {
                if (p != cfg_.node) (void)mesh_.send(p, out, used);
            }
        }
    }

    struct ExecTrack {
        uint64_t tag{0};
        trading_mp::ExecLogRow row{};
    };

    ExecTrack* exec_track(uint64_t tag) {
        for (int i = 0; i < exec_track_n_; ++i) {
            if (exec_track_[i].tag == tag) return &exec_track_[i];
        }
        if (exec_track_n_ < trading_mp::kExecLogCap) {
            ExecTrack& t = exec_track_[exec_track_n_++];
            t.tag = tag;
            return &t;
        }
        ExecTrack& t = exec_track_[exec_track_i_];
        exec_track_i_ = (exec_track_i_ + 1) % trading_mp::kExecLogCap;
        t = ExecTrack{};
        t.tag = tag;
        return &t;
    }

    ExecTrack exec_track_[trading_mp::kExecLogCap]{};
    int exec_track_n_{0};
    int exec_track_i_{0};
    int64_t last_exec_scan_us_{0};

    // ---- per-process configuration RPC -------------------------------------
    //
    // The console cannot write a file on another host. It drops a request in
    // this host's work directory; this daemon relays it to the node that owns
    // the process, and that node's daemon reads or writes its own path and
    // queues a restart on its shared command board. Results travel back the
    // same way and are written as one response file for the console to poll.

    struct ConfRelay {
        bool used{false};
        uint32_t seq{0};
        int64_t start_us{0};
        int64_t last_us{0};
        char qpath[600]{};
    };

    struct ConfAsm {
        bool used{false};
        uint8_t op{0};
        uint8_t key{0};
        uint32_t seq{0};
        uint32_t origin{0};
        uint32_t total{0};
        uint32_t crc{0};
        uint32_t got{0};
        uint32_t mask{0};
        int64_t at_us{0};
        char id[24]{};
        char path[512]{};
        char text[trading_conf::kTextCap]{};
    };

    ConfRelay conf_relay_[8]{};
    ConfAsm conf_asm_[4]{};
    int64_t last_conf_scan_us_{0};

    // A retransmitted restart must not cycle a process twice when only the ack
    // was lost. The console request seq makes that distinguishable.
    struct ConfDone {
        uint32_t origin{0};
        uint32_t seq{0};
        uint8_t op{0};
        uint8_t key{0};
        int64_t at_us{0};
    };
    ConfDone conf_done_[16]{};
    int conf_done_i_{0};

    bool conf_done_once(uint32_t origin, uint32_t seq, uint8_t op, uint8_t key) {
        const int64_t now = now_us();
        for (const ConfDone& d : conf_done_)
            if (d.at_us > 0 && d.origin == origin && d.seq == seq && d.op == op && d.key == key &&
                now - d.at_us < 10000000)
                return false;
        ConfDone& d = conf_done_[conf_done_i_];
        conf_done_i_ = (conf_done_i_ + 1) % 16;
        d = ConfDone{};
        d.origin = origin;
        d.seq = seq;
        d.op = op;
        d.key = key;
        d.at_us = now;
        return true;
    }

    void send_gw_conf_meta(uint8_t to, const pitlane::cluster::GwConfMeta& m) {
        uint8_t out[pitlane::cluster::kMaxFrame];
        std::size_t n = 0;
        if (pitlane::cluster::pack_msg(pitlane::cluster::Msg::GwConf, static_cast<uint8_t>(cfg_.node), now_us(), m,
                                       out, sizeof out, &n))
            (void)mesh_.send(to, out, n);
    }

    void send_gw_conf_chunk(uint8_t to, const pitlane::cluster::GwConfChunk& c) {
        uint8_t out[pitlane::cluster::kMaxFrame];
        std::size_t n = 0;
        if (pitlane::cluster::pack_msg(pitlane::cluster::Msg::GwConf, static_cast<uint8_t>(cfg_.node), now_us(), c,
                                       out, sizeof out, &n))
            (void)mesh_.send(to, out, n);
    }

    // One blob becomes a meta frame and a run of chunks. `op` is the request
    // operation for a request and 0 / 4 for a response.
    void send_gw_conf_blob(uint8_t to, const char* id, const char* path, uint8_t op, uint8_t key, uint8_t status,
                           uint32_t seq, uint32_t origin, const char* msg, const char* text, int len) {
        pitlane::cluster::GwConfMeta m{};
        std::snprintf(m.id, sizeof m.id, "%s", id ? id : "");
        std::snprintf(m.path, sizeof m.path, "%s", path ? path : "");
        m.op = op;
        m.key = key;
        m.status = status;
        m.seq = seq;
        m.origin = origin;
        m.node = to;
        m.total = static_cast<uint32_t>(len > 0 ? len : 0);
        m.crc = trading_conf::crc_of(text, len);
        std::snprintf(m.msg, sizeof m.msg, "%s", msg ? msg : "");
        send_gw_conf_meta(to, m);
        for (int off = 0; off < len; off += pitlane::cluster::kConfChunk) {
            pitlane::cluster::GwConfChunk c{};
            std::snprintf(c.id, sizeof c.id, "%s", id ? id : "");
            c.op = op;
            c.key = key;
            c.seq = seq;
            c.origin = origin;
            c.node = to;
            c.off = static_cast<uint32_t>(off);
            const int take = len - off < pitlane::cluster::kConfChunk ? len - off : pitlane::cluster::kConfChunk;
            c.len = static_cast<uint16_t>(take);
            std::memcpy(c.data, text + off, static_cast<std::size_t>(take));
            send_gw_conf_chunk(to, c);
        }
    }

    void write_conf_rsp(const trading_conf::Rsp& r) {
        char dir[600];
        trading_conf::rpc_dir(work_dir_.c_str(), dir, sizeof dir);
        trading_conf::rpc_mkdir(dir);
        (void)trading_conf::write_rsp(dir, r);
    }

    // A request may only name a file that one of this host's own published
    // process rows reads. Without this check any node could ask the daemon to
    // read or write an arbitrary absolute path.
    static void conf_sibling(const char* base, const char* name, char* out, int cap) noexcept {
        const char* slash = base ? std::strrchr(base, '/') : nullptr;
        if (slash) {
            const int dir = static_cast<int>(slash - base);
            std::snprintf(out, static_cast<std::size_t>(cap), "%.*s/%s", dir, base, name);
        } else {
            std::snprintf(out, static_cast<std::size_t>(cap), "%s", name ? name : "");
        }
    }

    static void role_base_name(const char* id, char* out, int cap) noexcept {
        std::snprintf(out, static_cast<std::size_t>(cap), "%s", id ? id : "");
        char* at = std::strchr(out, '@');
        if (at) *at = 0;
    }

    bool local_role_conf(const char* id, char* sys, int cap, uint8_t* kind) noexcept {
        if (!share_ || !id || !id[0]) return false;
        trading_mp::GwShare rows[trading_mp::kGwCap];
        const int n = share_->local_gw.snapshot(rows, trading_mp::kGwCap);
        for (int i = 0; i < n; ++i) {
            if (std::strcmp(rows[i].id, id) != 0 || !rows[i].conf[0]) continue;
            std::snprintf(sys, static_cast<std::size_t>(cap), "%s", rows[i].conf);
            if (kind) *kind = rows[i].kind;
            return true;
        }
        return false;
    }

    // Resolves the adapter conf of a role from its system conf. The console
    // sends the system path because only the owning host can read it.
    static bool conf_extra_path(const char* system_path, char* out, int cap, char* msg, int msg_cap) {
        out[0] = 0;
        char adapter[32]{};
        char extra[512]{};
        pitlane::trading::adapter_read_conf(system_path, adapter, sizeof adapter, extra, sizeof extra);
        if (!adapter[0]) {
            std::snprintf(msg, static_cast<std::size_t>(msg_cap), "cannot read system conf");
            return false;
        }
        if (!extra[0]) pitlane::trading::adapter_conf_default(system_path, adapter, extra, sizeof extra);
        if (pitlane::trading::adapter_virtual(adapter)) {
            std::snprintf(msg, static_cast<std::size_t>(msg_cap), "no adapter config for %s", adapter);
            return false;
        }
        if (!extra[0]) {
            std::snprintf(msg, static_cast<std::size_t>(msg_cap), "no adapter config");
            return false;
        }
        std::snprintf(out, static_cast<std::size_t>(cap), "%s", extra);
        return true;
    }

    // Validates a request against this host's published row for the process.
    // The console names a path, but only the owning host can decide which files
    // that process actually reads.
    bool conf_request_path(const char* id, uint8_t key, const char* req_path, char* out, int cap,
                           char* msg, int msg_cap) {
        char sys[512]{};
        uint8_t kind = 0;
        if (!local_role_conf(id, sys, sizeof sys, &kind)) {
            std::snprintf(msg, static_cast<std::size_t>(msg_cap), "unknown process");
            return false;
        }
        char base[32]{};
        role_base_name(id, base, sizeof base);
        char main[512]{};
        if (std::strcmp(base, "app-host") == 0) {
            conf_sibling(sys, "apps.conf", main, sizeof main);
        } else if (std::strcmp(base, "collector-host") == 0) {
            conf_sibling(sys, "gateways.conf", main, sizeof main);
        } else {
            std::snprintf(main, sizeof main, "%s", sys);
        }

        if (key == trading_conf::kExtra) {
            const bool venue = kind == static_cast<uint8_t>(pitlane::kGwMd) ||
                               kind == static_cast<uint8_t>(pitlane::kGwTd) ||
                               kind == static_cast<uint8_t>(pitlane::kGwCollector) ||
                               std::strcmp(base, "md") == 0 || std::strcmp(base, "td") == 0 ||
                               std::strcmp(base, "collector") == 0;
            if (!venue) {
                std::snprintf(msg, static_cast<std::size_t>(msg_cap), "no adapter config");
                return false;
            }
            // The console sends the system conf; the adapter path is derived
            // here so the requester never chooses it.
            if (std::strcmp(req_path, sys) != 0 && std::strcmp(req_path, main) != 0) {
                std::snprintf(msg, static_cast<std::size_t>(msg_cap), "path is not a config of this process");
                return false;
            }
            return conf_extra_path(sys, out, cap, msg, msg_cap);
        }
        // Accept the row's published conf as well as the resolved app/collector
        // path, so an older console that sends the system conf still works.
        if (std::strcmp(req_path, main) != 0 && std::strcmp(req_path, sys) != 0) {
            std::snprintf(msg, static_cast<std::size_t>(msg_cap), "path is not a config of this process");
            return false;
        }
        std::snprintf(out, static_cast<std::size_t>(cap), "%s", main);
        return true;
    }

    // Resolves a host-level configuration key on this host. The console never
    // chooses these paths; the owning daemon derives them from its own startup
    // arguments and work directory.
    bool host_conf_path(uint8_t key, char* out, int cap) noexcept {
        if (!out || cap <= 0) return false;
        out[0] = 0;
        switch (key) {
            case trading_conf::kHostSys:
                std::snprintf(out, static_cast<std::size_t>(cap), "%s", cfg_.sys_conf);
                break;
            case trading_conf::kHostGateways:
                conf_sibling(cfg_.ops_conf, "gateways.conf", out, cap);
                break;
            case trading_conf::kHostAccounts:
                conf_sibling(cfg_.ops_conf, "accounts.conf", out, cap);
                break;
            case trading_conf::kHostInstruments:
                conf_sibling(cfg_.ops_conf, "instruments.conf", out, cap);
                break;
            case trading_conf::kHostApps:
                conf_sibling(cfg_.ops_conf, "apps.conf", out, cap);
                break;
            case trading_conf::kHostRoles:
                if (cfg_.roles_conf[0])
                    std::snprintf(out, static_cast<std::size_t>(cap), "%s", cfg_.roles_conf);
                else
                    std::snprintf(out, static_cast<std::size_t>(cap), "%s/cluster_roles.conf", work_dir_.c_str());
                break;
            default:
                return false;
        }
        return out[0] != 0;
    }

    // Applies one request on the owning host. The response is written locally
    // when this node asked, otherwise sent back over the mesh.
    void apply_conf_request(const pitlane::cluster::GwConfMeta& m, const char* text, int len) {
        trading_conf::Rsp r{};
        std::memcpy(r.magic, trading_conf::kRspMagic, sizeof r.magic);
        r.seq = m.seq;
        r.status = 0;
        std::snprintf(r.path, sizeof r.path, "%s", m.path);

        if (trading_conf::host_conf_id(m.id) && m.op != trading_conf::kRestart) {
            char path[512]{};
            bool ok = trading_conf::host_conf_key(m.key) && host_conf_path(m.key, path, sizeof path);
            if (!ok) {
                std::snprintf(r.msg, sizeof r.msg, "unknown host config key");
            } else if (path[0] != '/') {
                ok = false;
                std::snprintf(r.msg, sizeof r.msg, "config path is not absolute");
            } else if (m.op == trading_conf::kSave) {
                if (trading_conf::write_file(path, text, len)) {
                    std::snprintf(r.msg, sizeof r.msg, "saved");
                } else {
                    ok = false;
                    std::snprintf(r.msg, sizeof r.msg, "cannot write %s", path);
                }
            } else if (m.op == trading_conf::kFetch) {
                struct stat st {};
                if (::stat(path, &st) == 0 && st.st_size > trading_conf::kTextCap) {
                    ok = false;
                    std::snprintf(r.msg, sizeof r.msg, "config too large");
                } else {
                    const int n = trading_conf::read_file(path, r.text, trading_conf::kTextCap);
                    if (n < 0) {
                        ok = false;
                        std::snprintf(r.msg, sizeof r.msg, "cannot read %s", path);
                    } else {
                        r.len = static_cast<uint32_t>(n);
                        std::snprintf(r.msg, sizeof r.msg, "ok");
                    }
                }
            } else {
                ok = false;
                std::snprintf(r.msg, sizeof r.msg, "unknown operation");
            }
            if (ok) std::snprintf(r.path, sizeof r.path, "%s", path);
            if (!ok) r.status = 1;
        } else if (m.op == trading_conf::kRestart) {
            char known[512]{};
            if (!local_role_conf(m.id, known, sizeof known, nullptr)) {
                r.status = 1;
                std::snprintf(r.msg, sizeof r.msg, "unknown process");
            } else if (!share_) {
                r.status = 1;
                std::snprintf(r.msg, sizeof r.msg, "no shared board");
            } else {
                // The supervisor, app agent, or the role itself consumes this
                // on the owner's shared board; the console never signals a
                // process on another host directly.
                if (conf_done_once(m.origin, m.seq, m.op, m.key)) trading_mp::mp_gw_cmd_send(share_, m.id, 2);
                std::snprintf(r.msg, sizeof r.msg, "restart queued");
            }
        } else {
            char path[512]{};
            bool ok = conf_request_path(m.id, m.key, m.path, path, sizeof path, r.msg, sizeof r.msg);
            // Only an absolute path is ever read or written. The row publishes
            // an absolute conf, and the derived siblings stay in that directory.
            if (ok && path[0] != '/') {
                ok = false;
                std::snprintf(r.msg, sizeof r.msg, "config path is not absolute");
            }
            if (ok && m.op == trading_conf::kSave) {
                if (trading_conf::write_file(path, text, len)) {
                    std::snprintf(r.msg, sizeof r.msg, "saved");
                } else {
                    ok = false;
                    std::snprintf(r.msg, sizeof r.msg, "cannot write %s", path);
                }
            } else if (ok && m.op == trading_conf::kFetch) {
                struct stat st {};
                if (::stat(path, &st) == 0 && st.st_size > trading_conf::kTextCap) {
                    ok = false;
                    std::snprintf(r.msg, sizeof r.msg, "config too large");
                } else {
                    const int n = trading_conf::read_file(path, r.text, trading_conf::kTextCap);
                    if (n < 0) {
                        ok = false;
                        std::snprintf(r.msg, sizeof r.msg, "cannot read %s", path);
                    } else {
                        r.len = static_cast<uint32_t>(n);
                        std::snprintf(r.msg, sizeof r.msg, "ok");
                    }
                }
            }
            if (ok) std::snprintf(r.path, sizeof r.path, "%s", path);
            if (!ok) r.status = 1;
        }

        if (m.origin == static_cast<uint32_t>(cfg_.node)) {
            write_conf_rsp(r);
        } else {
            const uint8_t reply_op = m.op == trading_conf::kFetch ? 4 : 0;
            send_gw_conf_blob(static_cast<uint8_t>(m.origin), m.id, r.path, reply_op, m.key, r.status, m.seq,
                              static_cast<uint32_t>(cfg_.node), r.msg, r.text, static_cast<int>(r.len));
        }
    }

    ConfAsm* conf_asm_find(uint32_t origin, uint32_t seq, uint8_t op) {
        for (ConfAsm& a : conf_asm_)
            if (a.used && a.seq == seq && a.origin == origin && a.op == op) return &a;
        return nullptr;
    }

    ConfAsm* conf_asm_alloc(uint32_t origin, uint32_t seq, uint8_t op, uint8_t key,
                            const pitlane::cluster::GwConfMeta& m) {
        ConfAsm* a = conf_asm_find(origin, seq, op);
        if (!a) {
            for (ConfAsm& slot : conf_asm_)
                if (!slot.used) a = &slot;
        }
        if (!a) {
            a = &conf_asm_[0];
            for (ConfAsm& slot : conf_asm_)
                if (slot.at_us < a->at_us) a = &slot;
        }
        *a = ConfAsm{};
        a->used = true;
        a->op = op;
        a->key = key;
        a->seq = seq;
        a->origin = origin;
        a->total = m.total;
        a->crc = m.crc;
        a->at_us = now_us();
        std::snprintf(a->id, sizeof a->id, "%s", m.id);
        std::snprintf(a->path, sizeof a->path, "%s", m.path);
        return a;
    }

    void on_gw_conf_meta(const pitlane::cluster::GwConfMeta& m) {
        if (m.node != static_cast<uint32_t>(cfg_.node)) return;
        if (m.op == 0 || m.op == 4) {
            if (m.total == 0) {
                trading_conf::Rsp r{};
                std::memcpy(r.magic, trading_conf::kRspMagic, sizeof r.magic);
                r.seq = m.seq;
                r.status = m.status;
                std::snprintf(r.msg, sizeof r.msg, "%s", m.msg);
                std::snprintf(r.path, sizeof r.path, "%s", m.path);
                write_conf_rsp(r);
                return;
            }
            (void)conf_asm_alloc(m.origin, m.seq, m.op, m.key, m);
            return;
        }
        // A restart or an empty file has no chunks.
        if (m.op == trading_conf::kRestart || m.total == 0) {
            apply_conf_request(m, nullptr, 0);
            return;
        }
        (void)conf_asm_alloc(m.origin, m.seq, m.op, m.key, m);
    }

    void on_gw_conf_chunk(const pitlane::cluster::GwConfChunk& c) {
        if (c.node != static_cast<uint32_t>(cfg_.node)) return;
        ConfAsm* a = conf_asm_find(c.origin, c.seq, c.op);
        if (!a || !a->used) return;
        if (a->total > static_cast<uint32_t>(trading_conf::kTextCap)) return;
        if (c.off >= a->total || c.len > pitlane::cluster::kConfChunk ||
            static_cast<uint32_t>(c.len) > a->total - c.off)
            return;
        const uint32_t bit = 1u << (c.off / pitlane::cluster::kConfChunk);
        if ((a->mask & bit) == 0) {
            std::memcpy(a->text + c.off, c.data, c.len);
            a->got += c.len;
            a->mask |= bit;
        }
        if (a->got < a->total) return;
        if (trading_conf::crc_of(a->text, static_cast<int>(a->total)) != a->crc) {
            a->used = false;
            return;
        }
        if (c.op == 4) {
            trading_conf::Rsp r{};
            std::memcpy(r.magic, trading_conf::kRspMagic, sizeof r.magic);
            r.seq = a->seq;
            r.status = 0;
            std::snprintf(r.msg, sizeof r.msg, "ok");
            std::snprintf(r.path, sizeof r.path, "%s", a->path);
            const uint32_t n = a->total <= static_cast<uint32_t>(trading_conf::kTextCap)
                                   ? a->total
                                   : static_cast<uint32_t>(trading_conf::kTextCap);
            std::memcpy(r.text, a->text, n);
            r.len = n;
            write_conf_rsp(r);
        } else {
            pitlane::cluster::GwConfMeta m{};
            std::snprintf(m.id, sizeof m.id, "%s", a->id);
            std::snprintf(m.path, sizeof m.path, "%s", a->path);
            m.op = a->op;
            m.key = a->key;
            m.seq = a->seq;
            m.origin = a->origin;
            m.node = static_cast<uint32_t>(cfg_.node);
            apply_conf_request(m, a->text, static_cast<int>(a->total));
        }
        a->used = false;
    }

    void on_gw_conf(const uint8_t* buf, std::size_t len) {
        pitlane::cluster::Head h{};
        std::memcpy(&h, buf, sizeof h);
        if (h.len == sizeof(pitlane::cluster::Head) + sizeof(pitlane::cluster::GwConfMeta)) {
            pitlane::cluster::GwConfMeta m{};
            if (pitlane::cluster::unpack_msg(buf, len, h, m)) on_gw_conf_meta(m);
        } else if (h.len == sizeof(pitlane::cluster::Head) + sizeof(pitlane::cluster::GwConfChunk)) {
            pitlane::cluster::GwConfChunk c{};
            if (pitlane::cluster::unpack_msg(buf, len, h, c)) on_gw_conf_chunk(c);
        }
    }

    bool read_conf_req(const char* path, trading_conf::Req& req) {
        const int n = trading_conf::read_file(path, reinterpret_cast<char*>(&req), static_cast<int>(sizeof req));
        if (n != static_cast<int>(sizeof req)) return false;
        return std::memcmp(req.magic, trading_conf::kReqMagic, sizeof req.magic) == 0;
    }

    ConfRelay* conf_relay_find(uint32_t seq) {
        for (ConfRelay& r : conf_relay_)
            if (r.used && r.seq == seq) return &r;
        return nullptr;
    }

    // Watches the console request directory, retransmits until a response is
    // written, and bounds the attempt so a host that is down cannot leave a
    // request spinning forever.
    void feed_conf_rpc(int64_t now) {
        char dir[600];
        trading_conf::rpc_dir(work_dir_.c_str(), dir, sizeof dir);
        trading_conf::rpc_mkdir(dir);

        for (ConfRelay& r : conf_relay_) {
            if (!r.used) continue;
            char rp[600];
            trading_conf::rsp_path(dir, r.seq, rp, sizeof rp);
            if (::access(rp, F_OK) == 0) {
                ::unlink(r.qpath);
                r.used = false;
                continue;
            }
            if (now - r.start_us > 8000000) {
                ::unlink(r.qpath);
                r.used = false;
                continue;
            }
            if (now - r.last_us < 200000) continue;
            trading_conf::Req req{};
            if (!read_conf_req(r.qpath, req)) {
                r.used = false;
                continue;
            }
            send_gw_conf_blob(static_cast<uint8_t>(req.node), req.id, req.path, req.op, req.key, 0, req.seq,
                              static_cast<uint32_t>(cfg_.node), "", req.text, static_cast<int>(req.len));
            r.last_us = now;
        }

        DIR* d = ::opendir(dir);
        if (!d) return;
        while (const dirent* e = ::readdir(d)) {
            if (e->d_name[0] != 'q' || e->d_name[1] != '-') continue;
            const uint32_t seq = static_cast<uint32_t>(std::strtoul(e->d_name + 2, nullptr, 10));
            if (seq == 0 || conf_relay_find(seq)) continue;
            char qp[600];
            std::snprintf(qp, sizeof qp, "%s/%s", dir, e->d_name);
            trading_conf::Req req{};
            if (!read_conf_req(qp, req) || req.seq != seq) continue;

            if (req.node == static_cast<uint32_t>(cfg_.node)) {
                pitlane::cluster::GwConfMeta m{};
                std::snprintf(m.id, sizeof m.id, "%s", req.id);
                std::snprintf(m.path, sizeof m.path, "%s", req.path);
                m.op = req.op;
                m.key = req.key;
                m.seq = req.seq;
                m.origin = static_cast<uint32_t>(cfg_.node);
                m.node = static_cast<uint32_t>(cfg_.node);
                apply_conf_request(m, req.text, static_cast<int>(req.len));
                ::unlink(qp);
                continue;
            }

            ConfRelay* r = nullptr;
            for (ConfRelay& slot : conf_relay_)
                if (!slot.used) r = &slot;
            if (!r) continue;
            *r = ConfRelay{};
            r->used = true;
            r->seq = seq;
            r->start_us = now;
            r->last_us = now;
            std::snprintf(r->qpath, sizeof r->qpath, "%s", qp);
            send_gw_conf_blob(static_cast<uint8_t>(req.node), req.id, req.path, req.op, req.key, 0, req.seq,
                              static_cast<uint32_t>(cfg_.node), "", req.text, static_cast<int>(req.len));
        }
        ::closedir(d);
    }

    // Forwards this host's gateway rows and operator commands. State changes
    // are sent as they happen and once a second regardless, so a daemon that
    // joins late still sees the full layout.
    void feed_gateways(int64_t now) {
        if (cfg_.nodes <= 1) return;
        if (now - last_gw_scan_us_ < 50000) return;
        last_gw_scan_us_ = now;
        const bool full = now - last_gw_full_us_ >= 1000000;
        if (full) last_gw_full_us_ = now;

        trading_mp::GwShare rows[trading_mp::kGwCap];
        const int n = share_->local_gw.snapshot(rows, trading_mp::kGwCap);
        for (int i = 0; i < n; ++i) {
            GwTrack& t = gw_track(rows[i].id);
            if (!full && t.state_seq == rows[i].seq) continue;
            t.state_seq = rows[i].seq;
            pitlane::cluster::GwStateMsg m{};
            std::memcpy(m.id, rows[i].id, sizeof m.id);
            m.acct = rows[i].acct;
            m.kind = rows[i].kind;
            m.state = rows[i].state;
            m.stamp_us = rows[i].stamp_us;
            m.node = static_cast<uint32_t>(cfg_.node);
            m.seq = rows[i].seq;
            m.events = rows[i].events;
            m.prints = rows[i].prints;
            m.dropped = rows[i].dropped;
            m.bytes = rows[i].bytes;
            std::memcpy(m.conf, rows[i].conf, sizeof m.conf);
            uint8_t out[pitlane::cluster::kMaxFrame];
            std::size_t used = 0;
            if (!pitlane::cluster::pack_msg(pitlane::cluster::Msg::GwState, static_cast<uint8_t>(cfg_.node), now, m,
                                            out, sizeof out, &used)) {
                continue;
            }
            for (int p = 0; p < cfg_.nodes; ++p) {
                if (p != cfg_.node) (void)mesh_.send(p, out, used);
            }
        }

        trading_mp::GwCmdShare cmds[trading_mp::kGwCap];
        const int nc = share_->gw_cmds.snapshot(cmds, trading_mp::kGwCap);
        for (int i = 0; i < nc; ++i) {
            if (cmds[i].origin != static_cast<uint32_t>(cfg_.node)) continue;
            GwTrack& t = gw_track(cmds[i].id);
            if (!full && t.cmd_seq == cmds[i].seq) continue;
            t.cmd_seq = cmds[i].seq;
            pitlane::cluster::GwCmdMsg m{};
            std::memcpy(m.id, cmds[i].id, sizeof m.id);
            m.action = cmds[i].action;
            m.seq = cmds[i].seq;
            m.stamp_us = cmds[i].stamp_us;
            m.node = static_cast<uint32_t>(cfg_.node);
            uint8_t out[pitlane::cluster::kMaxFrame];
            std::size_t used = 0;
            if (!pitlane::cluster::pack_msg(pitlane::cluster::Msg::GwCmd, static_cast<uint8_t>(cfg_.node), now, m, out,
                                            sizeof out, &used)) {
                continue;
            }
            for (int p = 0; p < cfg_.nodes; ++p) {
                if (p != cfg_.node) (void)mesh_.send(p, out, used);
            }
        }
    }

    struct GwTrack {
        char id[24]{};
        uint32_t state_seq{0};
        uint32_t cmd_seq{0};
    };

    GwTrack& gw_track(const char* id) {
        for (int i = 0; i < gw_track_n_; ++i) {
            if (std::strncmp(gw_track_[i].id, id, sizeof gw_track_[i].id) == 0) return gw_track_[i];
        }
        if (gw_track_n_ >= trading_mp::kGwCap) return gw_track_[trading_mp::kGwCap - 1];
        GwTrack& t = gw_track_[gw_track_n_++];
        std::snprintf(t.id, sizeof t.id, "%s", id);
        return t;
    }

    void start(Pend& p, EntryKind kind, const void* data, uint32_t len, uint64_t pos, int64_t now) {
        p.active = true;
        p.kind = static_cast<uint8_t>(kind);
        // Encode the kind and the sender so two nodes' first request cannot
        // collide in the leader's dedup table.
        p.req = (static_cast<uint64_t>(kind) << 61) | (static_cast<uint64_t>(cfg_.node) << 59) |
                (next_req_++ & ((1ull << 59) - 1u));
        p.pos = pos;
        p.len = len;
        if (len > 0) std::memcpy(p.data, data, len);
        p.sent_us = now;

        if (raft_->role() == pitlane::cluster::Role::Leader) {
            const int64_t index = raft_->submit(kind, p.data, p.len, now);
            if (index > 0) {
                recent_[recent_head_].req = p.req;
                recent_[recent_head_].index = index;
                recent_head_ = (recent_head_ + 1) % kRecentReqs;
                p.index = index;
                if (index <= raft_->apply_index()) complete(p);
                return;
            }
            p.active = false;
            return;
        }
        broadcast(p, now);
    }

    void broadcast(const Pend& p, int64_t now) {
        pitlane::cluster::Submit m{};
        m.req = p.req;
        m.kind = p.kind;
        m.len = p.len;
        if (p.len > 0) std::memcpy(m.data, p.data, p.len);
        uint8_t out[pitlane::cluster::kMaxFrame];
        std::size_t n = 0;
        if (!pitlane::cluster::pack_msg(pitlane::cluster::Msg::Submit, static_cast<uint8_t>(cfg_.node), now, m, out,
                                        sizeof out, &n)) {
            return;
        }
        for (int i = 0; i < cfg_.nodes; ++i) {
            if (i != cfg_.node) (void)mesh_.send(i, out, n);
        }
    }

    void retry(int64_t now) {
        for (Pend& p : pend_) {
            if (!p.active) continue;
            if (p.sent_us != 0 && now - p.sent_us < cfg_.heartbeat_ms * 1000) continue;
            const bool exec_like = p.kind == static_cast<uint8_t>(EntryKind::Intent) ||
                                   p.kind == static_cast<uint8_t>(EntryKind::Exec);
            if (exec_like && cfg_.local_engine && cfg_.engine_hosts > 1 &&
                raft_->leader() != cfg_.node) {
                continue;
            }
            if (raft_->role() == pitlane::cluster::Role::Leader) {
                if (p.index > 0) {
                    if (p.index <= raft_->apply_index()) complete(p);
                    continue;
                }
                const int64_t index = raft_->submit(static_cast<EntryKind>(p.kind), p.data, p.len, now);
                if (index > 0) {
                    recent_[recent_head_].req = p.req;
                    recent_[recent_head_].index = index;
                    recent_head_ = (recent_head_ + 1) % kRecentReqs;
                    p.index = index;
                    if (index <= raft_->apply_index()) complete(p);
                }
                continue;
            }
            p.sent_us = now;
            broadcast(p, now);
        }
    }

    void complete(Pend& p) {
        if (p.kind == static_cast<uint8_t>(EntryKind::Intent)) {
            (void)desk_->orders.ack(p.pos, kRelayReader);
            intent_cur_ = p.pos + 1;
        } else if (p.kind == static_cast<uint8_t>(EntryKind::Exec)) {
            (void)desk_->execs.ack(p.pos, kRelayReader);
            exec_cur_ = p.pos + 1;
        } else if (p.kind == static_cast<uint8_t>(EntryKind::Report)) {
            (void)desk_->reports.ack(p.pos, kRelayReader);
            report_cur_ = p.pos + 1;
        } else if (p.kind == static_cast<uint8_t>(EntryKind::LedgerAsset)) {
            (void)desk_->ledger_assets.ack(p.pos, kRelayReader);
            la_cur_ = p.pos + 1;
        } else if (p.kind == static_cast<uint8_t>(EntryKind::LedgerPosition)) {
            (void)desk_->ledger_positions.ack(p.pos, kRelayReader);
            lp_cur_ = p.pos + 1;
        }
        p.active = false;
        p.index = 0;
    }

    Pend* find_pending(uint64_t req) {
        for (Pend& p : pend_) {
            if (p.active && p.req == req) return &p;
        }
        return nullptr;
    }

    ClusterCfg cfg_{};
    std::string work_dir_;
    pitlane::Desk* desk_{nullptr};
    trading_mp::MpShare* share_{nullptr};
    pitlane::MapInfo desk_map_{};
    pitlane::MapInfo share_map_{};
    Mesh mesh_{};
    pitlane::cluster::Wal<kRaftEntries>* wal_{new (std::nothrow) pitlane::cluster::Wal<kRaftEntries>()};
    pitlane::cluster::Raft<kRaftEntries>* raft_{new (std::nothrow) pitlane::cluster::Raft<kRaftEntries>()};
    Pend pend_[7]{};
    Recent recent_[kRecentReqs]{};
    Reply replies_[kRecentReqs]{};
    int recent_head_{0};
    uint64_t next_req_{1};
    uint64_t intent_cur_{0};
    uint64_t exec_cur_{0};
    uint64_t report_cur_{0};
    uint64_t la_cur_{0};
    uint64_t lp_cur_{0};
    uint64_t quote_cur_{0};
    uint64_t board_ver_{0};
    int64_t last_board_us_{0};
    int64_t last_seat_us_{0};
    uint64_t snap_seq_{~0ull};
    uint32_t snap_have_{0};
    uint8_t snap_buf_[sizeof(pitlane::MarketSnap)]{};
    pitlane::MarketSnap merged_{};
    uint64_t merged_seq_{0};
    GwTrack gw_track_[trading_mp::kGwCap]{};
    int gw_track_n_{0};
    int64_t last_gw_scan_us_{0};
    int64_t last_gw_full_us_{0};
    RoleSupervisor roles_{};
    std::atomic<int> leader_now_{-1};
    int last_lead_log_{-2};
};

}  // namespace trading_cluster
