#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace ps2::gs::queue {

inline constexpr std::size_t kMaximumCapacity = 32u << 20;
#if defined(__EMSCRIPTEN__) && !defined(PS2_DEVELOPER_TOOLS)
inline constexpr std::size_t kInitialCapacity = 16u << 20;
#else
inline constexpr std::size_t kInitialCapacity = kMaximumCapacity;
#endif

enum Type : std::uint32_t {
    kWrap,
    kGif,
    kGifReset,
    kReset,
    kVertexReset,
    kVblank,
    kPresent,
    kDownload,
    kVif1,
    kVif1Write,
    kVuReset,
    kState,
    kVuFence
};

enum class Role { Emulation, Vu, Render };

struct Header {
    std::uint32_t type, bytes, arg0, arg1;
};

class Ring {
  public:
    // One producer and one consumer. Start before either begins accessing it.
    // A nonzero maximum permits growth for individual oversized commands.
    void start(std::size_t capacity, std::size_t maximum = 0);
    // Configure before starting the producer and consumer. No extra storage
    // is allocated unless the current buffer fills.
    void allow_backlog(std::size_t bytes) { backlog_ = bytes; }
    bool active() const { return capacity_.load(std::memory_order_relaxed) != 0; }
    void post(Type type, std::uint32_t arg0, std::uint32_t arg1, const void *data, std::uint32_t bytes);
    bool peek(Header &header, const std::uint8_t *&payload);
    void pop(const Header &header);
    void wait_for_work(int timeout_ms);
    void wake();

  private:
    std::uint64_t grow_for(std::uint64_t need, std::uint64_t head);
    void release_tail(std::uint64_t tail);
    struct Segment {
        explicit Segment(std::size_t size) : bytes(std::make_unique_for_overwrite<std::uint8_t[]>(size)) {}
        std::unique_ptr<std::uint8_t[]> bytes;
        std::unique_ptr<Segment> next;
    };
    std::unique_ptr<Segment> reader_;
    std::atomic<std::uint64_t> capacity_{0};
    std::uint64_t maximum_ = 0;
    alignas(64) std::atomic<std::uint64_t> head_{0};
    Segment *writer_ = nullptr;
    std::uint64_t backlog_ = 0;
    std::uint64_t acquired_tail_ = 0; // Producer only.
    alignas(64) std::atomic<std::uint64_t> tail_{0};
    // Only the consumer reads this boundary. Refresh it after consuming the
    // entire batch whose publication we already acquired.
    std::uint64_t acquired_head_ = 0;
    alignas(64) std::atomic<std::uint32_t> posted_{0};
    alignas(64) std::atomic<std::uint32_t> freed_{0};
    alignas(64) std::atomic<std::uint32_t> consumer_waiting_{0}, producer_waiting_{0};
};

Ring &render();
Ring &vu();
Role &role();
Ring &outbox();

bool active();
bool vu_active();
void post(Type type, std::uint32_t arg0, std::uint32_t arg1, const void *data, std::uint32_t bytes);

void wait(std::atomic<std::uint32_t> &value, std::uint32_t seen);
void notify(std::atomic<std::uint32_t> &value);

} // namespace ps2::gs::queue
