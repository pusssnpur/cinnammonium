#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace cinna::kern::vfs {

struct OpenFile {
    int guest_fd = -1;
    int host_fd = -1;
    std::string guest_path;
    bool is_virtual_dev = false;
    bool is_stdio = false;
};

// Virtual filesystem: read-only firmware rootfs + writable overlay + virtual /dev nodes.
class Vfs {
public:
    Vfs();
    ~Vfs();

    void set_roots(const std::string& rootfs, const std::string& overlay);
    std::string resolve_path(const std::string& guest_path, bool for_write = false) const;

    int open(const std::string& guest_path, int flags, int mode);
    int close(int guest_fd);
    int64_t read(int guest_fd, void* buf, size_t count);
    int64_t pread(int guest_fd, void* buf, size_t count, uint64_t offset);
    int64_t write(int guest_fd, const void* buf, size_t count);
    bool fstat_size(int guest_fd, uint64_t* size_out);

    // Capture stdout/stderr output for tests & iOS console UI.
    std::string take_captured_stdout();

private:
    std::string normalize_guest_path(const std::string& p) const;

    mutable std::mutex mu_;
    std::string rootfs_;
    std::string overlay_;
    int next_fd_ = 3;
    std::unordered_map<int, OpenFile> fds_;
    std::string captured_stdout_;
};

} // namespace cinna::kern::vfs
