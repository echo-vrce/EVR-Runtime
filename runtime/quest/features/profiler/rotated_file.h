// A text file that may not grow without end: past `max` bytes it moves to <name>.1.log, .1 to .2, and so on; the oldest
// is deleted. Used from one thread.
#pragma once

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <string>

namespace evr::quest::profiler {

class RotatedFile {
public:
    RotatedFile() = default;
    RotatedFile(const RotatedFile&) = delete;
    RotatedFile& operator=(const RotatedFile&) = delete;
    ~RotatedFile() { Close(); }

    /// `keep` files in all. What an earlier run left moves back one place first.
    bool Open(const std::string& dir, const std::string& name, std::size_t max, int keep) {
        base_ = dir + "/" + name, max_ = max, keep_ = keep;
        struct stat st {};
        if (::stat(Path(0).c_str(), &st) == 0 && st.st_size > 0) Shift();
        return Create();
    }
    bool Write(const std::string& s) {
        if (fd_ < 0) return false;
        if (size_ > 0 && size_ + s.size() > max_) {
            Close();
            Shift();
            if (!Create()) return false;
        }
        for (std::size_t done = 0; done < s.size();) {
            const ssize_t n = ::write(fd_, s.data() + done, s.size() - done);
            if (n <= 0) return Close(), false;  // storage full or gone: stop, never retry every second
            done += static_cast<std::size_t>(n);
        }
        size_ += s.size();
        return true;
    }
    bool Good() const { return fd_ >= 0; }

private:
    std::string Path(int i) const { return base_ + (i ? "." + std::to_string(i) : "") + ".log"; }
    void Shift() {
        ::unlink(Path(keep_ - 1).c_str());
        for (int i = keep_ - 2; i >= 0; --i) std::rename(Path(i).c_str(), Path(i + 1).c_str());
    }
    bool Create() {
        fd_ = ::open(Path(0).c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0664);
        size_ = 0;
        return fd_ >= 0;
    }
    void Close() {
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
    }
    std::string base_;
    std::size_t max_ = 0, size_ = 0;
    int keep_ = 1, fd_ = -1;
};

}  // namespace evr::quest::profiler
