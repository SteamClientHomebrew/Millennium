#pragma once

#include <filesystem>
#include <functional>
#include <set>
#include <thread>

namespace platform
{
/** One inotify instance for the active theme's declared stylesheets. */
class theme_css_watcher
{
  public:
    using paths = std::set<std::filesystem::path>;
    theme_css_watcher(paths files, std::function<void()> changed);
    ~theme_css_watcher();

    theme_css_watcher(const theme_css_watcher&) = delete;
    theme_css_watcher& operator=(const theme_css_watcher&) = delete;

  private:
    int m_stop;
    std::thread m_thread;
};
} // namespace platform
