#include "structure/MaterialLedger.h"
#include "structure/MaterialLedgerWorker.h"
#include "structure/InventoryCountJournal.h"

#include <Windows.h>
#include <Psapi.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
volatile std::uint64_t materialBenchChecksum{};

template <class Work>
double medianMicros(Work&& work, int repeats) {
    work();
    std::vector<double> samples;
    samples.reserve(repeats);
    for (int repeat = 0; repeat < repeats; ++repeat) {
        auto const started = Clock::now();
        work();
        samples.push_back(std::chrono::duration<double, std::micro>(Clock::now() - started).count());
    }
    std::sort(samples.begin(), samples.end());
    return samples[samples.size() / 2];
}

struct LedgerFixture {
    std::shared_ptr<lholo::structure::LoadedStructure> loaded;
    std::shared_ptr<lholo::structure::detail::material::Palette> palette;
    lholo::structure::detail::material::Input input;

    explicit LedgerFixture(std::size_t cells) {
        using namespace lholo::structure;
        using namespace lholo::structure::detail::material;
        if (!cells) throw std::invalid_argument("cells must be positive");
        constexpr int sizeY = 64, sizeZ = 64;
        loaded = std::make_shared<LoadedStructure>();
        loaded->sizeX = static_cast<int>((cells + sizeY * sizeZ - 1) / (sizeY * sizeZ));
        loaded->sizeY = sizeY;
        loaded->sizeZ = sizeZ;
        loaded->volume = cells;
        loaded->primaryBlocks = cells;
        loaded->generation = 1;

        auto const block = reinterpret_cast<Block const*>(static_cast<std::uintptr_t>(0x1000));
        StructureBlock value{};
        value.block = block;
        value.materialIndex = 0;
        value.liquidMaterialIndex = -1;
        value.sourceIndex = 0;
        if (!loaded->renderBlocks.beginCompact(sizeY, sizeZ, cells - 1, 1))
            throw std::runtime_error("compact fixture initialization failed");
        loaded->renderBlocks.addPalette(value);
        loaded->renderBlocks.reserveCompact(cells);
        for (std::size_t index = 0; index < cells; ++index)
            loaded->renderBlocks.appendCompact(index, 0);
        loaded->renderBlocks.finishCompact();

        palette = std::make_shared<Palette>();
        palette->source = loaded;
        Definition definition{};
        definition.bucket = 0;
        definition.quantity = 1;
        palette->definitions.emplace(block, definition);
        palette->rows.resize(1);
        palette->rows[0].key = "bench:item";
        palette->rows[0].typeName = "bench:block";
        palette->rows[0].itemId = "bench:item";

        std::vector<std::uint8_t> observations(cells, materialObservation(1, false));
        input.key.structureGeneration = 1;
        input.key.layerDisplayMode = LayerDisplayMode::All;
        input.key.layerAxis = LayerAxis::Y;
        input.structure = loaded;
        auto pages=std::make_shared<lholo::projection::MaterialPresence>(observations.size());
        for(std::size_t i=0;i<observations.size();++i)pages->set(i,observations[i]);
        input.materialTypePresent=std::move(pages);
    }
};

void validateLedger(lholo::structure::detail::material::Ledger const& ledger, std::size_t cells) {
    if (ledger.whole.rows.size() != 1 || ledger.visible.rows.size() != 1)
        throw std::runtime_error("material bench row count mismatch");
    auto const& whole = ledger.whole.rows[0];
    auto const& visible = ledger.visible.rows[0];
    if (whole.total != cells || whole.placed != cells || whole.unknown != 0 ||
        visible.total != cells || visible.placed != cells || visible.unknown != 0)
        throw std::runtime_error("material bench ledger mismatch");
    materialBenchChecksum += whole.total + visible.placed;
}

void inventoryJournalBench() {
    using namespace lholo::structure;
    constexpr std::size_t updates = 4096;
    auto const elapsed = medianMicros([] {
        InventoryItemCounts counts;
        InventoryCountJournal journal;
        auto const savepoint = journal.savepoint();
        for (std::size_t index = 0; index < updates; ++index) {
            auto id = "bench:item_" + std::to_string(index % 64);
            ++journal.record(counts, id)->second;
        }
        journal.commit(savepoint);
        auto const rollbackPoint = journal.savepoint();
        for (std::size_t index = 0; index < updates; ++index) {
            auto id = "bench:item_" + std::to_string(index % 64);
            ++journal.record(counts, id)->second;
        }
        journal.rollback(counts, rollbackPoint);
        materialBenchChecksum += counts.size();
    }, 7);
    std::printf("inventory_journal synthetic_updates=%zu commit_and_rollback_us=%.3f native_inventory=NOT_RUN\n",
        updates, elapsed);
}
} // namespace

int materialLedgerBench(std::size_t cells) {
    using namespace lholo::structure::detail;
    try {
        LedgerFixture fixture(cells);
        int const repeats = cells >= 5000000 ? 5 : cells >= 1000000 ? 7 : 9;
        auto const snapshotUs = medianMicros([&] {
            std::vector<std::uint8_t> copy(fixture.input.materialTypePresent->flatten());
            materialBenchChecksum += copy.back();
        }, repeats);
        auto const directUs = medianMicros([&] {
            auto ledger = material::buildLedger(fixture.palette, fixture.input, std::nullopt);
            validateLedger(ledger, cells);
        }, repeats);

        PersistentResultWorker<material::Ledger> worker;
        auto const workerUs = medianMicros([&] {
            bool const accepted = worker.submit([palette = fixture.palette, input = fixture.input]() mutable {
                return material::buildLedger(std::move(palette), std::move(input), std::nullopt);
            });
            if (!accepted) throw std::runtime_error("material bench worker rejected task");
            while (worker.busy()) std::this_thread::yield();
            if (worker.consumeFailed()) throw std::runtime_error("material bench worker failed");
            auto ledger = worker.poll();
            if (!ledger) throw std::runtime_error("material bench worker returned no result");
            validateLedger(*ledger, cells);
        }, repeats);
        worker.stop();

        auto retained = material::buildLedger(fixture.palette, fixture.input, std::nullopt);
        validateLedger(retained, cells);
        PROCESS_MEMORY_COUNTERS_EX counters{};
        counters.cb = sizeof(counters);
        if (!GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
            throw std::runtime_error("GetProcessMemoryInfo failed");
        std::printf("material_ledger cells=%zu repeats=%d direct_us=%.3f persistent_worker_us=%.3f snapshot_copy_us=%.3f checksum=%llu\n",
            cells, repeats, directUs, workerUs, snapshotUs,
            static_cast<unsigned long long>(materialBenchChecksum));
        std::printf("material_memory cells=%zu source_storage_bytes=%zu snapshot_bytes=%zu retained_observations_bytes=%zu working_set_bytes=%zu peak_working_set_bytes=%zu private_bytes=%zu\n",
            cells, fixture.loaded->renderBlocks.storageBytes(),
            fixture.input.materialTypePresent->size(), retained.observations.capacity(),
            static_cast<std::size_t>(counters.WorkingSetSize),
            static_cast<std::size_t>(counters.PeakWorkingSetSize),
            static_cast<std::size_t>(counters.PrivateUsage));
        inventoryJournalBench();
        return 0;
    } catch (std::exception const& error) {
        std::fprintf(stderr, "material_ledger cells=%zu ERROR=%s\n", cells, error.what());
        return 1;
    }
}
