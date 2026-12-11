#pragma once
// SeqBox<T>: a value that one writer at a time changes and any number of readers copy without a lock
// (seqlock: an atomic counter, odd while the value is written; a reader copies and repeats when the counter changed).
// Used by the value pool slots, the station bind slots (sources.cpp) and the radio table entries (rf_table.h).
// Writer exclusion is the caller's business (pool: its writer mutex; radio table: the loop task is the only writer;
// bind slots: the table lock). A reader never blocks: after kTries attempts with a writer inside it gives up.
// Pure code, host-tested (test/firmware_seqlock.cpp).
#include <atomic>
#include <stdint.h>
#include <string.h>
#include <type_traits>

template <class T>
class SeqBox {
    static_assert(std::is_trivially_copyable<T>::value, "SeqBox<T>: T must be trivially copyable");
public:
    static constexpr int kTries = 8;

    // Copy of the value. false = a writer stayed inside kTries times (the caller sees "no value" this time).
    // *version (optional) = the counter of the copy: 0 = never written, even otherwise.
    bool read(T& out, uint32_t* version = nullptr) const
    {
        for (int tries = 0; tries < kTries; tries++) {
            const uint32_t a = seq_.load(std::memory_order_acquire);
            if (a & 1u) continue;   // being written
            memcpy(static_cast<void*>(&out), static_cast<const void*>(&v_), sizeof(T));
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq_.load(std::memory_order_relaxed) == a) { if (version) *version = a; return true; }
        }
        return false;
    }
    // Runs f(const T&) between the two counter reads, repeated when the counter changed: for reading one or two
    // members without copying the whole value. f may run on a torn value (the result of a failed round is discarded):
    // it must only copy trivial members out. false = a writer stayed inside.
    template <class F>
    bool readWith(F&& f) const
    {
        for (int tries = 0; tries < kTries; tries++) {
            const uint32_t a = seq_.load(std::memory_order_acquire);
            if (a & 1u) continue;
            f(v_);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq_.load(std::memory_order_relaxed) == a) return true;
        }
        return false;
    }
    // Writer side only (the caller holds the writer exclusion): the stored value without a copy.
    const T& peek() const { return v_; }

    // Brackets a change: counter odd while the object lives.
    class Write {
    public:
        explicit Write(SeqBox& b) : b_(b)
        {
            b_.seq_.store(b_.seq_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_release);
        }
        ~Write() { b_.seq_.store(b_.seq_.load(std::memory_order_relaxed) + 1, std::memory_order_release); }
        T& operator*() { return b_.v_; }
        T* operator->() { return &b_.v_; }
        Write(const Write&) = delete;
        Write& operator=(const Write&) = delete;
    private:
        SeqBox& b_;
    };

private:
    std::atomic<uint32_t> seq_;
    T v_;
};
