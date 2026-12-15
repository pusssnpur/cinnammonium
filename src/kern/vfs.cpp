#include "kern/vfs.h"
#include "common/log.h"

#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <random>
#include <sys/stat.h>
#include <unistd.h>

namespace cinna::kern::vfs {

Vfs::Vfs() {
    fds_[0] = OpenFile{0, 0, "/dev/stdin", false, true};
    fds_[1] = OpenFile{1, 1, "/dev/stdout", false, true};
    fds_[2] = OpenFile{2, 2, "/dev/stderr", false, true};
}

Vfs::~Vfs() {
    for (auto& [gfd, f] : fds_) {
        if (!f.is_stdio && !f.is_virtual_dev && f.host_fd >= 0) {
            ::close(f.host_fd);
        }
    }
}

void Vfs::set_roots(const std::string& rootfs, const std::string& overlay) {
    std::lock_guard<std::mutex> lk(mu_);
    rootfs_ = rootfs;
    overlay_ = overlay;
}

std::string Vfs::normalize_guest_path(const std::string& p) const {
    if (p.empty()) return "/";
    std::filesystem::path norm = std::filesystem::path(p).lexically_normal();
    std::string s = norm.string();
    if (s.empty() || s[0] != '/') s = "/" + s;
    return s;
}

std::string Vfs::resolve_path(const std::string& guest_path, bool for_write) const {
    std::string norm = normalize_guest_path(guest_path);
    if (!overlay_.empty()) {
        std::string ov = overlay_ + norm;
        if (for_write || std::filesystem::exists(ov)) return ov;
    }
    if (!rootfs_.empty()) {
        return rootfs_ + norm;
    }
    return norm;
}

int Vfs::open(const std::string& guest_path, int flags, int mode) {
    std::lock_guard<std::mutex> lk(mu_);
    std::string norm = normalize_guest_path(guest_path);

    if (norm == "/dev/null" || norm == "/dev/zero" || norm == "/dev/urandom" ||
        norm == "/dev/random" || norm == "/dev/cinnammonium-audio" ||
        norm == "/dev/cinnammonium-haptic") {
        int gfd = next_fd_++;
        fds_[gfd] = OpenFile{gfd, -1, norm, true, false};
        return gfd;
    }

    bool for_write = (flags & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC)) != 0;
    std::string host_path = resolve_path(norm, for_write);
    if (for_write) {
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(host_path).parent_path(), ec);
    }

    int hfd = ::open(host_path.c_str(), flags, mode);
    if (hfd < 0) return -1;

    int gfd = next_fd_++;
    fds_[gfd] = OpenFile{gfd, hfd, norm, false, false};
    return gfd;
}

int Vfs::close(int guest_fd) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = fds_.find(guest_fd);
    if (it == fds_.end()) return -1;
    if (!it->second.is_stdio && !it->second.is_virtual_dev && it->second.host_fd >= 0) {
        ::close(it->second.host_fd);
    }
    fds_.erase(it);
    return 0;
}

int64_t Vfs::read(int guest_fd, void* buf, size_t count) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = fds_.find(guest_fd);
    if (it == fds_.end()) return -1;

    const auto& f = it->second;
    if (f.is_virtual_dev) {
        if (f.guest_path == "/dev/null") return 0;
        if (f.guest_path == "/dev/zero") {
            std::memset(buf, 0, count);
            return static_cast<int64_t>(count);
        }
        if (f.guest_path == "/dev/urandom" || f.guest_path == "/dev/random") {
            auto* out = static_cast<uint8_t*>(buf);
            std::random_device rd;
            for (size_t i = 0; i < count; ++i) out[i] = static_cast<uint8_t>(rd());
            return static_cast<int64_t>(count);
        }
        return 0;
    }
    return ::read(f.host_fd, buf, count);
}

int64_t Vfs::pread(int guest_fd, void* buf, size_t count, uint64_t offset) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = fds_.find(guest_fd);
    if (it == fds_.end()) return -1;
    const auto& f = it->second;
    if (f.is_virtual_dev || f.host_fd < 0) return -1;
    return ::pread(f.host_fd, buf, count, static_cast<off_t>(offset));
}

bool Vfs::fstat_size(int guest_fd, uint64_t* size_out) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = fds_.find(guest_fd);
    if (it == fds_.end()) return false;
    const auto& f = it->second;
    if (f.is_virtual_dev || f.host_fd < 0) {
        if (size_out) *size_out = 0;
        return true;
    }
    struct stat st{};
    if (::fstat(f.host_fd, &st) != 0) return false;
    if (size_out) *size_out = static_cast<uint64_t>(st.st_size);
    return true;
}

int64_t Vfs::write(int guest_fd, const void* buf, size_t count) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = fds_.find(guest_fd);
    if (it == fds_.end()) return -1;

    const auto& f = it->second;
    if (f.is_stdio && (guest_fd == 1 || guest_fd == 2)) {
        captured_stdout_.append(static_cast<const char*>(buf), count);
        return static_cast<int64_t>(count);
    }
    if (f.is_virtual_dev) {
        return static_cast<int64_t>(count);
    }
    return ::write(f.host_fd, buf, count);
}

std::string Vfs::take_captured_stdout() {
    std::lock_guard<std::mutex> lk(mu_);
    std::string out = std::move(captured_stdout_);
    captured_stdout_.clear();
    return out;
}

} // namespace cinna::kern::vfs
