#pragma once

#include <string>

namespace platform
{
namespace messagebox
{
typedef enum
{
    error,
    warn,
    info,
    question
} level;

inline int show(const std::string&, const std::string&, level)
{
    return 0;
}
} // namespace messagebox
} // namespace platform
