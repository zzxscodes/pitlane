#include "pitlane/study/parquet.hpp"

#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace pitlane {

bool is_parquet_file(const char* path) noexcept {
    if (!path || !path[0])
        return false;
    const int fd = ::open(path, O_RDONLY);
    if (fd < 0)
        return false;
    struct stat st {};
    if (::fstat(fd, &st) != 0 || st.st_size < 12) {
        ::close(fd);
        return false;
    }
    char head[4] = {};
    char tail[4] = {};
    const off_t tail_off = st.st_size - 4;
    const bool ok = ::pread(fd, head, 4, 0) == 4 && ::pread(fd, tail, 4, tail_off) == 4;
    ::close(fd);
    return ok && std::memcmp(head, "PAR1", 4) == 0 && std::memcmp(tail, "PAR1", 4) == 0;
}

} // namespace pitlane
