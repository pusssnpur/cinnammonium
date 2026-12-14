#include "common/log.h"
#include <atomic>
#include <mutex>

namespace cinna::log {

namespace {
std::atomic<int> g_level{static_cast<int>(Level::Info)};
std::mutex g_log_mu;

const char* level_str(Level l) {
    switch (l) {
        case Level::Error: return "E";
        case Level::Warn:  return "W";
        case Level::Info:  return "I";
        case Level::Debug: return "D";
        case Level::Trace: return "T";
    }
    return "?";
}
} // namespace

void set_level(Level lvl) {
    g_level.store(static_cast<int>(lvl), std::memory_order_relaxed);
}

Level get_level() {
    return static_cast<Level>(g_level.load(std::memory_order_relaxed));
}

void write(Level lvl, const char* tag, const char* fmt, ...) {
    if (static_cast<int>(lvl) > g_level.load(std::memory_order_relaxed)) {
        return;
    }
    std::lock_guard<std::mutex> lk(g_log_mu);
    std::fprintf(stderr, "[%s][%s] ", level_str(lvl), tag ? tag : "core");
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fputc('\n', stderr);
}

} // namespace cinna::log
