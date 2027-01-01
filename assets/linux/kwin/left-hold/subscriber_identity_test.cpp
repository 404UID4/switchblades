// SPDX-License-Identifier: MIT

#include "subscriber_identity.h"

#include <sys/socket.h>
#include <sys/wait.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string_view>

namespace fs = std::filesystem;

static void require(bool ok, const char *message)
{
    if (!ok) {
        throw std::runtime_error(message);
    }
}

class TestRoot
{
    const Switchblade::SubscriberIdentity::FileDescriptor m_buildDir;

public:
    TestRoot()
        : m_buildDir(open(fs::canonical("/proc/self/exe").parent_path().c_str(),
                          O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC))
    {
        require(Switchblade::SubscriberIdentity::trustedDirectory(m_buildDir.get(), getuid()),
                "use a build directory owned by the test user without group or other write access");
        // Keep creation, execution and cleanup relative to the same checked directory, even if renamed.
        path = "/proc/self/fd/" + std::to_string(m_buildDir.get()) + "/switchblade-subscriber-XXXXXX";
        require(mkdtemp(path.data()), "could not create a temporary install root");
    }

    ~TestRoot()
    {
        std::error_code error;
        fs::remove_all(path, error);
    }

    std::string path;
};

class FixtureProcess
{
public:
    explicit FixtureProcess(const fs::path &executable)
    {
        int sockets[2];
        require(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0, "could not create fixture socket");
        const std::string peerSocket = std::to_string(sockets[1]);
        m_pid = fork();
        if (m_pid == 0) {
            close(sockets[0]);
            if (fcntl(sockets[1], F_SETFD, 0) == 0) {
                execl(executable.c_str(), executable.c_str(), "--fixture", peerSocket.c_str(), nullptr);
            }
            _exit(EXIT_FAILURE);
        }

        close(sockets[1]);
        m_socket = sockets[0];
        char ready;
        if (m_pid < 0 || read(m_socket, &ready, 1) != 1) {
            stop();
            throw std::runtime_error("could not start fixture executable");
        }
    }

    ~FixtureProcess() { stop(); }

    FixtureProcess(const FixtureProcess &) = delete;
    FixtureProcess &operator=(const FixtureProcess &) = delete;

    pid_t pid() const { return m_pid; }

private:
    void stop()
    {
        close(m_socket);
        if (m_pid > 0) {
            while (waitpid(m_pid, nullptr, 0) == -1 && errno == EINTR) {
            }
        }
    }

    pid_t m_pid;
    int m_socket;
};

static void installFixture(const fs::path &path)
{
    fs::copy_file("/proc/self/exe", path);
    fs::permissions(path, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec
                    | fs::perms::others_read | fs::perms::others_exec);
}

static void testSubscriberIdentity()
{
    const TestRoot root;
    constexpr auto shared = fs::perms::group_all | fs::perms::others_all;
    require((fs::status(root.path).permissions() & shared) == fs::perms::none, "fixture root is not private");
    const auto bin = fs::path(root.path) / "usr/bin";
    const auto installed = bin / "switchblade";
    const auto otherBin = fs::path(root.path) / "elsewhere";
    const auto namesake = otherBin / "switchblade";
    fs::create_directories(bin);
    fs::create_directory(otherBin);
    // A private test tree uses the current user in place of the system's root owner.
    fs::permissions(bin.parent_path(), fs::perms::owner_all);
    fs::permissions(bin, fs::perms::owner_all);
    const auto matches = [&](pid_t pid) {
        return Switchblade::SubscriberIdentity::matchesInstalledExecutable(pid, root.path.c_str(), getuid());
    };

    installFixture(namesake);
    const FixtureProcess other(namesake);
    require(!matches(other.pid()), "accepted a caller without an installed executable");

    installFixture(installed);
    const FixtureProcess original(installed);
    require(matches(original.pid()), "rejected the installed executable");
    require(!matches(other.pid()), "accepted a same-named copy of the installed executable");
    require(!matches(0), "accepted missing process credentials");
    const uid_t differentOwner = getuid() == 0 ? 1 : 0;
    require(!Switchblade::SubscriberIdentity::matchesInstalledExecutable(original.pid(), root.path.c_str(), differentOwner),
            "accepted an install owned by a different user");

    fs::permissions(installed, fs::perms::group_write, fs::perm_options::add);
    require(!matches(original.pid()), "accepted a group-writable executable");
    fs::permissions(installed, fs::perms::group_write, fs::perm_options::remove);
    fs::permissions(bin, fs::perms::others_write, fs::perm_options::add);
    require(!matches(original.pid()), "accepted an executable in a writable directory");
    fs::permissions(bin, fs::perms::others_write, fs::perm_options::remove);

    const auto moved = bin / "renamed";
    fs::rename(installed, moved);
    fs::create_symlink(moved, installed);
    require(!matches(original.pid()), "followed a symlink at the installed executable path");
    fs::rename(moved, installed);

    const auto movedBin = bin.parent_path() / "renamed-bin";
    fs::rename(bin, movedBin);
    fs::create_directory_symlink(movedBin, bin);
    require(!matches(original.pid()), "followed a symlink in the installation directories");
    fs::remove(bin);
    fs::rename(movedBin, bin);

    const auto replacement = bin / "replacement";
    installFixture(replacement);
    fs::rename(replacement, installed);
    require(!matches(original.pid()), "accepted the old executable after replacement");
    const FixtureProcess upgraded(installed);
    require(matches(upgraded.pid()), "rejected the replacement executable");
}

int main(int argc, char **argv)
{
    if (argc == 3 && std::string_view(argv[1]) == "--fixture") {
        const int socket = std::stoi(argv[2]);
        char ready = 'R';
        return write(socket, &ready, 1) == 1 && read(socket, &ready, 1) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    try {
        testSubscriberIdentity();
        std::puts("PASS: subscriber executable identity");
    } catch (const std::exception &error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return EXIT_FAILURE;
    }
}
