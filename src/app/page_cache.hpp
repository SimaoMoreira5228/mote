#pragma once

#include "core/outcome.hpp"

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace mote {

template <typename T> class PageCache {
  public:
    __unsafe void setPageSize(int size) {
        pageSize = size > 0 ? size : 1;
    }

    __unsafe void reset() {
        for (auto& slot : slots) {
            slot.offset = -1;
            slot.valid = false;
            slot.rows.clear();
        }
    }

    template <typename Mutator> __unsafe void mutateRows(const Mutator& mutator) {
        for (auto& slot : slots) {
            if (!slot.valid) {
                continue;
            }
            for (auto& row : slot.rows) {
                mutator(row);
            }
        }
    }

    template <typename Loader>
    __unsafe const T* at(int64_t index, int64_t total, const Loader& loader) MOTE_LIFETIMEBOUND {
        if (index < 0 || index >= total) {
            return nullptr;
        }

        const int64_t offset = (index / pageSize) * pageSize;
        Slot* target = nullptr;
        for (auto& slot : slots) {
            if (slot.valid && slot.offset == offset) {
                slot.lastUsed = ++clock;
                if (index - offset < static_cast<int64_t>(slot.rows.size())) {
                    return &slot.rows[static_cast<size_t>(index - offset)];
                }
                return nullptr;
            }
            if (!slot.valid && target == nullptr) {
                target = &slot;
            }
        }

        if (target == nullptr) {
            target = &slots[0];
            for (auto& slot : slots) {
                if (slot.lastUsed < target->lastUsed) {
                    target = &slot;
                }
            }
        }

        const int limit = static_cast<int>(pageSize);
        auto result = loader(offset, limit);
        target->rows.clear();
        target->offset = offset;
        target->valid = true;
        target->lastUsed = ++clock;
        if (!result.has_value()) {
            target->offset = -1;
            target->valid = false;
            return nullptr;
        }
        target->rows = std::move(*result);
        if (index - offset < static_cast<int64_t>(target->rows.size())) {
            return &target->rows[static_cast<size_t>(index - offset)];
        }
        return nullptr;
    }

  private:
    struct Slot {
        int64_t offset = -1;
        bool valid = false;
        uint64_t lastUsed = 0;
        std::vector<T> rows;
    };

    int pageSize = 100;
    uint64_t clock = 0;
    std::array<Slot, 3> slots;
};

}
