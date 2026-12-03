#include "collector/md_raw.hpp"

#include <cerrno>
#include <cstring>
#include <ctime>
#include <new>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

namespace pitlane {
namespace {

int64_t now_us() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000ll + ts.tv_nsec / 1000;
}

// 递归建目录。路径可能相对也可能绝对，逐级 mkdir，已存在视为成功。
bool mkdir_p(const char* path) noexcept {
    if (!path || !path[0]) return false;
    char tmp[512];
    std::snprintf(tmp, sizeof tmp, "%s", path);
    std::size_t n = std::strlen(tmp);
    while (n > 1 && tmp[n - 1] == '/') tmp[--n] = 0;
    if (!tmp[0]) return false;
    for (char* p = tmp + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = 0;
        if (::mkdir(tmp, 0755) != 0 && errno != EEXIST) return false;
        *p = '/';
    }
    return ::mkdir(tmp, 0755) == 0 || errno == EEXIST;
}

} // namespace

MdRawTape::~MdRawTape() { close(); }

bool MdRawTape::open(const char* dir, const char* collector, int flush_ms) noexcept {
    if (active()) return false;
    if (!dir || !dir[0] || !collector || !collector[0]) return false;
    if (std::strlen(dir) + std::strlen(collector) + 2 > sizeof dir_) return false;

    std::snprintf(dir_, sizeof dir_, "%s/%s", dir, collector);
    std::snprintf(collector_, sizeof collector_, "%s", collector);
    if (!mkdir_p(dir_)) {
        dir_[0] = 0;
        collector_[0] = 0;
        return false;
    }
    if (flush_ms < 10) flush_ms = 10;
    if (flush_ms > 60000) flush_ms = 60000;
    flush_ms_ = flush_ms;

    ring_ = new (std::nothrow) SendJoinRing<MdRawRecord, kRing>();
    if (!ring_) {
        dir_[0] = 0;
        collector_[0] = 0;
        return false;
    }
    events_.store(0, std::memory_order_relaxed);
    prints_.store(0, std::memory_order_relaxed);
    dropped_.store(0, std::memory_order_relaxed);
    bytes_.store(0, std::memory_order_relaxed);
    day_[0] = 0;
    tmp_path_[0] = 0;
    final_path_[0] = 0;
    fp_ = nullptr;
    dirty_ = false;
    file_seq_ = 0;
    last_sync_us_ = 0;
    std::memset(seq_, 0, sizeof seq_);
    std::memset(known_, 0, sizeof known_);

    running_.store(1, std::memory_order_release);
    auto* thr = new (std::nothrow) pthread_t;
    if (!thr || pthread_create(thr, nullptr, &MdRawTape::thread_main, this) != 0) {
        running_.store(0, std::memory_order_release);
        delete thr;
        delete ring_;
        ring_ = nullptr;
        dir_[0] = 0;
        collector_[0] = 0;
        return false;
    }
    thr_ = thr;
    return true;
}

void MdRawTape::close() noexcept {
    running_.store(0, std::memory_order_release);
    if (thr_) {
        pthread_join(*static_cast<pthread_t*>(thr_), nullptr);
        delete static_cast<pthread_t*>(thr_);
        thr_ = nullptr;
    }
    if (ring_) {
        MdRawRecord r;
        while (ring_->try_pop(r)) {
            if (!write_record(r)) dropped_.fetch_add(1, std::memory_order_relaxed);
        }
    }
    close_file(true);
    delete ring_;
    ring_ = nullptr;
    dir_[0] = 0;
    collector_[0] = 0;
    day_[0] = 0;
    tmp_path_[0] = 0;
    final_path_[0] = 0;
}

PITLANE_HOT bool MdRawTape::note(const MdRawRecord& r) noexcept {
    if (PITLANE_UNLIKELY(!ring_ || !running_.load(std::memory_order_relaxed))) return false;
    if (PITLANE_UNLIKELY(!ring_->try_push(r))) {
        dropped_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    return true;
}

bool MdRawTape::write_record(MdRawRecord& r) noexcept {
    if (r.name >= static_cast<uint32_t>(kMdRawNames)) return false;
    const char* day = r.trading_day[0] ? r.trading_day : "00000000";
    if (!fp_ || std::strcmp(day, day_) != 0) {
        if (!rotate(day, now_us())) return false;
    }
    // 每个品种在文件里第一次出现时补一条映射，夜盘换日后的新文件同样会补。
    if (r.name != 0 && !known_[r.name]) {
        MdRawRecord m{};
        m.kind = kMdRawInst;
        m.name = r.name;
        m.recv_us = r.recv_us;
        m.recv_mono_us = r.recv_mono_us;
        m.exch_us = r.exch_us;
        m.local_us = r.local_us;
        std::memcpy(m.instrument, r.instrument, sizeof m.instrument);
        std::memcpy(m.exchange, r.exchange, sizeof m.exchange);
        std::memcpy(m.trading_day, day, sizeof m.trading_day);
        if (std::fwrite(&m, sizeof m, 1, fp_) != 1) return false;
        bytes_.fetch_add(sizeof m, std::memory_order_relaxed);
        known_[r.name] = 1;
    }
    if (r.kind == kMdRawEvent) {
        r.seq = ++seq_[r.name];
    } else if (r.kind == kMdRawPrint) {
        r.seq = seq_[r.name];
    }
    if (std::fwrite(&r, sizeof r, 1, fp_) != 1) return false;
    if (r.kind == kMdRawPrint) {
        prints_.fetch_add(1, std::memory_order_relaxed);
    } else {
        events_.fetch_add(1, std::memory_order_relaxed);
    }
    bytes_.fetch_add(sizeof r, std::memory_order_relaxed);
    dirty_ = true;
    return true;
}

bool MdRawTape::rotate(const char* day, int64_t stamp_us) noexcept {
    close_file(true);

    char day_dir[560];
    std::snprintf(day_dir, sizeof day_dir, "%s/%.8s", dir_, day);
    if (!mkdir_p(day_dir)) return false;

    std::memset(known_, 0, sizeof known_);
    std::memset(seq_, 0, sizeof seq_);
    std::snprintf(day_, sizeof day_, "%.8s", day);

    char stamp[32];
    struct tm tmv{};
    const time_t sec = static_cast<time_t>(stamp_us / 1000000);
    if (!::localtime_r(&sec, &tmv)) std::memset(&tmv, 0, sizeof tmv);
    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tmv);

    ++file_seq_;
    std::snprintf(tmp_path_, sizeof tmp_path_, "%s/%.8s-%s-%d-%u.plmd.tmp", day_dir, day, stamp,
                  static_cast<int>(::getpid()), static_cast<unsigned>(file_seq_));
    const std::size_t n = std::strlen(tmp_path_);
    if (n <= 4 || n >= sizeof final_path_) return false;
    std::memcpy(final_path_, tmp_path_, n - 4);
    final_path_[n - 4] = 0;

    fp_ = std::fopen(tmp_path_, "wb");
    if (!fp_) {
        tmp_path_[0] = 0;
        final_path_[0] = 0;
        return false;
    }
    MdRawHeader h{};
    h.magic[0] = 'P';
    h.magic[1] = 'L';
    h.magic[2] = 'M';
    h.magic[3] = 'D';
    h.version = kMdRawVersion;
    h.header_bytes = static_cast<uint16_t>(sizeof h);
    h.record_bytes = static_cast<uint32_t>(sizeof(MdRawRecord));
    h.created_us = stamp_us;
    std::snprintf(h.collector, sizeof h.collector, "%s", collector_);
    if (std::fwrite(&h, sizeof h, 1, fp_) != 1) {
        std::fclose(fp_);
        fp_ = nullptr;
        std::remove(tmp_path_);
        tmp_path_[0] = 0;
        final_path_[0] = 0;
        return false;
    }
    bytes_.fetch_add(sizeof h, std::memory_order_relaxed);
    last_sync_us_ = stamp_us;
    dirty_ = false;
    return true;
}

void MdRawTape::close_file(bool rename_it) noexcept {
    if (!fp_) return;
    std::fflush(fp_);
    (void)::fdatasync(::fileno(fp_));
    std::fclose(fp_);
    fp_ = nullptr;
    if (tmp_path_[0] && final_path_[0]) {
        if (rename_it) {
            if (::rename(tmp_path_, final_path_) != 0) std::remove(tmp_path_);
        } else {
            std::remove(tmp_path_);
        }
    }
}

void MdRawTape::maybe_sync(int64_t stamp_us) noexcept {
    if (!fp_ || !dirty_) return;
    const int64_t interval = static_cast<int64_t>(flush_ms_) * 1000;
    if (last_sync_us_ != 0 && stamp_us - last_sync_us_ < interval) return;
    std::fflush(fp_);
    (void)::fdatasync(::fileno(fp_));
    last_sync_us_ = stamp_us;
    dirty_ = false;
}

void* MdRawTape::thread_main(void* self) {
    auto* tape = static_cast<MdRawTape*>(self);
    MdRawRecord r;
    for (;;) {
        bool got = false;
        while (tape->ring_ && tape->ring_->try_pop(r)) {
            if (!tape->write_record(r)) tape->dropped_.fetch_add(1, std::memory_order_relaxed);
            got = true;
        }
        if (tape->fp_) std::fflush(tape->fp_);
        tape->maybe_sync(now_us());
        if (got) continue;
        if (!tape->running_.load(std::memory_order_acquire)) break;
        timespec ts{0, 200000};
        nanosleep(&ts, nullptr);
    }
    return nullptr;
}

} // namespace pitlane
