#pragma once

#include <atomic>
#include <cstddef>

namespace skotel {

template <typename T, std::size_t Capacity>
class SpscEventQueue final {
    static_assert(Capacity > 1, "event queue must have room for more than one item");
    static_assert((Capacity & (Capacity - 1)) == 0, "event queue capacity must be a power of two");

public:
    bool push(const T& value) noexcept {
        const std::size_t write = write_index_.load(std::memory_order_relaxed);
        const std::size_t read = read_index_.load(std::memory_order_acquire);
        if (write - read >= Capacity) {
            return false;
        }
        values_[write & (Capacity - 1)] = value;
        write_index_.store(write + 1, std::memory_order_release);
        return true;
    }

    bool pop(T& value) noexcept {
        const std::size_t read = read_index_.load(std::memory_order_relaxed);
        const std::size_t write = write_index_.load(std::memory_order_acquire);
        if (read == write) {
            return false;
        }
        value = values_[read & (Capacity - 1)];
        read_index_.store(read + 1, std::memory_order_release);
        return true;
    }

    std::size_t size_approx() const noexcept {
        const std::size_t write = write_index_.load(std::memory_order_acquire);
        const std::size_t read = read_index_.load(std::memory_order_acquire);
        return write - read;
    }

    std::size_t free_slots_approx() const noexcept {
        return Capacity - size_approx();
    }

private:
    alignas(64) std::atomic<std::size_t> write_index_{0};
    alignas(64) std::atomic<std::size_t> read_index_{0};
    T values_[Capacity]{};
};

} // namespace skotel
