// Minimalny adapter logowania DXVK dla natywnych pluginów USD na Linuksie.
// Zastępuje implementację Win32 (log.cpp) wyłącznie na potrzeby USDG/HdRemix.

#include <cstdio>
#include <string>

#include "util/log/log.h"

namespace dxvk {

Logger::Logger(const std::string&, const LogLevel) {}
void Logger::initRtxLog() {}

static void write_log(const char* level, const std::string& message) {
    std::fprintf(stderr, "[usdg][%s] %s\n", level, message.c_str());
}

void Logger::trace(const std::string& message) { write_log("trace", message); }
void Logger::debug(const std::string& message) { write_log("debug", message); }
void Logger::info(const std::string& message) { write_log("info", message); }
void Logger::warn(const std::string& message) { write_log("warn", message); }
void Logger::err(const std::string& message) { write_log("error", message); }

void Logger::log(LogLevel level, const std::string& message) {
    switch (level) {
        case LogLevel::Error: write_log("error", message); break;
        case LogLevel::Warn: write_log("warn", message); break;
        case LogLevel::Info: write_log("info", message); break;
        default: break;
    }
}

LogLevel Logger::getMinLogLevel() { return LogLevel::Warn; }

}
