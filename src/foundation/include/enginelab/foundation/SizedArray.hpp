#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <vector>

namespace enginelab {

/** An array whose length is the engine's (its cylinders, its paths), set once
 *  when the engine is loaded or rebuilt and fixed while it runs.
 *
 *  It replaces the fixed `std::array<T, 32>` (cylinders) and `<T, 8>` (paths)
 *  that capped what a user could build. resize() allocates, so it is called
 *  where the engine is built, never on the physics or audio thread during a
 *  run; everything else (fill, indexing, copy into an array of the same
 *  length) does not allocate.
 *
 *  The default constructor is explicit on purpose: `values = {}` would empty
 *  a vector and leave every later index out of range, so it does not
 *  compile. Use fill(). */
template <typename T>
class SizedArray final {
    static_assert(!std::is_same_v<T, bool>,
                  "std::vector<bool> packs bits: use SizedArray<std::uint8_t>");
public:
    explicit SizedArray() = default;
    explicit SizedArray(std::size_t count, const T& value = T {}) : values_(count, value) {}

    /** Allocates: engine load or rebuild only. Every element becomes `value`. */
    void resize(std::size_t count, const T& value = T {}) { values_.assign(count, value); }
    void fill(const T& value) noexcept { std::fill(values_.begin(), values_.end(), value); }

    [[nodiscard]] std::size_t size() const noexcept { return values_.size(); }
    [[nodiscard]] bool empty() const noexcept { return values_.empty(); }
    [[nodiscard]] T& operator[](std::size_t index) noexcept { return values_[index]; }
    [[nodiscard]] const T& operator[](std::size_t index) const noexcept { return values_[index]; }
    [[nodiscard]] T* data() noexcept { return values_.data(); }
    [[nodiscard]] const T* data() const noexcept { return values_.data(); }
    [[nodiscard]] auto begin() noexcept { return values_.begin(); }
    [[nodiscard]] auto end() noexcept { return values_.end(); }
    [[nodiscard]] auto begin() const noexcept { return values_.begin(); }
    [[nodiscard]] auto end() const noexcept { return values_.end(); }
    [[nodiscard]] T& front() noexcept { return values_.front(); }
    [[nodiscard]] const T& front() const noexcept { return values_.front(); }

private:
    std::vector<T> values_;
};

/** The same for atomics shared between threads (RealtimeAudioState): a
 *  length set before the threads that read it start, every element stored
 *  from `value`. */
template <typename T>
class AtomicArray final {
public:
    explicit AtomicArray(std::size_t count, T value = T {}) { resize(count, value); }
    AtomicArray(const AtomicArray&) = delete;
    AtomicArray& operator=(const AtomicArray&) = delete;

    /** Allocates; not thread-safe: before any reader starts. */
    void resize(std::size_t count, T value = T {}) {
        values_ = std::make_unique<std::atomic<T>[]>(count);
        size_ = count;
        for (std::size_t index = 0; index < count; ++index)
            values_[index].store(value, std::memory_order_relaxed);
    }
    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] std::atomic<T>& operator[](std::size_t index) noexcept { return values_[index]; }
    [[nodiscard]] const std::atomic<T>& operator[](std::size_t index) const noexcept { return values_[index]; }

private:
    std::unique_ptr<std::atomic<T>[]> values_;
    std::size_t size_ { 0 };
};

} // namespace enginelab
