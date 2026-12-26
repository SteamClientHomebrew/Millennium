#pragma once

#include <cstdint>
#include <string>

struct cdp_reconnect_test_logger
{
    template <typename... Args> void log(Args&&...) {}
    template <typename... Args> void warn(Args&&...) {}
    template <typename... Args> void error(Args&&...) {}
};

inline cdp_reconnect_test_logger logger;

#define LOG_ERROR(...) logger.error(__VA_ARGS__)

inline void InfoToLogger(const std::string&, const std::string&, bool = false, uint64_t = 0, const std::string& = "", int = 0) {}
inline void WarnToLogger(const std::string&, const std::string&, bool = false, uint64_t = 0, const std::string& = "", int = 0) {}
inline void ErrorToLogger(const std::string&, const std::string&, bool = false, uint64_t = 0, const std::string& = "", int = 0) {}
