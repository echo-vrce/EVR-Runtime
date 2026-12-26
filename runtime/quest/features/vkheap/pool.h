// features/vkheap: small blocks of memory without a lock. Pure logic, no game. README.md.
//
// One stretch of address space, cut into 64 KB slabs; a slab holds blocks of one size. Each thread keeps free blocks of its own and
// trades them with the common store in batches. A block is known by its address alone, so any thread may free it at any time.
#pragma once

#include <pthread.h>
#include <sys/mman.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>

namespace evr::quest::vkheap {

class Pool {
public:
    static constexpr std::size_t kSlab = 64 << 10, kRoom = 96 << 20, kSlabs = kRoom / kSlab, kMost = 16 << 10;
    static constexpr std::uint16_t kSizes[] = {32,  48,   64,   96,   128,  192,  256,  384,  512,
                                               768, 1024, 1536, 2048, 3072, 4096, 6144, 8192, 16384};
    static constexpr unsigned kClasses = sizeof kSizes / sizeof kSizes[0];

    /// Untouched pages of the room cost no memory. False: there is no room, and Take always says so.
    bool Start() {
        if (base_ != nullptr) return true;
        if (!keyed_ && pthread_key_create(&key_, &Leave) != 0) return false;
        keyed_ = true;
        void* at = mmap(nullptr, kRoom + kSlab, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (at == MAP_FAILED) return false;
        base_ = reinterpret_cast<std::uint8_t*>((reinterpret_cast<std::uintptr_t>(at) + kSlab - 1) & ~(kSlab - 1));
        return true;
    }

    bool Owns(const void* p) const { return reinterpret_cast<std::uintptr_t>(p) - reinterpret_cast<std::uintptr_t>(base_) < kRoom && base_ != nullptr; }
    /// Bytes behind a block of this pool.
    std::size_t Size(const void* p) const { return kSizes[kind_[SlabOf(p)]]; }

    /// nullptr: too large, or the room is used up. `align` is a power of two.
    void* Take(std::size_t size, std::size_t align) {
        const unsigned c = Class(size, align);
        if (c >= kClasses) return nullptr;
        Mine* m = Here();
        if (m == nullptr) return nullptr;
        List& l = m->list[c];
        if (l.first == nullptr && !Fill(c, &l)) return nullptr;
        Block* b = l.first;
        l.first = b->next, --l.count;
        return b;
    }

    void Give(void* p) {
        const unsigned c = kind_[SlabOf(p)];
        auto* b = static_cast<Block*>(p);
        Mine* m = Here();
        if (m == nullptr) {
            b->next = nullptr;
            return Return(c, b, b, 1);
        }
        List& l = m->list[c];
        b->next = l.first, l.first = b;
        if (++l.count < 2 * Batch(c)) return;
        Block* last = b;  // the newest half goes: the list needs no second walk
        for (unsigned i = 1; i < Batch(c); ++i) last = last->next;
        l.first = last->next, l.count -= Batch(c);
        last->next = nullptr;
        Return(c, b, last, Batch(c));
    }

    std::size_t Slabs() const { return used_.load(std::memory_order_relaxed); }

    /// The class for a size, kClasses when there is none. A block's place in its slab is a multiple of its size, so a power of two is
    /// aligned to itself, and 16 divides every size.
    static unsigned Class(std::size_t size, std::size_t align) {
        if (align > 16) {
            if (align > kMost || size > kMost) return kClasses;
            std::size_t p = align;
            while (p < size) p *= 2;
            size = p;
        }
        for (unsigned c = 0; c < kClasses; ++c)
            if (kSizes[c] >= size) return c;
        return kClasses;
    }

private:
    struct Block {
        Block* next;
    };
    struct List {
        Block* first;
        unsigned count;
    };
    struct Mine {
        Pool* pool;
        List list[kClasses];
    };
    struct Store {
        std::mutex lock;
        Block* first = nullptr;
    };

    static constexpr unsigned Batch(unsigned c) { return kSizes[c] >= 8192 ? 2 : kSizes[c] >= 1024 ? 8 : 32; }
    std::size_t SlabOf(const void* p) const { return static_cast<std::size_t>(static_cast<const std::uint8_t*>(p) - base_) / kSlab; }

    Mine* Here() {
        if (base_ == nullptr) return nullptr;
        auto* m = static_cast<Mine*>(pthread_getspecific(key_));
        if (m != nullptr) return m;
        m = static_cast<Mine*>(std::calloc(1, sizeof(Mine)));
        if (m == nullptr) return nullptr;
        m->pool = this;
        if (pthread_setspecific(key_, m) == 0) return m;
        std::free(m);
        return nullptr;
    }
    static void Leave(void* at) {  // a thread ends: its blocks go to the others
        auto* m = static_cast<Mine*>(at);
        for (unsigned c = 0; c < kClasses; ++c) {
            Block* first = m->list[c].first;
            if (first == nullptr) continue;
            Block* last = first;
            while (last->next != nullptr) last = last->next;
            m->pool->Return(c, first, last, m->list[c].count);
        }
        std::free(m);
    }
    void Return(unsigned c, Block* first, Block* last, unsigned) {
        std::lock_guard<std::mutex> hold(store_[c].lock);
        last->next = store_[c].first, store_[c].first = first;
    }
    bool Fill(unsigned c, List* l) {
        std::lock_guard<std::mutex> hold(store_[c].lock);
        Store& s = store_[c];
        if (s.first == nullptr) {
            const std::size_t slab = used_.fetch_add(1);
            if (slab >= kSlabs) return used_.store(kSlabs), false;
            kind_[slab] = static_cast<std::uint8_t>(c);
            std::uint8_t* at = base_ + slab * kSlab;
            for (std::size_t n = kSlab / kSizes[c]; n-- > 0;) {
                auto* b = reinterpret_cast<Block*>(at + n * kSizes[c]);
                b->next = s.first, s.first = b;
            }
        }
        Block* last = s.first;
        unsigned n = 1;
        for (; n < Batch(c) && last->next != nullptr; ++n) last = last->next;
        l->first = s.first, l->count = n;
        s.first = last->next, last->next = nullptr;
        return true;
    }

    std::uint8_t* base_ = nullptr;
    pthread_key_t key_{};
    bool keyed_ = false;
    std::atomic<std::size_t> used_{0};
    std::uint8_t kind_[kSlabs] = {};
    Store store_[kClasses];
};

}  // namespace evr::quest::vkheap
