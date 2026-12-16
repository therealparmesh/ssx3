#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>
#include <vector>
#ifndef _WIN32
#include <sys/types.h>
#endif

namespace ps2::file {

struct Close {
    void operator()(std::FILE *file) const { std::fclose(file); }
};
using Handle = std::unique_ptr<std::FILE, Close>;

inline Handle open(const std::string &path, const char *mode) { return Handle(std::fopen(path.c_str(), mode)); }

// Include buffered writes performed by fclose in the result. The caller can
// replace a previous save only after this returns true.
inline bool write_and_close(Handle file, const void *data, std::size_t size) {
    if (!file) return false;
    const bool written = !size || std::fwrite(data, 1, size, file.get()) == size;
    const bool failed = std::ferror(file.get()) != 0;
    const int closed = std::fclose(file.release());
    return written && !failed && closed == 0;
}

inline bool read_all(std::FILE *file, std::vector<std::uint8_t> &data) {
    data.clear();
    std::array<std::uint8_t, 16384> block;
    for (;;) {
        const auto count = std::fread(block.data(), 1, block.size(), file);
        data.insert(data.end(), block.data(), block.data() + count);
        if (count != block.size()) return std::ferror(file) == 0;
    }
}

inline bool seek(std::FILE *file, std::uint64_t offset) {
#ifdef _WIN32
    if (offset > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) return false;
    return ::_fseeki64(file, static_cast<std::int64_t>(offset), SEEK_SET) == 0;
#else
    if (offset > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max())) return false;
    return ::fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

// Leaves the file at its end; readers seek to each requested range explicitly.
inline bool size(std::FILE *file, std::uint64_t &bytes) {
#ifdef _WIN32
    if (::_fseeki64(file, 0, SEEK_END) != 0) return false;
    const auto end = ::_ftelli64(file);
#else
    if (::fseeko(file, 0, SEEK_END) != 0) return false;
    const auto end = ::ftello(file);
#endif
    if (end < 0) return false;
    bytes = static_cast<std::uint64_t>(end);
    return true;
}

} // namespace ps2::file
