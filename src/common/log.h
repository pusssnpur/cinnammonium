#pragma once

#include <cstdarg>
#include <cstdio>

namespace cinna::log {

enum class Level : int {
    Error = 0,
    Warn  = 1,
    Info  = 2,
    Debug = 3,
    Trace = 4,
};

void set_level(Level lvl);
Level get_level();
void write(Level lvl, const char* tag, const char* fmt, ...) __attribute__((format(printf, 3, 4)));

#define CINNA_LOGE(tag, ...) ::cinna::log::write(::cinna::log::Level::Error, tag, __VA_ARGS__)
#define CINNA_LOGW(tag, ...) ::cinna::log::write(::cinna::log::Level::Warn,  tag, __VA_ARGS__)
#define CINNA_LOGI(tag, ...) ::cinna::log::write(::cinna::log::Level::Info,  tag, __VA_ARGS__)
#define CINNA_LOGD(tag, ...) ::cinna::log::write(::cinna::log::Level::Debug, tag, __VA_ARGS__)
#define CINNA_LOGT(tag, ...) ::cinna::log::write(::cinna::log::Level::Trace, tag, __VA_ARGS__)

} // namespace cinna::log
