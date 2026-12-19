#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace lholo::structure {

using InventoryItemCounts = std::map<std::string, int>;

// Records only the count cells changed during one inventory read. Iterators
// remain valid across std::map insertions and unrelated erasures, allowing
// rollback without allocating replacement keys during exception unwinding.
class InventoryCountJournal {
public:
    using Savepoint = std::size_t;

    Savepoint savepoint() const noexcept { return entries_.size(); }

    InventoryItemCounts::iterator record(
        InventoryItemCounts& counts, std::string const& id
    ) {
        auto [position, inserted] = counts.try_emplace(id, 0);
        try {
            entries_.push_back(Entry{position, position->second, inserted});
        } catch (...) {
            if (inserted) counts.erase(position);
            throw;
        }
        return position;
    }

    void rollback(InventoryItemCounts& counts, Savepoint savepoint) noexcept {
        while (entries_.size() > savepoint) {
            auto const entry = entries_.back();
            entries_.pop_back();
            if (entry.inserted)
                counts.erase(entry.position);
            else
                entry.position->second = entry.previous;
        }
    }

    // A successful top-level stack no longer needs rollback entries. Nested
    // success must retain them because an enclosing container can still fail.
    void commit(Savepoint savepoint) noexcept { entries_.resize(savepoint); }

private:
    using Iterator = InventoryItemCounts::iterator;
    struct Entry {
        Iterator position;
        int previous;
        bool inserted;
    };
    std::vector<Entry> entries_;
};

class InventoryCountSavepoint {
public:
    InventoryCountSavepoint(
        InventoryItemCounts& counts, InventoryCountJournal& journal
    ) noexcept
        : counts_(counts), journal_(journal), savepoint_(journal.savepoint()) {}

    InventoryCountSavepoint(InventoryCountSavepoint const&) = delete;
    InventoryCountSavepoint& operator=(InventoryCountSavepoint const&) = delete;

    ~InventoryCountSavepoint() {
        if (active_) journal_.rollback(counts_, savepoint_);
    }

    // Keep changes and their journal entries for an enclosing savepoint.
    void keep() noexcept { active_ = false; }

    // Keep changes but release entries at a successful top-level boundary.
    void commit() noexcept {
        journal_.commit(savepoint_);
        active_ = false;
    }

private:
    InventoryItemCounts& counts_;
    InventoryCountJournal& journal_;
    InventoryCountJournal::Savepoint savepoint_;
    bool active_{true};
};

} // namespace lholo::structure
