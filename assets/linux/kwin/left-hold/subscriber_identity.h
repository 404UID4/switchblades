// SPDX-License-Identifier: MIT
#pragma once

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

namespace Switchblade::SubscriberIdentity
{
class FileDescriptor
{
public:
    explicit FileDescriptor(int fd)
        : m_fd(fd)
    {
    }

    ~FileDescriptor()
    {
        if (m_fd >= 0) {
            close(m_fd);
        }
    }

    FileDescriptor(const FileDescriptor &) = delete;
    FileDescriptor &operator=(const FileDescriptor &) = delete;

    int get() const { return m_fd; }

private:
    int m_fd;
};

inline bool protectedByOwner(const struct stat &file, uid_t owner)
{
    return file.st_uid == owner && (file.st_mode & (S_IWGRP | S_IWOTH)) == 0;
}

inline bool trustedDirectory(int fd, uid_t owner)
{
    struct stat directory;
    return fstat(fd, &directory) == 0 && S_ISDIR(directory.st_mode) && protectedByOwner(directory, owner);
}

inline bool matchesInstalledExecutable(unsigned int pid, const char *installRoot, uid_t owner)
{
    if (pid == 0) {
        return false;
    }

    // Follow only protected directories in the compositor's mount namespace.
    constexpr int directoryFlags = O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    const FileDescriptor root(open(installRoot, directoryFlags));
    if (!trustedDirectory(root.get(), owner)) {
        return false;
    }
    const FileDescriptor usr(openat(root.get(), "usr", directoryFlags));
    if (!trustedDirectory(usr.get(), owner)) {
        return false;
    }
    const FileDescriptor bin(openat(usr.get(), "bin", directoryFlags));
    if (!trustedDirectory(bin.get(), owner)) {
        return false;
    }

    // Pin the package file for this check, and resolve it afresh on each new subscription.
    const FileDescriptor executable(openat(bin.get(), "switchblade", O_PATH | O_NOFOLLOW | O_CLOEXEC));
    struct stat installed;
    if (fstat(executable.get(), &installed) != 0 || !S_ISREG(installed.st_mode)
        || !protectedByOwner(installed, owner) || (installed.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) == 0) {
        return false;
    }

    // Follow procfs's reference to the executed inode, even if the file was renamed or unlinked.
    const std::string procExecutable = "/proc/" + std::to_string(pid) + "/exe";
    struct stat running;
    return stat(procExecutable.c_str(), &running) == 0
        && running.st_dev == installed.st_dev && running.st_ino == installed.st_ino;
}
}
