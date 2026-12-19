#pragma once
#include "structure/InventoryCountRules.h"
#include "structure/InventoryCountJournal.h"
#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/ListTag.h"
#include "mc/deps/nbt/ShortTag.h"
#include "mc/deps/nbt/Tag.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/containers/FullContainerName.h"
#include "mc/world/containers/IContainerRegistryAccess.h"
#include "mc/world/inventory/FillingContainer.h"
#include "mc/world/item/components/storage_item_utility/StorageItemUtility.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/world/level/Level.h"
#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lholo::structure {
inline std::optional<int> inventoryNumericTag(CompoundTag const& tag, std::string_view key) {
    if (!tag.contains(key)) return std::nullopt;
    auto const& value = tag.at(key);
    switch (value.index()) {
    case Tag::Byte: return static_cast<unsigned char>(value.get<ByteTag>().data);
    case Tag::Short: return value.get<ShortTag>().data;
    case Tag::Int: return value.get<IntTag>().data;
    default: return std::nullopt;
    }
}

struct InventoryItemsListLookup {
    ListTag const* items{};
    bool malformed{};
};

inline InventoryItemsListLookup findInventoryItemsList(CompoundTag const& tag, int depth = 0) {
    if (depth > 3) return {};
    for (auto const* key : {"Items", "items"}) {
        if (!tag.contains(key)) continue;
        auto const& value = tag.at(key);
        if (value.index() != Tag::List) return {nullptr, true};
        return {&value.get<ListTag>(), false};
    }
    if (depth == 3) return {};
    for (auto const& [name, value] : tag) {
        (void)name;
        if (value.index() != Tag::Compound) continue;
        auto nested = findInventoryItemsList(value.get<CompoundTag>(), depth + 1);
        if (nested.items || nested.malformed) return nested;
    }
    return {};
}

// Shared per-read state. The slot budget bounds total work across all 36
// carried stacks; expandedStorageIds catches crafted or reused dynamic-container
// ids so one container cannot be counted through a cyclic or duplicated chain.
struct InventoryReadContext {
    IContainerRegistryAccess* registry{};
    int                      remainingSlots{kInventoryNestedSlotBudget};
    std::vector<std::string> expandedStorageIds;
    InventoryCountJournal    countJournal;
};

inline void addInventoryItemCount(
    InventoryItemCounts& counts, std::string const& id, int amount,
    InventoryReadContext& context
) {
    if (id.empty() || amount <= 0) return;
    auto position = context.countJournal.record(counts, id);
    position->second = inventoryCountAfterStack(position->second, amount);
}

// Returns false when a nested container could not be read completely. Callers
// treat that as "availability unknown", never as zero owned items.
inline bool addInventoryStackRecursive(
    InventoryItemCounts& counts, ItemStack const& stack,
    InventoryReadContext& context, int depth
) {
    if (stack.isNull()) return true;
    if(!stack.mItem.get() || stack.mCount==0)return false;
    auto const itemId = stack.getTypeName();
    if (itemId.empty()) return false;
    addInventoryItemCount(
        counts, materialInventoryKey(itemId,stack.getAuxValue()),
        static_cast<int>(stack.mCount), context
    );

    if (isShulkerInventoryContainer(itemId)) {
        if (!stack.mUserData) return true;
        auto const lookup = findInventoryItemsList(*stack.mUserData);
        if (lookup.malformed) return false;
        if (!lookup.items || lookup.items->empty()) return true;
        if (!inventoryDepthAllowsExpansion(depth) || stack.mCount != 1
            || !claimNestedInventorySlots(context.remainingSlots, lookup.items->size(), 27)) {
            return false;
        }
        ShulkerInventorySlotState slots{};
        InventoryCountSavepoint transaction(counts, context.countJournal);
        for (auto const& wrapped : *lookup.items) {
            if (!wrapped || wrapped->getId() != Tag::Compound) return false;
            auto const& entry = static_cast<CompoundTag const&>(*wrapped);
            auto const slot = inventoryNumericTag(entry, "Slot").value_or(
                inventoryNumericTag(entry, "slot").value_or(-1));
            auto const amount = inventoryNumericTag(entry, "Count").value_or(
                inventoryNumericTag(entry, "count").value_or(0));
            if (!claimShulkerInventorySlot(slots, slot, amount)) return false;
            auto item = ItemStack::fromTag(entry);
            if (item.isNull() || static_cast<int>(item.mCount) != amount
                || !addInventoryStackRecursive(counts, item, context, depth + 1)) {
                return false;
            }
        }
        transaction.keep();
        return true;
    }

    // A storage_item (bundle or an add-on item using the same component) keeps
    // its live contents in the level container registry. Saved/flattened items
    // instead carry storage_item_component_content -> Items; support both.
    ListTag const* contentItems = nullptr;
    if (stack.mUserData && stack.mUserData->contains("storage_item_component_content")) {
        auto const& value = stack.mUserData->at("storage_item_component_content");
        if (value.index() == Tag::List) {
            contentItems = &value.get<ListTag>();
        } else if (value.index() == Tag::Compound) {
            auto const lookup = findInventoryItemsList(value.get<CompoundTag>());
            if (lookup.malformed) return false;
            contentItems = lookup.items;
        } else {
            return false;
        }
    }

    auto const storageId = StorageItemUtility::getStorageItemID(stack);
    if (storageId) {
        if (context.registry) {
            auto container = context.registry->getBackingContainer(*storageId);
            if (container) {
                auto const id = storageId->toString();
                if (std::find(context.expandedStorageIds.begin(), context.expandedStorageIds.end(), id)
                    != context.expandedStorageIds.end()) {
                    // The same live container reached twice (duplicate/copied
                    // NBT or a cycle) would double count its contents.
                    return false;
                }
                auto const size = container->getContainerSize();
                if (size < 0 || size > 64) return false;
                if (size == 0) {
                    // A live empty container contradicted by saved content is
                    // ambiguous; fail closed rather than silently using zero.
                    return !(contentItems && !contentItems->empty());
                }
                if (!inventoryDepthAllowsExpansion(depth)) return false;
                if (!claimNestedInventorySlots(
                        context.remainingSlots, static_cast<std::size_t>(size), 64)) {
                    return false;
                }
                context.expandedStorageIds.push_back(id);
                InventoryCountSavepoint transaction(counts, context.countJournal);
                bool complete = true;
                std::size_t occupied{};
                for (int slot = 0; slot < size; ++slot) {
                    auto const& item = container->getItem(slot);
                    if (!item.isNull()) ++occupied;
                    if (!addInventoryStackRecursive(counts, item, context, depth + 1)) {
                        complete = false;
                        break;
                    }
                }
                if (!complete) return false;
                if (occupied == 0 && contentItems && !contentItems->empty()) return false;
                transaction.keep();
                return true;
            }
        }
        // A live storage id with neither a backing container nor serialized
        // contents cannot be proven empty. Report unknown instead of zero.
        if (!contentItems) return false;
    }

    if (!contentItems) return true;
    if (contentItems->empty()) return true;
    if (!inventoryDepthAllowsExpansion(depth) || stack.mCount != 1
        || !claimNestedInventorySlots(context.remainingSlots, contentItems->size(), 64)) {
        return false;
    }
    std::array<bool, 64> slots{};
    InventoryCountSavepoint transaction(counts, context.countJournal);
    for (auto const& wrapped : *contentItems) {
        if (!wrapped || wrapped->getId() != Tag::Compound) return false;
        auto const& entry = static_cast<CompoundTag const&>(*wrapped);
        auto const amount = inventoryNumericTag(entry, "Count").value_or(
            inventoryNumericTag(entry, "count").value_or(0));
        if (amount <= 0 || amount > 127) return false;
        auto item = ItemStack::fromTag(entry);
        if (item.isNull() || static_cast<int>(item.mCount) != amount
            || !addInventoryStackRecursive(counts, item, context, depth + 1)) {
            return false;
        }
        // The saved format includes Slot. Validate it when present; older or
        // add-on payloads without slots still count, bounded by the list cap.
        if (auto const slot = inventoryNumericTag(entry, "Slot")) {
            if (!claimInventorySlot(slots, *slot, amount)) return false;
        } else if (auto const slot = inventoryNumericTag(entry, "slot")) {
            if (!claimInventorySlot(slots, *slot, amount)) return false;
        }
    }
    transaction.keep();
    return true;
}

inline void addInventoryStack(
    InventoryItemCounts& counts, ItemStack const& stack,
    InventoryReadContext& context, bool* complete
) {
    try {
        InventoryCountSavepoint transaction(counts, context.countJournal);
        if (addInventoryStackRecursive(counts, stack, context, 0)) {
            transaction.commit();
        } else if (complete) {
            *complete = false;
        }
    } catch (...) {
        if (complete) *complete = false;
    }
}

inline InventoryItemCounts countInventoryItems(
    Inventory& inventory, bool* complete = nullptr,
    IContainerRegistryAccess* registry = nullptr
) {
    InventoryItemCounts counts;
    if (complete) *complete = true;
    InventoryReadContext context;
    context.registry = registry;
    // Keep LHolo's established bounded 36-slot read. Carried container contents
    // are decoded from each stack's already-owned NBT or the live registry on
    // this same game-tick path.
    auto const slots = std::clamp(inventory.getContainerSize(), 0, 36);
    for (int slot = 0; slot < slots; ++slot)
        addInventoryStack(counts, inventory.getItem(slot), context, complete);
    return counts;
}

inline InventoryItemCounts countInventoryItems(LocalPlayer& player, bool* complete = nullptr) {
    auto access = player.getLevel().getContainerRegistryAccess();
    return countInventoryItems(player.getInventory(), complete, &*access);
}
} // namespace lholo::structure
