// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <memory>
#include <vector>
#include "common/types.h"

namespace GrrPort::Grr {

/// Entries of serial << 32 and 32 bits of the owner's, found by serial. Any thread finds an entry
/// lock free; writers hold the owner's lock. Open addressing: the table doubles when half its
/// slots hold entries or erased marks, so no serial is ever turned away. A reader of a table
/// already replaced sees it as it was then; replaced tables stay until the process ends.
class SerialTable {
public:
    /// Any thread: the serial's entry, else 0.
    u64 Load(u32 serial) const {
        const Slots* t = current.load(std::memory_order_acquire);
        for (u32 i = Home(serial, t->mask), n = 0; n <= t->mask; i = (i + 1) & t->mask, n++) {
            const u64 value = t->at[i].load(std::memory_order_acquire);
            if (value == 0) {
                return 0;
            }
            if (value != Erased && (value >> 32) == serial) {
                return value;
            }
        }
        return 0;
    }

    /// Any thread: asks the memory for what Load reads first.
    void Fetch(u32 serial) const {
        const Slots* t = current.load(std::memory_order_acquire);
        __builtin_prefetch(&t->at[Home(serial, t->mask)]);
    }

    /// Writers: sets entry, whose serial had none; false when it had one.
    bool Insert(u64 entry) {
        const u32 serial = static_cast<u32>(entry >> 32);
        if (Find(serial) != NotFound) {
            return false;
        }
        Slots* t = current.load(std::memory_order_relaxed);
        if ((t->used + 1) * 2 > t->mask + 1) {
            t = Grow();
        }
        u32 i = Home(serial, t->mask);
        while (true) {
            const u64 value = t->at[i].load(std::memory_order_relaxed);
            if (value == 0 || value == Erased) {
                t->used += value == 0 ? 1 : 0;
                t->live++;
                t->at[i].store(entry, std::memory_order_release);
                return true;
            }
            i = (i + 1) & t->mask;
        }
    }

    /// Writers: replaces the serial's entry expected with desired, 0 to erase it; false when the
    /// serial's entry is another.
    bool Exchange(u64 expected, u64 desired) {
        const u32 i = Find(static_cast<u32>(expected >> 32));
        Slots* t = current.load(std::memory_order_relaxed);
        if (i == NotFound || t->at[i].load(std::memory_order_relaxed) != expected) {
            return false;
        }
        t->live -= desired == 0 ? 1 : 0;
        t->at[i].store(desired == 0 ? Erased : desired, std::memory_order_release);
        return true;
    }

private:
    static constexpr u64 Erased = 1;
    static constexpr u32 NotFound = ~0u;
    static constexpr u32 FirstBits = 16;

    struct Slots {
        u32 mask;
        std::unique_ptr<std::atomic<u64>[]> at;
        // Slots holding entries or erased marks, and entries.
        u32 used = 0;
        u32 live = 0;
    };

    // Odd, so consecutive serials take distinct slots.
    static u32 Home(u32 serial, u32 mask) {
        return (serial * 0x9e3779b1u) & mask;
    }

    u32 Find(u32 serial) const {
        const Slots* t = current.load(std::memory_order_relaxed);
        for (u32 i = Home(serial, t->mask), n = 0; n <= t->mask; i = (i + 1) & t->mask, n++) {
            const u64 value = t->at[i].load(std::memory_order_relaxed);
            if (value == 0) {
                return NotFound;
            }
            if (value != Erased && (value >> 32) == serial) {
                return i;
            }
        }
        return NotFound;
    }

    static std::unique_ptr<Slots> Make(u32 slots) {
        auto t = std::make_unique<Slots>();
        t->mask = slots - 1;
        t->at = std::make_unique<std::atomic<u64>[]>(slots);
        return t;
    }

    // A table of twice the slots of the entries' (at least as many as before), the entries moved
    // in, made current.
    Slots* Grow() {
        const Slots* old = current.load(std::memory_order_relaxed);
        u32 slots = old->mask + 1;
        while (slots < old->live * 4u) {
            slots *= 2;
        }
        std::unique_ptr<Slots> t = Make(slots);
        for (u32 i = 0; i <= old->mask; i++) {
            const u64 value = old->at[i].load(std::memory_order_relaxed);
            if (value == 0 || value == Erased) {
                continue;
            }
            u32 j = Home(static_cast<u32>(value >> 32), t->mask);
            while (t->at[j].load(std::memory_order_relaxed) != 0) {
                j = (j + 1) & t->mask;
            }
            t->at[j].store(value, std::memory_order_relaxed);
            t->used++;
            t->live++;
        }
        Slots* raw = t.get();
        tables.push_back(std::move(t));
        current.store(raw, std::memory_order_release);
        return raw;
    }

    std::vector<std::unique_ptr<Slots>> tables = [] {
        std::vector<std::unique_ptr<Slots>> v;
        v.push_back(Make(1u << FirstBits));
        return v;
    }();
    std::atomic<Slots*> current{tables.front().get()};
};

} // namespace GrrPort::Grr
