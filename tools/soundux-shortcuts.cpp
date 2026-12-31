// Invoked only through pkexec. No service, setuid bit, device grab or permission changes.
#include "../src/core/hotkeys/linux/shortcut_protocol.hpp"
#include <climits>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <pwd.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <systemd/sd-bus.h>
#include <systemd/sd-device.h>
#include <systemd/sd-login.h>
#include <unistd.h>

using namespace Soundux::Shortcuts;

namespace
{
    int openKeyboard(const char *path, uid_t uid)
    {
        constexpr char prefix[] = "/dev/input/by-path/";
        const std::string name(path);
        if (name.rfind(prefix, 0) || name.find('/', sizeof(prefix) - 1) != std::string::npos ||
            name.size() < sizeof(prefix) + 10 || name.compare(name.size() - 10, 10, "-event-kbd"))
            return -1;
        char resolved[PATH_MAX];
        if (!realpath(path, resolved) || strncmp(resolved, "/dev/input/event", 16) ||
            !resolved[16] || strspn(resolved + 16, "0123456789") != strlen(resolved + 16))
            return -1;
        int fd = open(resolved, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
        struct stat st{};
        sd_device *device = nullptr;
        const char *keyboard = nullptr, *seat = nullptr;
        char *session = nullptr, *userSeat = nullptr;
        if (fd < 0 || fstat(fd, &st) || !S_ISCHR(st.st_mode) || major(st.st_rdev) != 13 ||
            sd_device_new_from_devnum(&device, 'c', st.st_rdev) < 0 ||
            sd_device_get_property_value(device, "ID_INPUT_KEYBOARD", &keyboard) < 0 || strcmp(keyboard, "1") ||
            sd_uid_get_display(uid, &session) < 0 || sd_session_is_active(session) <= 0 ||
            sd_session_get_seat(session, &userSeat) < 0)
            return -1;
        if (sd_device_get_property_value(device, "ID_SEAT", &seat) < 0)
            seat = "seat0";
        return strcmp(userSeat, seat) == 0 ? fd : -1;
    }

    bool setFilter(int fd, const std::set<int> &codes)
    {
        constexpr auto width = sizeof(unsigned long) * 8;
        std::array<unsigned long, (KEY_CNT + width - 1) / width> bits{};
        for (int code : codes)
            bits[code / width] |= 1UL << (code % width);
        input_mask mask{EV_KEY, sizeof(bits), reinterpret_cast<uintptr_t>(bits.data())};
        return ioctl(fd, EVIOCSMASK, &mask) == 0;
    }

    // Sample only when a configured chord would otherwise be exact.
    // No unbound key identity is retained or sent to the application.
    bool extraKeysDown(int fd, const std::set<int> &allowed)
    {
        constexpr auto width = sizeof(unsigned long) * 8;
        std::array<unsigned long, (BTN_MISC + width - 1) / width> bits{};
        if (ioctl(fd, EVIOCGKEY(sizeof(bits)), bits.data()) < 0)
            return false;
        for (int code = 1; code < BTN_MISC; ++code)
            if ((bits[code / width] & (1UL << (code % width))) && !allowed.count(code))
                return true;
        return false;
    }

    bool unlocked(sd_bus *bus, const char *path)
    {
        int active = 0, locked = 1;
        auto read = [&](const char *name, int &flag) {
            return sd_bus_get_property_trivial(bus, "org.freedesktop.login1", path,
                "org.freedesktop.login1.Session", name, nullptr, 'b', &flag) >= 0;
        };
        return read("Active", active) && active && read("LockedHint", locked) && !locked;
    }
}

int main(int argc, char **argv)
{
    const char *caller = getenv("PKEXEC_UID");
    ucred peer{};
    socklen_t size = sizeof(peer);
    if (argc != 2 || !caller || geteuid() != 0 ||
        getsockopt(0, SOL_SOCKET, SO_PEERCRED, &peer, &size) || !peer.uid ||
        std::to_string(peer.uid) != caller)
        return 1;
    const auto *user = getpwuid(peer.uid);
    if (!user)
        return 1;
    const auto gid = user->pw_gid;
    int fd = openKeyboard(argv[1], peer.uid);
    // Drop all privilege before accepting bindings or reading any events.
    unsigned long types = 1UL << EV_KEY;
    input_mask typeMask{EV_SYN, sizeof(types), reinterpret_cast<uintptr_t>(&types)};
    if (fd < 0 || setgroups(0, nullptr) || setresgid(gid, gid, gid) ||
        setresuid(peer.uid, peer.uid, peer.uid) || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) ||
        prctl(PR_SET_DUMPABLE, 0) || ioctl(fd, EVIOCSMASK, &typeMask) < 0 || !setFilter(fd, {}))
        return 1;
    char *session = nullptr, *path = nullptr;
    sd_bus *bus = nullptr;
    if (sd_uid_get_display(peer.uid, &session) < 0 ||
        sd_bus_path_encode("/org/freedesktop/login1/session", session, &path) < 0 ||
        sd_bus_open_system(&bus) < 0 || !unlocked(bus, path))
        return 1;

    // Discard anything queued between open and the initial deny-all filter.
    input_event queued{};
    while (read(fd, &queued, sizeof(queued)) == sizeof(queued)) {}
    Matcher matcher;
    Update update{};
    std::set<int> allowed;
    std::set<int> keyboard;
    for (int key = 1; key < BTN_MISC; ++key)
        keyboard.insert(key);
    pollfd fds[] = {{0, POLLIN, 0}, {fd, POLLIN, 0}};
    for (;;)
    {
        if (poll(fds, 2, 1000) < 0 || (fds[0].revents | fds[1].revents) & (POLLHUP | POLLERR | POLLNVAL) ||
            !unlocked(bus, path))
            return 0;
        Match match{};
        if (fds[0].revents & POLLIN)
        {
            allowed.clear();
            if (recv(0, &update, sizeof(update), MSG_TRUNC) != sizeof(update) ||
                !matcher.configure(update, allowed) || !setFilter(fd, allowed))
                return 1;
        }
        else if (fds[1].revents & POLLIN)
        {
            input_event event{};
            if (read(fd, &event, sizeof(event)) != sizeof(event))
                return 1;
            // Only expand the device filter while a shortcut is held.
            const bool previous = matcher.listenForExtras();
            matcher.match(event, match, [&] { return extraKeysDown(fd, allowed); });
            if (previous != matcher.listenForExtras() &&
                !setFilter(fd, matcher.listenForExtras() ? keyboard : allowed))
                return 1;
            if (!match.action)
                continue;
        }
        else
            continue;
        match.generation = update.generation;
        if (send(0, &match, sizeof(match), MSG_NOSIGNAL | MSG_DONTWAIT) != sizeof(match))
            return 1;
    }
}
