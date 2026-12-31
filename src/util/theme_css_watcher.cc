#include "millennium/theme_css_watcher.h"

#include <cerrno>
#include <map>
#include <memory>
#include <poll.h>
#include <stdexcept>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <system_error>
#include <unistd.h>

namespace
{
namespace fs = std::filesystem;

struct watches
{
    int fd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    std::map<int, std::set<std::string, std::less<>>> names;

    ~watches()
    {
        if (fd >= 0) close(fd);
    }

    // Watch directory entries rather than inodes: editors replace files, and
    // generators can publish a whole palette by replacing a directory symlink.
    void add(fs::path path)
    {
        unsigned links = 0;
        fs::path current;
        for (auto part = path.begin(); part != path.end();) {
            current /= *part++;
            std::error_code ec;
            const auto status = fs::symlink_status(current, ec);
            if (part != path.end() && fs::is_directory(status)) continue;

            constexpr auto events = IN_CLOSE_WRITE | IN_CREATE | IN_DELETE | IN_MOVED_TO | IN_MOVED_FROM | IN_MOVE_SELF | IN_ONLYDIR;
            const int wd = inotify_add_watch(fd, current.parent_path().c_str(), events);
            if (wd < 0) {
                if (errno == ENOSPC) throw std::system_error(errno, std::generic_category(), "inotify_add_watch");
                return;
            }
            names[wd].insert(current.filename().native());
            if (!fs::is_symlink(status) || ++links > 40) return;

            auto target = fs::read_symlink(current, ec);
            if (ec) return;
            for (; part != path.end(); ++part) target /= *part;
            path = current.parent_path() / target;
            current.clear();
            part = path.begin();
        }
    }

    bool changed() const
    {
        alignas(inotify_event) char buffer[8192];
        const auto size = read(fd, buffer, sizeof(buffer));
        for (ssize_t pos = 0; pos < size;) {
            const auto& event = *reinterpret_cast<const inotify_event*>(buffer + pos);
            if (event.mask & (IN_Q_OVERFLOW | IN_IGNORED | IN_MOVE_SELF)) return true;
            const auto it = names.find(event.wd);
            if (event.len && it != names.end() && it->second.contains(event.name)) return true;
            pos += sizeof(event) + event.len;
        }
        return false;
    }
};

std::unique_ptr<watches> arm(const platform::theme_css_watcher::paths& files)
{
    auto active = std::make_unique<watches>();
    if (active->fd < 0) throw std::system_error(errno, std::generic_category(), "inotify_init1");
    for (const auto& file : files) active->add(file);
    return active;
}

void run(int stop, std::unique_ptr<watches> active, const platform::theme_css_watcher::paths& files, const std::function<void()>& changed)
{
    while (!active->names.empty()) {
        pollfd fds[] = { { stop, POLLIN, 0 }, { active->fd, POLLIN, 0 } };
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (fds[0].revents || !(fds[1].revents & POLLIN)) return;
        if (!active->changed()) continue;

        // Coalesce a burst of saves. Only cancellation needs to wake us here.
        int ready;
        do {
            ready = poll(fds, 1, 100);
        } while (ready < 0 && errno == EINTR);
        if (ready != 0) return;

        // Re-arm before notifying so a change during the reload isn't lost.
        try {
            active = arm(files);
        } catch (const std::system_error&) {
            // Keep the previous watches if a new descriptor or watch limit
            // is exhausted. A subsequent save can retry the re-arm.
        }
        changed();
    }
}
} // namespace

platform::theme_css_watcher::theme_css_watcher(paths files, std::function<void()> changed)
    : m_stop(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK))
{
    if (m_stop < 0) throw std::system_error(errno, std::generic_category(), "eventfd");
    try {
        auto active = arm(files);
        if (active->names.empty()) throw std::runtime_error("No accessible theme CSS directories");
        m_thread = std::thread(run, m_stop, std::move(active), std::move(files), std::move(changed));
    } catch (...) {
        close(m_stop);
        throw;
    }
}

platform::theme_css_watcher::~theme_css_watcher()
{
    while (eventfd_write(m_stop, 1) < 0 && errno == EINTR) {}
    m_thread.join();
    close(m_stop);
}
