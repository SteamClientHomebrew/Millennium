#pragma once

struct cdp_connector_test_logger
{
    template <typename... Args> void log(Args&&...) {}
    template <typename... Args> void warn(Args&&...) {}
    template <typename... Args> void error(Args&&...) {}
};

inline cdp_connector_test_logger logger;

#define LOG_ERROR(...) logger.error(__VA_ARGS__)
