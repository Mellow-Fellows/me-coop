// Copyright © 2026 Konstantin Köppe and Dominik König (Mellow Fellows) and contributors (see CONTRIBUTORS)
// SPDX-License-Identifier: LicenseRef-MellowFellows-Noncommercial-1.0
// See LICENSE.md.
#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>

namespace mecoop::logq {

constexpr size_t kMaxText = 4095;
constexpr size_t kMaxLine = 2 * kMaxText + 2;

inline size_t FileSize(char const* text, size_t size) {
    size_t lfs = 0;
    for (char const* at = text; (at = static_cast<char const*>(memchr(at, '\n', static_cast<size_t>(text + size - at)))); ++at) ++lfs;
    return size + lfs + 2;
}

template <typename Out>
void ToFileBytes(char const* text, size_t size, Out&& out) {
    char chunk[1024];
    size_t n = 0;
    for (size_t i = 0; i < size; ++i) {
        if (n + 2 > sizeof chunk) out(chunk, n), n = 0;
        if (text[i] == '\n') chunk[n++] = '\r';
        chunk[n++] = text[i];
    }
    if (n + 2 > sizeof chunk) out(chunk, n), n = 0;
    chunk[n++] = '\r';
    chunk[n++] = '\n';
    out(chunk, n);
}

class SpinLock {
public:
    bool TryLock() { return !held_.load(std::memory_order_relaxed) && !held_.exchange(true, std::memory_order_acquire); }
    void Lock() {
        for (unsigned spins = 0; !TryLock(); ++spins)
            if (spins >= 64) std::this_thread::yield();
    }
    bool TryLockFor(std::chrono::milliseconds bound) {
        auto const end = std::chrono::steady_clock::now() + bound;
        for (unsigned spins = 0; !TryLock(); ++spins) {
            if (spins >= 64) {
                if (std::chrono::steady_clock::now() >= end) return false;
                std::this_thread::yield();
            }
        }
        return true;
    }
    void Unlock() { held_.store(false, std::memory_order_release); }
    void Break() { held_.store(false, std::memory_order_release); }

private:
    std::atomic<bool> held_{false};
};

struct Span {
    char const* first = nullptr;
    size_t firstSize = 0;
    char const* second = nullptr;
    size_t secondSize = 0;
    uint64_t end = 0;
    uint64_t take = 0;
    size_t Size() const { return firstSize + secondSize; }
};

struct Writes {
    char const* data[3] = {};
    size_t size[3] = {};
    unsigned count = 0;
    void Add(char const* bytes, size_t n) {
        if (n) data[count] = bytes, size[count++] = n;
    }
};

inline Writes SplitAtLines(Span const& span, char* scratch, size_t scratchSize) {
    Writes w;
    if (!span.secondSize || span.first[span.firstSize - 1] == '\n') {
        w.Add(span.first, span.firstSize);
        w.Add(span.second, span.secondSize);
        return w;
    }
    size_t whole = span.firstSize;
    while (whole && span.first[whole - 1] != '\n') --whole;
    char const* lf = static_cast<char const*>(memchr(span.second, '\n', span.secondSize));
    size_t const tail = lf ? static_cast<size_t>(lf - span.second) + 1 : span.secondSize;
    size_t const head = span.firstSize - whole;
    if (head + tail > scratchSize) {
        w.Add(span.first, span.firstSize);
        w.Add(span.second, span.secondSize);
        return w;
    }
    memcpy(scratch, span.first + whole, head);
    memcpy(scratch + head, span.second, tail);
    w.Add(span.first, whole);
    w.Add(scratch, head + tail);
    w.Add(span.second + tail, span.secondSize - tail);
    return w;
}

struct Counts {
    uint64_t queued = 0;
    uint64_t written = 0;
    uint64_t lines = 0;
    uint64_t dropped = 0;
    uint64_t owed = 0;
    uint64_t notes = 0;
    size_t peak = 0;
    size_t capacity = 0;
    size_t limit = 0;
    bool inFlight = false;
    bool writerClosed = false;
};

class Ring {
public:
    Ring(char* buffer, size_t capacity) : buffer_(buffer), capacity_(capacity), limit_(capacity) {}
    Ring(Ring const&) = delete;
    Ring& operator=(Ring const&) = delete;

    struct Pushed {
        bool queued;
        bool wake;
        bool closed;
    };

    Pushed Push(char const* text, size_t size, size_t stampSize) {
        size_t const fileSize = FileSize(text, size);
        lock_.Lock();
        if (writerClosed_) {
            lock_.Unlock();
            return {false, false, true};
        }
        size_t const used = static_cast<size_t>(head_ - tail_);
        char note[192];
        size_t noteSize = 0;
        if (owed_) noteSize = FormatNote(note, sizeof note, text, stampSize <= size ? stampSize : 0, owed_, limit_);
        if (used + noteSize + fileSize > limit_) {
            ++owed_, ++dropped_;
            lock_.Unlock();
            return {false, false, false};
        }
        if (noteSize) Copy(note, noteSize), owed_ = 0, ++notes_;
        CopyText(text, size);
        ++lines_;
        if (head_ - tail_ > peak_) peak_ = static_cast<size_t>(head_ - tail_);
        bool const wake = sleeping_;
        sleeping_ = false;
        lock_.Unlock();
        return {true, wake, false};
    }

    bool Take(Span* span, bool writer, bool sleep) {
        lock_.Lock();
        bool const can = !inFlight_ && !(writer && writerClosed_) && head_ != tail_;
        if (can) {
            size_t const at = static_cast<size_t>(tail_ & (capacity_ - 1));
            size_t const size = static_cast<size_t>(head_ - tail_);
            span->first = buffer_ + at;
            span->firstSize = size < capacity_ - at ? size : capacity_ - at;
            span->second = buffer_;
            span->secondSize = size - span->firstSize;
            span->end = takenEnd_ = head_;
            span->take = ++takes_;
            inFlight_ = true;
        } else if (sleep && head_ == tail_) {
            sleeping_ = true;
        }
        lock_.Unlock();
        return can;
    }

    void Done(Span const& span) {
        lock_.Lock();
        if (inFlight_ && span.take == takes_) tail_ = span.end, inFlight_ = false;
        lock_.Unlock();
    }

    void CloseWriter() {
        lock_.Lock();
        writerClosed_ = true;
        lock_.Unlock();
    }

    bool InFlight() {
        lock_.Lock();
        bool const inFlight = inFlight_;
        lock_.Unlock();
        return inFlight;
    }

    size_t Abandon() {
        lock_.Lock();
        size_t size = 0;
        if (inFlight_) {
            size = static_cast<size_t>(takenEnd_ - tail_);
            tail_ = takenEnd_;
            ++takes_;
            inFlight_ = false;
        }
        lock_.Unlock();
        return size;
    }

    bool BreakIfStuck(std::chrono::milliseconds bound) {
        if (lock_.TryLockFor(bound)) {
            lock_.Unlock();
            return false;
        }
        lock_.Break();
        return true;
    }

    void SetLimit(size_t bytes) {
        lock_.Lock();
        limit_ = bytes && bytes < capacity_ ? bytes : capacity_;
        lock_.Unlock();
    }

    Counts Read() {
        lock_.Lock();
        Counts c;
        c.queued = head_, c.written = tail_, c.lines = lines_, c.dropped = dropped_, c.owed = owed_, c.notes = notes_;
        c.peak = peak_, c.capacity = capacity_, c.limit = limit_, c.inFlight = inFlight_, c.writerClosed = writerClosed_;
        lock_.Unlock();
        return c;
    }

private:
    static size_t FormatNote(char* out, size_t capacity, char const* stamp, size_t stampSize, uint64_t dropped, size_t limit) {
        int const n = snprintf(out, capacity, "%.*slog: WARNING %llu lines dropped here: this file's queue (%zu KB) was full, its writes held up\r\n",
                               static_cast<int>(stampSize), stamp, static_cast<unsigned long long>(dropped), limit / 1024);
        return n > 0 && static_cast<size_t>(n) < capacity ? static_cast<size_t>(n) : 0;
    }

    void CopyText(char const* text, size_t size) {
        for (char const* end = text + size; text < end;) {
            char const* lf = static_cast<char const*>(memchr(text, '\n', static_cast<size_t>(end - text)));
            if (!lf) {
                Copy(text, static_cast<size_t>(end - text));
                break;
            }
            Copy(text, static_cast<size_t>(lf - text));
            Copy("\r\n", 2);
            text = lf + 1;
        }
        Copy("\r\n", 2);
    }

    void Copy(char const* bytes, size_t size) {
        size_t const at = static_cast<size_t>(head_ & (capacity_ - 1));
        size_t const first = size < capacity_ - at ? size : capacity_ - at;
        memcpy(buffer_ + at, bytes, first);
        memcpy(buffer_, bytes + first, size - first);
        head_ += size;
    }

    char* const buffer_;
    size_t const capacity_;
    size_t limit_;
    SpinLock lock_;
    uint64_t head_ = 0, tail_ = 0;
    uint64_t lines_ = 0, dropped_ = 0, owed_ = 0, notes_ = 0;
    uint64_t takes_ = 0;
    uint64_t takenEnd_ = 0;
    size_t peak_ = 0;
    bool inFlight_ = false, writerClosed_ = false, sleeping_ = false;
};

}
