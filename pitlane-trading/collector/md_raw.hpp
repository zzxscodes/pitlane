#pragma once

// 原始行情落盘：定长二进制帧日志。
//
// 采集器把柜台回调里的原始字段原样写下来，不做任何交易链路处理：每个深度
// 快照一条 event，每次由累计量差重建出的成交一条 print；某个品种第一次出现
// 时先写一条 inst 记录，离线读取不依赖外部合约表。
//
// 布局是 packed 且定长，读端可以直接按 record_bytes 顺序映射；改动布局必须
// bump kMdRawVersion。写线程按交易日切文件（夜盘跨日会自动开新文件），持续
// 写入 .tmp，周期 fdatasync，close() 时才原子改名，因此读端永远看不到半个文件。

#include "pitlane/util/hint.hpp"
#include "pitlane/util/sendjoin.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>

namespace pitlane {

inline constexpr uint16_t kMdRawVersion = 1;
inline constexpr uint8_t kMdRawEvent = 1; // 一笔深度快照
inline constexpr uint8_t kMdRawPrint = 2; // 一笔重建成交
inline constexpr uint8_t kMdRawInst = 3;  // 品种映射（name -> code）
inline constexpr int kMdRawNames = 1025; // InstMap 编号上限 1024，含边界

#pragma pack(push, 1)

struct MdRawHeader {
    char magic[4]; // "PLMD"
    uint16_t version;
    uint16_t header_bytes;
    uint32_t record_bytes;
    int64_t created_us;
    char collector[64];
    char reserved[64];
};

// 三种记录共用同一个定长结构。event 用原始字段区，print 用成交区，inst 只用
// name/instrument/exchange。未使用的字段保持 0，读端按 kind 解释。
struct MdRawRecord {
    uint8_t kind;
    uint8_t pad0[3];
    uint32_t name;
    uint32_t seq; // event: 该品种第几次快照；print: 所归属的快照序号
    int64_t recv_us;      // 回调线程收到的墙钟时间
    int64_t recv_mono_us; // 同一时刻的单调时钟，避免系统时间跳变
    int64_t exch_us;
    int64_t local_us;
    char instrument[32];
    char exchange[16];
    char trading_day[9];
    char action_day[9];
    char update_time[9];
    int32_t update_ms;
    uint8_t status;
    uint8_t n_bid;
    uint8_t n_ask;
    uint8_t crossed;
    double last_px;
    double pre_settle;
    double pre_close;
    double open_px;
    double high_px;
    double low_px;
    double volume;
    double turnover;
    double open_interest;
    double upper_limit;
    double lower_limit;
    double bid_px[5];
    double bid_qty[5];
    double ask_px[5];
    double ask_qty[5];
    int64_t print_px;
    int64_t print_qty;
    int64_t print_volume;
    int64_t print_turnover;
    uint8_t aggressor;
    uint8_t last;
    uint8_t pad1[6];
};

#pragma pack(pop)

// 单写者（行情回调）→ 单写线程。环满时丢帧并计数，热路径不阻塞、不分配。
class MdRawTape {
public:
    static constexpr uint32_t kRing = 8192;
    static constexpr uint32_t kRecordBytes = sizeof(MdRawRecord);

    MdRawTape() = default;
    ~MdRawTape();
    MdRawTape(const MdRawTape&) = delete;
    MdRawTape& operator=(const MdRawTape&) = delete;

    // 输出到 <dir>/<collector>/<trading_day>/。目录按需创建，flush_ms 控制
    // fdatasync 的间隔。open 之后第一帧数据到达才真正建文件。
    bool open(const char* dir, const char* collector, int flush_ms) noexcept;
    void close() noexcept;

    PITLANE_HOT bool note(const MdRawRecord& r) noexcept;

    bool active() const noexcept { return running_.load(std::memory_order_acquire) != 0; }
    const char* dir() const noexcept { return dir_; }
    const char* current_path() const noexcept { return final_path_; }
    uint64_t events() const noexcept { return events_.load(std::memory_order_relaxed); }
    uint64_t prints() const noexcept { return prints_.load(std::memory_order_relaxed); }
    uint64_t dropped() const noexcept { return dropped_.load(std::memory_order_relaxed); }
    uint64_t bytes() const noexcept { return bytes_.load(std::memory_order_relaxed); }

private:
    static void* thread_main(void* self);
    bool write_record(MdRawRecord& r) noexcept; // writer thread only
    bool rotate(const char* day, int64_t now_us) noexcept;
    bool open_file(const char* day, int64_t now_us) noexcept;
    void close_file(bool rename_it) noexcept;
    void maybe_sync(int64_t now_us) noexcept;

    SendJoinRing<MdRawRecord, kRing>* ring_{nullptr};
    std::FILE* fp_{nullptr};
    void* thr_{nullptr};
    std::atomic<uint8_t> running_{0};
    std::atomic<uint64_t> events_{0};
    std::atomic<uint64_t> prints_{0};
    std::atomic<uint64_t> dropped_{0};
    std::atomic<uint64_t> bytes_{0};

    char dir_[512]{};       // <base>/<collector>
    char collector_[64]{};
    char day_[9]{};
    char tmp_path_[1024]{};
    char final_path_[1024]{};
    int flush_ms_{1000};
    int64_t last_sync_us_{0};
    uint32_t file_seq_{0};
    bool dirty_{false};
    uint32_t seq_[kMdRawNames]{}; // writer thread only
    uint8_t known_[kMdRawNames]{}; // writer thread only
};

} // namespace pitlane
