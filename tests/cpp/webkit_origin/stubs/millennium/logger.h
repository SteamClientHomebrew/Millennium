#pragma once
#include <format>
#include <string>

struct webkit_origin_test_logger
{
    template <typename... Args> void log(Args&&...) {}
    template <typename... Args> void warn(Args&&...) {}
};

inline webkit_origin_test_logger logger;
#define LOG_ERROR(...) logger.log(__VA_ARGS__)
