#include "binary_file.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace {
void check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
std::vector<std::uint8_t> pattern(std::size_t size) {
    std::vector<std::uint8_t> bytes(size);
    for (std::size_t i = 0; i < size; ++i) bytes[i] = (i * 37 + 19) & 255;
    return bytes;
}

#if defined(__GLIBC__) || defined(__EMSCRIPTEN__)
struct Cookie {
    std::vector<std::uint8_t> bytes;
    std::uint64_t at = 0, virtual_size = 0;
    std::size_t limit = std::numeric_limits<std::size_t>::max();
    unsigned closed = 0, writes = 0;
    bool read_error = false, close_error = false, seek_error = false, sparse = false;
};
ssize_t read_cookie(void *opaque, char *out, std::size_t size) {
    auto &c = *static_cast<Cookie *>(opaque);
    if (c.read_error && c.at >= c.limit) {
        errno = EIO;
        return -1;
    }
    const auto available = (c.sparse ? c.virtual_size : c.bytes.size()) - c.at;
    const auto remaining = c.read_error ? c.limit - c.at : std::numeric_limits<std::uint64_t>::max();
    const auto count = static_cast<std::size_t>(std::min<std::uint64_t>({size, available, remaining}));
    for (std::size_t i = 0; i < count; ++i) out[i] = static_cast<char>(c.sparse ? (c.at + i) % 251 : c.bytes[c.at + i]);
    c.at += count;
    return static_cast<ssize_t>(count);
}
ssize_t write_cookie(void *opaque, const char *data, std::size_t size) {
    auto &c = *static_cast<Cookie *>(opaque);
    ++c.writes;
    const auto count = std::min(size, c.limit - c.bytes.size());
    c.bytes.insert(c.bytes.end(), data, data + count);
    if (count != size) {
        errno = ENOSPC;
        if (!count) return -1;
    }
    return static_cast<ssize_t>(count);
}
int seek_cookie(void *opaque, off64_t *offset, int whence) {
    auto &c = *static_cast<Cookie *>(opaque);
    if (c.seek_error) {
        errno = ESPIPE;
        return -1;
    }
    const auto base = whence == SEEK_END ? c.virtual_size : whence == SEEK_CUR ? c.at : 0;
    if (*offset < 0 && static_cast<std::uint64_t>(-(*offset + 1)) + 1 > base) return -1;
    c.at = *offset < 0 ? base - (static_cast<std::uint64_t>(-(*offset + 1)) + 1) : base + static_cast<std::uint64_t>(*offset);
    *offset = static_cast<off64_t>(c.at);
    return 0;
}
int close_cookie(void *opaque) {
    auto &c = *static_cast<Cookie *>(opaque);
    ++c.closed;
    if (c.close_error) {
        errno = EIO;
        return -1;
    }
    return 0;
}
ps2::file::Handle open_cookie(Cookie &cookie, const char *mode) {
    cookie_io_functions_t io{read_cookie, write_cookie, seek_cookie, close_cookie};
    return ps2::file::Handle(::fopencookie(&cookie, mode, io));
}

void cookie_cases() {
    for (std::size_t size : {0u, 1u, 16383u, 16384u, 16385u, 65535u, 65536u, 65537u, 131072u, 131073u}) {
        Cookie input;
        input.bytes = pattern(size);
        {
            auto file = open_cookie(input, "rb");
            check(bool(file), "Cannot open read fixture");
            std::vector<std::uint8_t> got{0xCD};
            check(ps2::file::read_all(file.get(), got) && got == input.bytes, "Block read changed binary data or EOF");
        }
        check(input.closed == 1, "Read fixture was not closed exactly once");
        Cookie output;
        check(ps2::file::write_and_close(open_cookie(output, "wb"), input.bytes.data(), input.bytes.size()), "Binary write failed");
        check(output.bytes == input.bytes && output.closed == 1, "Buffered write changed bytes or leaked a file");
    }
    const auto bytes = pattern(131073);
    Cookie short_write;
    short_write.limit = 37;
    check(!ps2::file::write_and_close(open_cookie(short_write, "wb"), bytes.data(), bytes.size()), "Short write reported success");
    check(short_write.closed == 1, "Short write leaked its file");
    Cookie flush_error;
    flush_error.limit = 0;
    check(!ps2::file::write_and_close(open_cookie(flush_error, "wb"), bytes.data(), 17),
          "Buffered close-time write failure reported success");
    check(flush_error.closed == 1 && flush_error.writes, "Buffered write fixture did not reach close");
    Cookie close_error;
    close_error.close_error = true;
    check(!ps2::file::write_and_close(open_cookie(close_error, "wb"), bytes.data(), 17), "Close failure reported success");
    check(close_error.closed == 1 && close_error.bytes.size() == 17, "Close failure fixture lost the completed write or closed twice");
    Cookie bad_read;
    bad_read.bytes = bytes;
    bad_read.limit = 37;
    bad_read.read_error = true;
    {
        auto file = open_cookie(bad_read, "rb");
        std::vector<std::uint8_t> got;
        check(!ps2::file::read_all(file.get(), got), "Read error was treated as EOF");
    }
    check(bad_read.closed == 1, "Read error leaked its file");
    Cookie sparse;
    sparse.sparse = true;
    sparse.virtual_size = (5ull << 30) + 0x1234;
    {
        auto file = open_cookie(sparse, "rb");
        std::uint64_t size = 0;
        check(ps2::file::size(file.get(), size) && size == sparse.virtual_size, "File size truncated above 4 GiB");
        for (auto at : {0x7FFFFFF0ull, 0x80000200ull, 0x100000123ull}) {
            check(ps2::file::seek(file.get(), at), "Large file seek failed");
            std::uint8_t block[128];
            check(std::fread(block, 1, sizeof block, file.get()) == sizeof block, "Large-offset read failed");
            for (unsigned i = 0; i < sizeof block; ++i) check(block[i] == (at + i) % 251, "Large file offset wrapped");
        }
        check(!ps2::file::seek(file.get(), std::numeric_limits<std::uint64_t>::max()), "Unrepresentable file offset accepted");
    }
    Cookie no_seek;
    no_seek.seek_error = true;
    {
        auto file = open_cookie(no_seek, "rb");
        std::uint64_t size = 123;
        check(!ps2::file::size(file.get(), size) && size == 123, "Failed size query published a result");
    }
    std::puts(
        "PASS: binary block boundaries, EOF/read errors, short writes, buffered flush/close failures, exact closes and virtual 5 GiB offsets");
}
#endif
} // namespace

int main() {
    try {
        const auto expected = pattern(65537);
        ps2::file::Handle temporary(std::tmpfile());
        check(bool(temporary), "Cannot create temporary binary file");
        check(std::fwrite(expected.data(), 1, expected.size(), temporary.get()) == expected.size(), "Cannot write temporary binary file");
        std::uint64_t size = 0;
        check(ps2::file::size(temporary.get(), size) && size == expected.size(), "File size changed");
        check(ps2::file::seek(temporary.get(), 0), "Cannot rewind temporary binary file");
        std::vector<std::uint8_t> got;
        check(ps2::file::read_all(temporary.get(), got) && got == expected, "Binary file round trip changed bytes");
        check(!ps2::file::write_and_close({}, nullptr, 0), "Missing output reported success");
#if defined(__GLIBC__) || defined(__EMSCRIPTEN__)
        cookie_cases();
#endif
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
