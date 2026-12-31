// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: asset_manager.cpp
// Brief: The asset manager (asset_manager.hpp) and the built-in Blob and Json loaders.
// ================================================================================================

#include "ember/engine/assets/asset_manager.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/assets/file_header.hpp"
#include "ember/engine/assets/formats/generated/raw.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/time/time.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace ember::assets
{

namespace
{

// ---- Built-in loaders ---------------------------------------------------------------------------

void* load_blob(const LoadContext& context)
{
    return mem::create<BlobAsset>(mem::Tag::Assets, BlobAsset{ context.payload });
}

void unload_blob(void* object, const UnloadContext&)
{
    mem::destroy(static_cast<BlobAsset*>(object));
}

void* load_json(const LoadContext& context)
{
    const std::string_view text{ static_cast<const char*>(static_cast<const void*>(context.payload.data())),
                                 context.payload.size() };
    JsonAsset* const json = mem::create<JsonAsset>(mem::Tag::Assets);

    if (!json->arena.init(json::Document::required_bytes(text), mem::Tag::Assets) ||
        !json->document.parse(text, &json->arena))
    {
        log::error(log::Channel::Assets, "asset %016llx: its JSON does not parse", context.id.value);
        mem::destroy(json);
        return nullptr;
    }

    return json;
}

void unload_json(void* object, const UnloadContext&)
{
    mem::destroy(static_cast<JsonAsset*>(object));
}

bool more_urgent(sys::fs::Priority a, sys::fs::Priority b)
{
    return static_cast<u8>(a) < static_cast<u8>(b);
}

// A handle from one of the manager's own lists: always live, so a stale one is a bug in the manager.
template<typename T>
T& live(Pool<T>& pool, Handle<T> handle)
{
    T* const object = pool.get(handle);
    if (object == nullptr) [[unlikely]]
    {
        fatal_error("assets: a stale handle %08x in the manager's own lists", handle.value);
    }
    return *object;
}

} // namespace

EMBER_COLD_FN const char* state_name(State state)
{
    switch (state)
    {
    case State::Unloaded: return "Unloaded";
    case State::Queued: return "Queued";
    case State::Loading: return "Loading";
    case State::Inflating: return "Inflating";
    case State::Converting: return "Converting";
    case State::Resident: return "Resident";
    case State::Failed: return "Failed";
    }

    return "?";
}

// ---- Lifetime -----------------------------------------------------------------------------------

bool AssetManager::init(const Config& config, sys::fs::AsyncReader& reader)
{
    EMBER_ASSERT_MSG(!initialized(), "assets: the manager is initialized once");
    EMBER_VERIFY_MSG(config.max_packages > 0 && config.max_assets > 0 && config.max_reads > 0,
                     "assets: a manager needs room for a package, an asset and a read");

    const bool tables =
        m_packages.init(config.max_packages, mem::Tag::Assets) && m_records.init(config.max_assets, mem::Tag::Assets) &&
        m_by_id.init(config.max_assets, mem::Tag::Assets) && m_reads.init(config.max_reads, mem::Tag::Assets) &&
        m_read_order.init(config.max_reads, mem::Tag::Assets) &&
        m_inflating.init(config.max_assets, mem::Tag::Assets) &&
        m_candidates.init(config.max_assets, mem::Tag::Assets) && m_groups.init(config.max_reads, mem::Tag::Assets) &&
        m_inflater.init(mem::Tag::Assets);

    if (!tables)
    {
        log::error(log::Channel::Assets, "assets: out of memory for the manager's tables");
        shutdown();
        return false;
    }

    m_groups.resize(config.max_reads);
    m_config = config;
    m_reader = &reader;
    m_mode = Mode::Streaming;
    m_stats = {};
    m_inflate_budget_ticks = static_cast<u64>(config.inflate_budget_us) * time::kTicksPerSecond / 1'000'000u;

    register_loader(AssetType::Blob, { kBlobMagic, kBlobVersion, mem::Tag::Assets, load_blob, unload_blob });
    register_loader(AssetType::Json, { kJsonMagic, kJsonVersion, mem::Tag::Assets, load_json, unload_json });
    return true;
}

void AssetManager::shutdown()
{
    if (m_reader != nullptr)
    {
        // The loader may still be writing into the records' buffers: take every read back first.
        for (const ReadHandle handle : m_read_order)
        {
            m_reader->cancel(live(m_reads, handle).ticket);
            m_reads.destroy(handle);
        }
        m_read_order.clear();

        u32 unreleased = 0;
        while (!m_records.empty())
        {
            AssetRecord& record = *m_records.begin();
            unreleased += record.refs != 0 ? 1u : 0u;
            record.refs = 0;
            destroy_record(m_records.handle_of(record));
        }

        if (unreleased != 0)
        {
            log::warning(log::Channel::Assets, "assets: %u assets were still referenced at shutdown", unreleased);
        }

        while (!m_packages.empty())
        {
            MountedPackage& mounted = *m_packages.begin();
            m_packages.destroy(m_packages.handle_of(mounted));
        }
    }

    m_inflater.shutdown();
    m_groups.shutdown();
    m_candidates.shutdown();
    m_inflating.shutdown();
    m_read_order.shutdown();
    m_reads.shutdown();
    m_by_id.shutdown();
    m_records.shutdown();
    m_packages.shutdown();

    for (LoaderTable& loader : m_loaders)
    {
        loader = {};
    }

    m_reader = nullptr;
}

// ---- Packages -----------------------------------------------------------------------------------

bool AssetManager::mount(const char* path)
{
    EMBER_ASSERT_MSG(initialized(), "assets: mount before init");

    for (const MountedPackage& mounted : m_packages)
    {
        if (std::strcmp(mounted.package.path(), path) == 0)
        {
            log::error(log::Channel::Assets, "%s: already mounted", path);
            return false;
        }
    }

    if (m_packages.full())
    {
        log::error(log::Channel::Assets, "%s: no room for another package (assets::Config::max_packages is %u)", path,
                   m_config.max_packages);
        return false;
    }

    const PackageHandle handle = m_packages.create();
    MountedPackage& mounted = live(m_packages, handle);

    if (!mounted.package.open(path, *m_reader))
    {
        m_packages.destroy(handle);
        return false;
    }

    mounted.sequence = m_next_sequence++;
    log::info(log::Channel::Assets, "Mounted %s (%u assets)", path, static_cast<u32>(mounted.package.entries().size()));
    return true;
}

bool AssetManager::unmount(const char* path)
{
    for (MountedPackage& mounted : m_packages)
    {
        if (std::strcmp(mounted.package.path(), path) != 0)
        {
            continue;
        }

        const PackageHandle handle = m_packages.handle_of(mounted);
        u32 referenced = 0;

        for (const AssetRecord& record : m_records)
        {
            if (record.package == handle.value)
            {
                if (referenced < 4)
                {
                    log::error(log::Channel::Assets, "%s: asset %016llx is still referenced", path, record.id.value);
                }
                ++referenced;
            }
        }

        if (referenced != 0)
        {
            log::error(log::Channel::Assets, "%s: not unmounted, %u of its assets are still referenced", path,
                       referenced);
            return false;
        }

        m_packages.destroy(handle);
        log::info(log::Channel::Assets, "Unmounted %s", path);
        return true;
    }

    log::error(log::Channel::Assets, "%s: not mounted", path);
    return false;
}

void AssetManager::register_loader(AssetType type, const LoaderTable& table)
{
    EMBER_VERIFY_MSG(static_cast<u32>(type) < kAssetTypeCount && table.load != nullptr && table.unload != nullptr,
                     "assets: a loader needs a type, a load and an unload");
    m_loaders[static_cast<u32>(type)] = table;
}

// ---- Requests -----------------------------------------------------------------------------------

AssetHandle AssetManager::request_handle(AssetId id, AssetType type, sys::fs::Priority priority)
{
    EMBER_ASSERT_MSG(initialized(), "assets: request before init");

    if (const AssetHandle* existing = m_by_id.find(id); existing != nullptr)
    {
        AssetRecord& record = live(m_records, *existing);

        if (record.type != type) [[unlikely]]
        {
            log::error(log::Channel::Assets, "asset %016llx: requested as type %u, but it is type %u", id.value,
                       static_cast<u32>(type), static_cast<u32>(record.type));
            return {};
        }

        ++record.refs;
        if (record.state == State::Queued && more_urgent(priority, record.priority))
        {
            record.priority = priority;
        }
        return *existing;
    }

    // The newest mount holding the id.
    const PackageEntry* entry = nullptr;
    PackageHandle package;
    u32 newest = 0;

    for (MountedPackage& mounted : m_packages)
    {
        const PackageEntry* const found = mounted.package.find(id);
        if (found != nullptr && mounted.sequence > newest)
        {
            entry = found;
            package = m_packages.handle_of(mounted);
            newest = mounted.sequence;
        }
    }

    const char* problem = nullptr;
    if (entry == nullptr)
    {
        problem = "is in no mounted package";
    }
    else if (entry->asset_type != type)
    {
        problem = "is in its package as another type";
    }
    else if (m_loaders[static_cast<u32>(type)].load == nullptr)
    {
        problem = "has a type no loader is registered for";
    }
    else if (m_records.full())
    {
        problem = "does not fit: assets::Config::max_assets are requested";
    }

    if (problem != nullptr) [[unlikely]]
    {
        log::error(log::Channel::Assets, "asset %016llx %s", id.value, problem);
        return {};
    }

    const AssetHandle handle = m_records.create();
    AssetRecord& record = live(m_records, handle);
    record.id = id;
    record.type = type;
    record.state = State::Queued;
    record.priority = priority;
    record.refs = 1;
    record.package = package.value;
    record.entry = *entry;

    m_by_id.insert(id, handle);
    ++m_stats.requests;
    return handle;
}

const void* AssetManager::object(AssetHandle handle) const
{
    const AssetRecord* const record = m_records.get(handle);
    return record != nullptr && record->state == State::Resident ? record->object : nullptr;
}

State AssetManager::handle_state(AssetHandle handle) const
{
    const AssetRecord* const record = m_records.get(handle);
    return record != nullptr ? record->state : State::Unloaded;
}

State AssetManager::state(AssetId id) const
{
    const AssetHandle* const handle = m_by_id.find(id);
    return handle != nullptr ? handle_state(*handle) : State::Unloaded;
}

void AssetManager::release_handle(AssetHandle handle)
{
    AssetRecord* const record = m_records.get(handle);
    if (record == nullptr)
    {
        return;
    }

    EMBER_ASSERT_MSG(record->refs > 0, "assets: asset %016llx released more often than requested", record->id.value);
    --record->refs;

    // A record being read stays until its read lands: the loader writes into its buffers.
    if (record->refs == 0 && record->state != State::Loading)
    {
        destroy_record(handle);
    }
}

void AssetManager::destroy_record(AssetHandle handle)
{
    AssetRecord& record = live(m_records, handle);
    EMBER_ASSERT_MSG(record.state != State::Loading, "assets: a record is destroyed while its read is in flight");

    if (record.state == State::Resident)
    {
        // The loader may release what the asset depends on, which destroys other records: the
        // pools do not move, so `record` stays where it is.
        const LoaderTable& loader = m_loaders[static_cast<u32>(record.type)];
        loader.unload(record.object, UnloadContext{ loader.user, this });
        record.object = nullptr;
        --m_stats.resident;
    }

    for (u32 i = 0; i < m_inflating.size(); ++i)
    {
        if (m_inflating[i] == handle)
        {
            m_inflating.erase(i); // keeps the others' order; a new front starts its own stream
            break;
        }
    }

    m_by_id.erase(record.id);
    m_records.destroy(handle); // frees its buffers
}

bool AssetManager::busy() const
{
    if (!m_read_order.empty() || !m_inflating.empty())
    {
        return true;
    }

    for (const AssetRecord& record : m_records)
    {
        if (record.state == State::Queued)
        {
            return true;
        }
    }

    return false;
}

// ---- The frame's work ---------------------------------------------------------------------------

void AssetManager::update()
{
    if (m_mode == Mode::BlockingAtFence)
    {
        wait_all();
    }
    else
    {
        step(true);
    }
}

void AssetManager::wait_all()
{
    step(false);

    while (busy())
    {
        if (!m_read_order.empty())
        {
            m_reader->wait(live(m_reads, m_read_order[0]).ticket);
        }
        else if (m_inflating.empty())
        {
            // Queued, but no read started: the loader's slots are someone else's. Let them land.
            m_reader->drain();
        }

        step(false);

        if (m_read_order.empty() && m_inflating.empty() && busy())
        {
            // Still nothing started after the loader emptied: it takes no requests at all.
            for (AssetRecord& record : m_records)
            {
                if (record.state == State::Queued) [[unlikely]]
                {
                    fail(record, "the loader takes no requests");
                }
            }
        }
    }
}

void AssetManager::step(bool budgeted)
{
    poll_reads();
    inflate(budgeted);
    start_reads();
}

void AssetManager::poll_reads()
{
    for (u32 i = m_read_order.size(); i-- > 0;)
    {
        const ReadHandle read_handle = m_read_order[i];
        Read& read = live(m_reads, read_handle);
        const sys::fs::Status status = m_reader->poll(read.ticket);

        if (status != sys::fs::Status::Done && status != sys::fs::Status::Failed)
        {
            continue;
        }

        m_reader->release(read.ticket);

        for (const AssetHandle handle : read.records)
        {
            AssetRecord& record = live(m_records, handle);
            record.state = State::Queued; // not Loading any more: it may be destroyed now

            if (record.refs == 0)
            {
                destroy_record(handle); // released while it was read
            }
            else if (status == sys::fs::Status::Failed) [[unlikely]]
            {
                fail(record, "its read failed");
            }
            else if (record.entry.compression == Compression::Deflate)
            {
                record.state = State::Inflating;
                record.inflate_fed = 0;
                m_inflating.push_back(handle);
            }
            else
            {
                convert(record);
            }
        }

        m_reads.destroy(read_handle);
        m_read_order.erase_swap(i);
    }
}

void AssetManager::inflate(bool budgeted)
{
    const u64 deadline = time::now() + m_inflate_budget_ticks;

    while (!m_inflating.empty())
    {
        if (budgeted && time::now() >= deadline)
        {
            break;
        }

        const AssetHandle handle = m_inflating[0];
        AssetRecord& record = live(m_records, handle);

        if (record.inflate_fed == 0)
        {
            m_inflater.begin({ record.file.get(), record.entry.bytes });
        }

        const u32 piece = std::min(sys::fs::kChunkBytes, record.entry.stored_bytes - record.inflate_fed);
        const bool last = record.inflate_fed + piece == record.entry.stored_bytes;
        const compression::InflateStatus status =
            m_inflater.feed({ record.stored.get() + record.inflate_fed, piece }, last);
        record.inflate_fed += piece;

        if (status == compression::InflateStatus::Done)
        {
            m_inflating.erase(0);
            m_stats.inflated_bytes += record.entry.bytes;
            record.stored.reset();
            convert(record);
        }
        else if (status == compression::InflateStatus::Failed || last) [[unlikely]]
        {
            m_inflating.erase(0);
            fail(record, "it does not inflate to its size");
        }
    }
}

void AssetManager::start_reads()
{
    const u32 free_reads = m_config.max_reads - m_read_order.size();
    if (free_reads == 0)
    {
        return;
    }

    m_candidates.clear();
    for (const AssetRecord& record : m_records)
    {
        if (record.state == State::Queued)
        {
            m_candidates.push_back({ record.package, static_cast<u64>(record.entry.offset_sectors) * kSectorBytes,
                                     record.entry.stored_bytes, record.priority, m_records.handle_of(record).value });
        }
    }

    if (m_candidates.empty())
    {
        return;
    }

    const u32 group_count = plan_reads({ m_candidates.data(), m_candidates.size() }, { m_groups.data(), free_reads });

    for (u32 g = 0; g < group_count; ++g)
    {
        const ReadGroup& group = m_groups[g];
        const ReadHandle read_handle = m_reads.create();
        Read& read = live(m_reads, read_handle);

        for (u32 k = 0; k < group.count; ++k)
        {
            const ReadCandidate& candidate = m_candidates[group.first + k];
            const AssetHandle handle{ candidate.request };
            AssetRecord& record = live(m_records, handle);
            const bool deflated = record.entry.compression == Compression::Deflate;

            // Whole 64-byte units at 64: what a plain read's SIF DMA needs, and kFileAlignment.
            record.file = mem::make_unique<u8[]>(m_loaders[static_cast<u32>(record.type)].tag,
                                                 sys::fs::round_up_64(record.entry.bytes), mem::Alignment::Align64);
            if (deflated)
            {
                record.stored = mem::make_unique<u8[]>(
                    mem::Tag::Assets, sys::fs::round_up_64(record.entry.stored_bytes), mem::Alignment::Align64);
            }

            read.pieces.push_back(
                { candidate.offset, candidate.bytes, deflated ? record.stored.get() : record.file.get() });
            read.records.push_back(handle);
        }

        const Handle<MountedPackage> package_handle{ m_candidates[group.first].package };
        const sys::fs::FileId file = live(m_packages, package_handle).package.file();

        if (group.count == 1)
        {
            const sys::fs::Piece& piece = read.pieces[0];
            read.ticket = m_reader->submit({ file, piece.offset, piece.bytes, piece.dest, group.priority });
        }
        else
        {
            read.ticket = m_reader->submit_gather(file, { read.pieces.data(), read.pieces.size() }, group.priority);
        }

        if (!read.ticket.valid())
        {
            // The loader's slots are full: these wait for a later update.
            for (const AssetHandle handle : read.records)
            {
                AssetRecord& record = live(m_records, handle);
                record.file.reset();
                record.stored.reset();
            }
            m_reads.destroy(read_handle);
            break;
        }

        for (const AssetHandle handle : read.records)
        {
            live(m_records, handle).state = State::Loading;
        }

        m_read_order.push_back(read_handle);
        if (group.count == 1)
        {
            ++m_stats.plain_reads;
        }
        else
        {
            ++m_stats.gathered_reads;
            m_stats.gathered_entries += group.count;
        }
    }
}

void AssetManager::convert(AssetRecord& record)
{
    const LoaderTable& loader = m_loaders[static_cast<u32>(record.type)];
    record.state = State::Converting;

    const std::span<const u8> file{ record.file.get(), record.entry.bytes };
    FileHeader header;
    const HeaderCheck check = check_header(file, loader.magic, loader.version, kVerifyPayloadHashes, header);

    if (check != HeaderCheck::Ok) [[unlikely]]
    {
        char what[32];
        std::snprintf(what, sizeof(what), "entry %016llx", record.id.value);
        char message[192];
        fail(record, describe_header_check(check, what, header, loader.magic, loader.version, message));
        return;
    }

    const LoadContext context{ record.id,   record.type, file, file.subspan(sizeof(FileHeader), header.payload_bytes),
                               loader.user, this };
    record.object = loader.load(context);

    if (record.object == nullptr) [[unlikely]]
    {
        fail(record, "its loader refused it");
        return;
    }

    record.state = State::Resident;
    ++m_stats.resident;
}

EMBER_COLD_FN void AssetManager::fail(AssetRecord& record, const char* why)
{
    log::error(log::Channel::Assets, "asset %016llx failed: %s", record.id.value, why);
    record.state = State::Failed;
    record.file.reset();
    record.stored.reset();
    ++m_stats.failures;
}

} // namespace ember::assets
