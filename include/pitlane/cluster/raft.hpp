#pragma once

// Fixed-capacity Raft core.
//
// The core owns the replicated log, the election timer, and the leader's
// per-peer replication cursors. It never touches a socket: every outgoing
// message is packed into a fixed outbox that the caller drains, and every
// incoming datagram is fed through on_datagram. That keeps the state machine
// deterministic, so a test can drive three nodes over a virtual clock and a
// lossy in-memory router without any kernel network.
//
// Commit rule: a leader advances commit_index to the highest index that a
// majority of the configured nodes has stored. A follower advances only from
// the leader's commit_index. Entries are applied exactly once, in log order,
// through the apply sink.
//
// There is no allocation after init. Persistence hooks are cold-path callbacks:
// the term/vote change is rare, and one entry append costs one bounded write.

#include "pitlane/cluster/proto.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace pitlane {
namespace cluster {

enum class Role : uint8_t { Follower = 1, Candidate = 2, Leader = 3 };

template <int MaxEntries = 65536>
class Raft {
public:
    static constexpr int kOutCap = 32;
    static constexpr int kMaxNodesV = kMaxNodes;

    struct Out {
        uint8_t to;
        uint16_t len;
        uint8_t buf[kMaxFrame];
    };

    using MetaSink = void (*)(void* user, int64_t term, int64_t voted_for);
    using EntrySink = void (*)(void* user, const Entry& entry);
    using ApplyFn = void (*)(void* user, const Entry& entry);

    void init(int id, int n_nodes, uint64_t seed) noexcept {
        id_ = id < 0 ? 0 : (id >= kMaxNodes ? kMaxNodes - 1 : id);
        n_ = n_nodes < 1 ? 1 : (n_nodes > kMaxNodes ? kMaxNodes : n_nodes);
        quorum_ = n_ / 2 + 1;
        rng_ = static_cast<uint32_t>(seed ^ (static_cast<uint64_t>(id_ + 1) * 0x9E3779B97F4A7C15ull));
        if (rng_ == 0) rng_ = 0x1234567u;
        role_ = Role::Follower;
        term_ = 0;
        voted_for_ = -1;
        leader_ = -1;
        commit_ = 0;
        applied_ = 0;
        count_ = 0;
        snap_index_ = 0;
        snap_term_ = 0;
        votes_ = 0;
        out_head_ = 0;
        out_tail_ = 0;
        started_ = false;
        for (int i = 0; i < kMaxNodes; ++i) {
            next_[i] = 1;
            match_[i] = 0;
            beat_at_[i] = 0;
        }
    }

    void set_timings(int64_t election_min_us, int64_t election_max_us, int64_t heartbeat_us) noexcept {
        if (election_min_us < 1000) election_min_us = 1000;
        if (election_max_us < election_min_us) election_max_us = election_min_us;
        election_min_ = election_min_us;
        election_max_ = election_max_us;
        heartbeat_us_ = heartbeat_us < 1000 ? 1000 : heartbeat_us;
    }

    void set_sinks(MetaSink meta, EntrySink entry, ApplyFn apply, void* user) noexcept {
        meta_ = meta;
        entry_ = entry;
        apply_ = apply;
        user_ = user;
    }

    // Restores durable state before the first tick. Entries must arrive in log
    // order; a malformed or non-contiguous row stops the restore.
    void restore_meta(int64_t term, int64_t voted_for) noexcept {
        term_ = term < 0 ? 0 : term;
        voted_for_ = voted_for;
    }

    bool restore_entry(const Entry& e) noexcept {
        if (e.index != last_index() + 1) return false;
        if (count_ >= static_cast<int64_t>(MaxEntries)) return false;
        log_[count_] = e;
        ++count_;
        return true;
    }

    // One clock step. Fires an election or the next round of heartbeats.
    void tick(int64_t now_us) noexcept {
        if (!started_) {
            started_ = true;
            reset_election(now_us);
            heartbeat_at_ = now_us;
            return;
        }
        if (role_ == Role::Leader) {
            if (now_us >= heartbeat_at_) {
                heartbeat_at_ = now_us + heartbeat_us_;
                for (int p = 0; p < n_; ++p) {
                    if (p == id_) continue;
                    send_append(p, now_us);
                }
            }
            return;
        }
        if (now_us >= election_at_) start_election(now_us);
    }

    // Drains one packed frame. Returns false when the outbox is empty.
    bool poll_out(Out& out) noexcept {
        if (out_head_ == out_tail_) return false;
        out = outbox_[out_head_ % kOutCap];
        ++out_head_;
        return true;
    }

    // Feeds one received datagram. Invalid frames are ignored.
    void on_datagram(const void* data, std::size_t len, int64_t now_us) noexcept {
        if (!data || len < sizeof(Head)) return;
        Head h{};
        std::memcpy(&h, data, sizeof h);
        if (h.magic != kMagic || h.version != kProtoVersion) return;
        if (h.from >= static_cast<uint8_t>(n_)) return;
        switch (static_cast<Msg>(h.type)) {
            case Msg::VoteReq: {
                VoteReq m{};
                if (unpack_msg(data, len, h, m)) on_vote_req(m, static_cast<int>(h.from), now_us);
                break;
            }
            case Msg::VoteRsp: {
                VoteRsp m{};
                if (unpack_msg(data, len, h, m)) on_vote_rsp(m, now_us);
                break;
            }
            case Msg::AppendReq: {
                AppendReq m{};
                if (unpack_msg(data, len, h, m)) on_append_req(m, static_cast<int>(h.from), now_us);
                break;
            }
            case Msg::AppendRsp: {
                AppendRsp m{};
                if (unpack_msg(data, len, h, m)) on_append_rsp(m, static_cast<int>(h.from), now_us);
                break;
            }
            case Msg::Submit:
            case Msg::SubmitRsp:
            case Msg::Quote:
            default:
                break;
        }
    }

    // Leader-only. Returns the assigned log index, or 0 when this node is not
    // the leader (or the slot is full). The entry is not applied until a
    // majority stores it.
    int64_t submit(EntryKind kind, const void* data, uint32_t len, int64_t now_us) noexcept {
        (void)now_us;
        if (role_ != Role::Leader) return 0;
        if (count_ >= static_cast<int64_t>(MaxEntries)) return 0;
        Entry e{};
        if (!entry_fill(e, last_index() + 1, term_, kind, data, len)) return 0;
        log_[count_] = e;
        ++count_;
        match_[id_] = last_index();
        persist_entry(e);
        advance_commit();
        return e.index;
    }

    // ---- state for the caller and for tests ----
    Role role() const noexcept { return role_; }
    int id() const noexcept { return id_; }
    int nodes() const noexcept { return n_; }
    int leader() const noexcept { return role_ == Role::Leader ? id_ : leader_; }
    int64_t term() const noexcept { return term_; }
    int64_t commit_index() const noexcept { return commit_; }
    int64_t apply_index() const noexcept { return applied_; }
    int64_t last_index() const noexcept { return snap_index_ + count_; }
    int64_t snapshot_index() const noexcept { return snap_index_; }
    int64_t last_term() const noexcept { return term_at(last_index()); }
    int64_t voted_for() const noexcept { return voted_for_; }
    int64_t heartbeat_at() const noexcept { return heartbeat_at_; }
    int64_t election_at() const noexcept { return election_at_; }

    // Drops entries up to and including `index`. The apply sink must already
    // have consumed them.
    bool compact(int64_t index) noexcept {
        if (index <= snap_index_ || index > applied_ || index > last_index()) return false;
        snap_term_ = term_at(index);
        const int64_t drop = index - snap_index_;
        const int64_t remain = count_ - drop;
        for (int64_t i = 0; i < remain; ++i) log_[i] = log_[drop + i];
        count_ = remain;
        snap_index_ = index;
        return true;
    }

private:
    void reset_election(int64_t now_us) noexcept {
        const uint32_t span = static_cast<uint32_t>(election_max_ - election_min_ + 1);
        const int64_t wait = election_min_ + static_cast<int64_t>(next_rand() % span);
        election_at_ = now_us + wait;
    }

    uint32_t next_rand() noexcept {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        return rng_;
    }

    int64_t term_at(int64_t index) const noexcept {
        if (index <= 0) return 0;
        if (index <= snap_index_) return index == snap_index_ ? snap_term_ : 0;
        const int64_t k = index - snap_index_ - 1;
        if (k >= count_) return 0;
        return log_[k].term;
    }

    void persist_meta() noexcept {
        if (meta_) meta_(user_, term_, voted_for_);
    }

    void persist_entry(const Entry& e) noexcept {
        if (entry_) entry_(user_, e);
    }

    void become_follower(int64_t term, int64_t now_us) noexcept {
        if (term > term_) {
            term_ = term;
            voted_for_ = -1;
            persist_meta();
        }
        role_ = Role::Follower;
        leader_ = -1;
        votes_ = 0;
        reset_election(now_us);
    }

    void start_election(int64_t now_us) noexcept {
        role_ = Role::Candidate;
        ++term_;
        voted_for_ = id_;
        votes_ = 1;
        leader_ = -1;
        persist_meta();
        reset_election(now_us);
        for (int p = 0; p < n_; ++p) {
            if (p == id_) continue;
            VoteReq m{};
            m.to = static_cast<uint8_t>(p);
            m.term = static_cast<uint32_t>(term_);
            m.last_index = last_index();
            m.last_term = term_at(last_index());
            emit(Msg::VoteReq, p, m, now_us);
        }
        maybe_win(now_us);
    }

    void become_leader(int64_t now_us) noexcept {
        role_ = Role::Leader;
        leader_ = id_;
        heartbeat_at_ = now_us + heartbeat_us_;
        const int64_t last = last_index();
        for (int p = 0; p < kMaxNodes; ++p) {
            next_[p] = last + 1;
            match_[p] = 0;
            beat_at_[p] = now_us;
        }
        match_[id_] = last;
        // A leader advances commit only for an entry from its own term. The
        // no-op is that entry, and it keeps the commit index moving while no
        // business record is pending.
        Entry e{};
        if (count_ < static_cast<int64_t>(MaxEntries) &&
            entry_fill(e, last + 1, term_, EntryKind::Noop, nullptr, 0)) {
            log_[count_] = e;
            ++count_;
            match_[id_] = last_index();
            persist_entry(e);
        }
        for (int p = 0; p < n_; ++p) {
            if (p == id_) continue;
            send_append(p, now_us);
        }
        advance_commit();
    }

    void maybe_win(int64_t now_us) noexcept {
        if (role_ == Role::Candidate && votes_ >= quorum_) become_leader(now_us);
    }

    void on_vote_req(const VoteReq& m, int from, int64_t now_us) noexcept {
        bool granted = false;
        if (m.term >= static_cast<uint32_t>(term_)) {
            if (m.term > static_cast<uint32_t>(term_)) become_follower(m.term, now_us);
            const int64_t last_term = term_at(last_index());
            const bool up_to_date =
                m.last_term > last_term || (m.last_term == last_term && m.last_index >= last_index());
            if (up_to_date && (voted_for_ < 0 || voted_for_ == static_cast<int64_t>(from))) {
                voted_for_ = from;
                persist_meta();
                reset_election(now_us);
                granted = true;
            }
        }
        VoteRsp r{};
        r.to = static_cast<uint8_t>(from);
        r.granted = granted ? 1 : 0;
        r.term = static_cast<uint32_t>(term_);
        emit(Msg::VoteRsp, from, r, now_us);
    }

    void on_vote_rsp(const VoteRsp& m, int64_t now_us) noexcept {
        if (m.term > static_cast<uint32_t>(term_)) {
            become_follower(m.term, now_us);
            return;
        }
        if (role_ != Role::Candidate) return;
        if (m.term != static_cast<uint32_t>(term_)) return;
        if (!m.granted) return;
        ++votes_;
        maybe_win(now_us);
    }

    void on_append_req(const AppendReq& m, int from, int64_t now_us) noexcept {
        if (m.term < static_cast<uint32_t>(term_)) {
            reply_append(from, false, last_index(), now_us);
            return;
        }
        if (m.term > static_cast<uint32_t>(term_)) become_follower(m.term, now_us);
        else if (role_ != Role::Follower) become_follower(term_, now_us);
        leader_ = from;
        reset_election(now_us);

        if (m.prev_index > last_index() || m.prev_index < snap_index_) {
            reply_append(from, false, last_index(), now_us);
            return;
        }
        if (m.prev_index > snap_index_ && term_at(m.prev_index) != m.prev_term) {
            reply_append(from, false, m.prev_index > 0 ? m.prev_index - 1 : 0, now_us);
            return;
        }

        int64_t idx = m.prev_index;
        const uint32_t n = m.n > static_cast<uint32_t>(kMaxBatch) ? static_cast<uint32_t>(kMaxBatch) : m.n;
        for (uint32_t i = 0; i < n; ++i) {
            ++idx;
            const int64_t at = idx - snap_index_ - 1;
            if (at < count_ && log_[at].term == m.entries[i].term) continue;
            if (at < count_) count_ = at;
            if (count_ >= static_cast<int64_t>(MaxEntries)) break;
            Entry e = m.entries[i];
            e.index = idx;
            log_[count_] = e;
            ++count_;
            persist_entry(e);
        }
        if (m.leader_commit > commit_) {
            commit_ = m.leader_commit < last_index() ? m.leader_commit : last_index();
            apply_committed();
        }
        reply_append(from, true, last_index(), now_us);
    }

    void on_append_rsp(const AppendRsp& m, int from, int64_t now_us) noexcept {
        if (m.term > static_cast<uint32_t>(term_)) {
            become_follower(m.term, now_us);
            return;
        }
        if (role_ != Role::Leader) return;
        if (m.term != static_cast<uint32_t>(term_)) return;
        const int p = from;
        if (p < 0 || p >= n_) return;
        if (m.ok) {
            if (m.match_index > match_[p]) match_[p] = m.match_index;
            next_[p] = match_[p] + 1;
            advance_commit();
            return;
        }
        int64_t next = m.hint >= 0 ? m.hint : next_[p] - 1;
        if (next < snap_index_ + 1) next = snap_index_ + 1;
        if (next < 1) next = 1;
        if (next >= next_[p]) next = next_[p] - 1;
        if (next < 1) next = 1;
        next_[p] = next;
        send_append(p, now_us);
    }

    void reply_append(int to, bool ok, int64_t hint, int64_t now_us) noexcept {
        AppendRsp r{};
        r.to = static_cast<uint8_t>(to);
        r.ok = ok ? 1 : 0;
        r.term = static_cast<uint32_t>(term_);
        r.match_index = count_;
        r.hint = hint;
        emit(Msg::AppendRsp, to, r, now_us);
    }

    void advance_commit() noexcept {
        if (role_ != Role::Leader) return;
        int64_t m[kMaxNodes];
        for (int i = 0; i < n_; ++i) m[i] = match_[i];
        // Insertion sort descending; at most three nodes.
        for (int i = 1; i < n_; ++i) {
            const int64_t v = m[i];
            int j = i - 1;
            while (j >= 0 && m[j] < v) {
                m[j + 1] = m[j];
                --j;
            }
            m[j + 1] = v;
        }
        int64_t reached = m[quorum_ - 1];
        if (reached > last_index()) reached = last_index();
        if (reached > commit_) {
            commit_ = reached;
            apply_committed();
        }
    }

    void apply_committed() noexcept {
        while (applied_ < commit_) {
            ++applied_;
            if (applied_ <= snap_index_) continue;
            if (apply_) apply_(user_, log_[applied_ - snap_index_ - 1]);
        }
    }

    void send_append(int peer, int64_t now_us) noexcept {
        int64_t next = next_[peer];
        if (next < snap_index_ + 1) next = snap_index_ + 1;
        if (next < 1) next = 1;
        if (next > last_index() + 1) next = last_index() + 1;

        AppendReq m{};
        m.to = static_cast<uint8_t>(peer);
        m.term = static_cast<uint32_t>(term_);
        m.prev_index = next - 1;
        m.prev_term = term_at(m.prev_index);
        m.leader_commit = commit_;
        uint32_t n = 0;
        for (int64_t i = next; i <= last_index() && n < static_cast<uint32_t>(kMaxBatch); ++i) {
            m.entries[n] = log_[i - snap_index_ - 1];
            ++n;
        }
        m.n = n;
        beat_at_[peer] = now_us;
        emit(Msg::AppendReq, peer, m, now_us);
    }

    template <class T>
    void emit(Msg type, int to, const T& body, int64_t now_us) noexcept {
        if (out_tail_ - out_head_ >= static_cast<uint32_t>(kOutCap)) return;
        Out& slot = outbox_[out_tail_ % kOutCap];
        std::size_t n = 0;
        if (!pack_msg(type, static_cast<uint8_t>(id_), now_us, body, slot.buf, sizeof slot.buf, &n)) return;
        slot.to = static_cast<uint8_t>(to);
        slot.len = static_cast<uint16_t>(n);
        ++out_tail_;
    }

    Entry log_[MaxEntries]{};
    int64_t count_{0};
    int64_t snap_index_{0};
    int64_t snap_term_{0};
    int64_t commit_{0};
    int64_t applied_{0};
    int64_t term_{0};
    int64_t voted_for_{-1};
    int64_t leader_{-1};
    int id_{0};
    int n_{1};
    int quorum_{1};
    Role role_{Role::Follower};
    uint32_t rng_{1};
    int64_t election_min_{150000};
    int64_t election_max_{300000};
    int64_t heartbeat_us_{50000};
    int64_t election_at_{0};
    int64_t heartbeat_at_{0};
    int64_t beat_at_[kMaxNodes]{};
    int64_t next_[kMaxNodes]{};
    int64_t match_[kMaxNodes]{};
    int votes_{0};
    bool started_{false};
    uint32_t out_head_{0};
    uint32_t out_tail_{0};
    Out outbox_[kOutCap]{};
    MetaSink meta_{nullptr};
    EntrySink entry_{nullptr};
    ApplyFn apply_{nullptr};
    void* user_{nullptr};
};

}  // namespace cluster
}  // namespace pitlane
