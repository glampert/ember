// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: asset_manager.hpp
// Brief: The asset manager (streaming.md §2-3, D-68): mounted packages, assets requested by id and
//        loaded through the background loader, deflated entries inflated on the EE under a frame
//        budget, each entry turned into a typed object by its type's loader.
//
//   // game::Config: config.assets.enabled = true;   (game::run owns the manager: Game::assets())
//   assets().mount("data/packages/my-game/main.epk");
//   m_config = assets().request<assets::JsonAsset>(assets::asset_id("config.json"));
//   assets().wait_all();                                    // a loading screen; or poll state()
//   if (const assets::JsonAsset* json = assets().get(m_config)) { ... json->document.root() ... }
//   assets().release(m_config);                             // in shutdown()
//
// Lifecycle of a request: Queued -> Loading (read) -> Inflating (deflated entries) -> Converting
// (the loader) -> Resident, or Failed. Requests of one id share one record and count references;
// the last release frees it. Each update plans the queued entries' reads: neighbours in a package
// are gathered into one read (read_plan.hpp). M4 keeps what is requested resident: budgets,
// eviction and the streaming heap are M9's.
//
// The manager keeps each entry's cooked file for the asset's lifetime, so a loader's object may
// point into it (PS2 data is used in place: a texture's pixels, a model's batches). Main thread only.
// ================================================================================================
#pragma once

#include "ember/engine/assets/formats/generated/common.hpp"
#include "ember/engine/assets/package.hpp"
#include "ember/engine/assets/read_plan.hpp"
#include "ember/engine/compression/compression.hpp"
#include "ember/engine/containers/array.hpp"
#include "ember/engine/containers/hash_map.hpp"
#include "ember/engine/containers/pool.hpp"
#include "ember/engine/json/document.hpp"
#include "ember/engine/mem/linear_arena.hpp"
#include "ember/engine/sys/fs/async_reader.hpp"

#include <span>

namespace ember
{

template<>
struct Hash<assets::AssetId>
{
    u32 operator()(assets::AssetId id) const { return Hash<u64>{}(id.value); }
};

} // namespace ember

namespace ember::assets
{

struct Config
{
    bool enabled = false; // game::run starts a manager (and the engine's AsyncReader)
    u32 max_packages = 4;
    u32 max_assets = 256;
    u32 max_reads = 8;            // reads in flight at once, gathered or not
    u32 inflate_budget_us = 1000; // each update's time for inflating, in Streaming mode
};

enum class State : u8
{
    Unloaded, // no such request: an invalid or released handle, an unknown id
    Queued,
    Loading,
    Inflating,
    Converting,
    Resident,
    Failed,
};

const char* state_name(State state);

enum class Mode : u8
{
    Streaming,       // each update does what its budget allows
    BlockingAtFence, // each update finishes every request (smoketests: no timing in the results)
};

class AssetManager;

// What a loader is given: the entry's cooked file, its FileHeader already checked, and the
// manager, so it can request what the asset depends on (a texture's fallback) and release it in
// unload.
struct LoadContext
{
    AssetId id;
    AssetType type = AssetType::Blob;
    std::span<const u8> file;    // the whole cooked file, kept until unload
    std::span<const u8> payload; // what follows its FileHeader
    void* user = nullptr;        // the LoaderTable's
    AssetManager* manager = nullptr;
};

struct UnloadContext
{
    void* user = nullptr; // the LoaderTable's
    AssetManager* manager = nullptr;
};

// How one AssetType becomes an object. load returns it (null: refused, logged by the loader);
// unload destroys it. The cooked file outlives the object. `user` reaches what the loader builds
// with (the renderer, for textures).
struct LoaderTable
{
    u32 magic = 0;
    u16 version = 0;
    mem::Tag tag = mem::Tag::Assets; // the cooked files' tag
    void* (*load)(const LoadContext& context) = nullptr;
    void (*unload)(void* object, const UnloadContext& context) = nullptr;
    void* user = nullptr;
};

// Built-in assets.
struct BlobAsset
{
    std::span<const u8> bytes;
};

struct JsonAsset
{
    mem::LinearArena arena; // the document's nodes
    json::Document document;
};

// The AssetType each asset class loads from (specialized next to the class).
template<typename T>
struct AssetTraits;

template<>
struct AssetTraits<BlobAsset>
{
    static constexpr AssetType kType = AssetType::Blob;
};

template<>
struct AssetTraits<JsonAsset>
{
    static constexpr AssetType kType = AssetType::Json;
};

// One requested asset (the manager's; games hold Asset<T>).
struct AssetRecord
{
    AssetId id;
    AssetType type = AssetType::Blob;
    State state = State::Queued;
    sys::fs::Priority priority = sys::fs::Priority::Normal;
    u32 refs = 0;
    u32 package = 0;             // its MountedPackage's handle value
    PackageEntry entry = {};     // where it is and how it is stored
    mem::UniquePtr<u8[]> file;   // the cooked file (entry.bytes, rounded up to 64)
    mem::UniquePtr<u8[]> stored; // a deflated entry's bytes as read, until inflated
    u32 inflate_fed = 0;         // of stored_bytes
    void* object = nullptr;      // the loader's, once Resident
};

using AssetHandle = Handle<AssetRecord>;

// One reference to an asset of type T: request() gives one, release() gives it back.
template<typename T>
struct Asset
{
    AssetHandle handle;

    bool valid() const { return handle.is_valid(); }
};

struct AssetManagerStats
{
    u32 requests = 0;         // request() calls that found their entry
    u32 plain_reads = 0;      // entries read on their own
    u32 gathered_reads = 0;   // reads of two entries or more
    u32 gathered_entries = 0; // the entries those read
    u64 inflated_bytes = 0;
    u32 resident = 0; // now
    u32 failures = 0;
};

class AssetManager final
{
public:
    AssetManager() = default;
    ~AssetManager() { shutdown(); }

    AssetManager(const AssetManager&) = delete;
    AssetManager& operator=(const AssetManager&) = delete;

    // Allocates the tables (Tag::Assets) and registers the built-in loaders. `reader` is used for
    // every read and must outlive the manager.
    bool init(const Config& config, sys::fs::AsyncReader& reader);
    // Cancels reads in flight, unloads everything (naming what was never released), unmounts.
    void shutdown();
    bool initialized() const { return m_reader != nullptr; }

    // Load time. A later mount wins over an earlier one for an id both hold.
    bool mount(const char* path);
    // Refused, naming the ids, while assets from the package are referenced.
    bool unmount(const char* path);

    // A loader for `type`, replacing the one registered (renderer::register_asset_loaders adds
    // textures). A loader may request and release assets from load and unload.
    void register_loader(AssetType type, const LoaderTable& table);

    // A reference to the asset, queued if it is not loaded yet. Invalid, logged, for an id no
    // mounted package holds, an entry of another type than T, a type with no loader, or a full table.
    template<typename T>
    Asset<T> request(AssetId id, sys::fs::Priority priority = sys::fs::Priority::Normal)
    {
        return Asset<T>{ request_handle(id, AssetTraits<T>::kType, priority) };
    }

    // The object once Resident, else null.
    template<typename T>
    const T* get(Asset<T> asset) const
    {
        return static_cast<const T*>(object(asset.handle));
    }

    template<typename T>
    State state(Asset<T> asset) const
    {
        return handle_state(asset.handle);
    }

    // The state of the request for `id` (Unloaded when nobody requested it).
    State state(AssetId id) const;

    template<typename T>
    void release(Asset<T>& asset)
    {
        release_handle(asset.handle);
        asset.handle = {};
    }

    // Releases each asset of the span. Invalid and already released ones are skipped.
    template<typename T, usize Extent>
    void release(std::span<Asset<T>, Extent> assets)
    {
        for (Asset<T>& asset : assets)
        {
            release(asset);
        }
    }

    // A plain array, passed directly: T cannot be deduced through its conversion to a span.
    template<typename T, usize N>
    void release(Asset<T> (&assets)[N])
    {
        release(std::span{ assets });
    }

    // Once a frame (game::run calls it before Game::update): reads landed, inflating, loaders,
    // new reads.
    void update();
    // Finishes every request (a loading screen).
    void wait_all();

    void set_mode(Mode mode) { m_mode = mode; }
    Mode mode() const { return m_mode; }

    // Something queued, being read or being inflated.
    bool busy() const;
    const AssetManagerStats& stats() const { return m_stats; }

private:
    struct MountedPackage
    {
        Package package;
        u32 sequence = 0; // mount order: the newest wins
    };
    using PackageHandle = Handle<MountedPackage>;

    struct Read
    {
        sys::fs::Ticket ticket;
        FixedArray<sys::fs::Piece, kMaxGatherPieces> pieces; // the loader reads them while in flight
        FixedArray<AssetHandle, kMaxGatherPieces> records;
    };
    using ReadHandle = Handle<Read>;

    AssetHandle request_handle(AssetId id, AssetType type, sys::fs::Priority priority);
    const void* object(AssetHandle handle) const;
    State handle_state(AssetHandle handle) const;
    void release_handle(AssetHandle handle);

    void step(bool budgeted);
    void poll_reads();
    void inflate(bool budgeted);
    void start_reads();
    void convert(AssetRecord& record);
    void fail(AssetRecord& record, const char* why);
    void destroy_record(AssetHandle handle);

    Config m_config;
    sys::fs::AsyncReader* m_reader = nullptr;
    Mode m_mode = Mode::Streaming;

    Pool<MountedPackage> m_packages;
    Pool<AssetRecord> m_records;
    HashMap<AssetId, AssetHandle> m_by_id;
    Pool<Read> m_reads;
    Array<ReadHandle> m_read_order; // the reads in flight, oldest first (wait_all waits on it)
    Array<AssetHandle> m_inflating; // in the order their reads landed
    Array<ReadCandidate> m_candidates;
    Array<ReadGroup> m_groups;
    compression::Inflater m_inflater;
    LoaderTable m_loaders[kAssetTypeCount] = {};
    u32 m_next_sequence = 1;
    u64 m_inflate_budget_ticks = 0;
    AssetManagerStats m_stats;
};

} // namespace ember::assets
