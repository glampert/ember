// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: disc_reader_tests.cpp
// Brief: The disc reader (engine/sys/fs/disc_reader.hpp) over ISO9660 images built in memory: the
//        index, lookups, reads through the bounce buffer and straight to the destination, file
//        slots, damaged images and drive errors. Runs on both platforms: only the sector source
//        is faked.
// ================================================================================================

#include "ember/engine/mem/mem.hpp"
#include "ember/engine/sys/fs/disc_reader.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;
using namespace ember::sys::fs::detail;

namespace
{

constexpr u32 kSector = kDiscSectorBytes;

u8 file_byte(u32 salt, u32 offset)
{
    const u32 value = (offset + salt * 7919u) * 2654435761u;
    return static_cast<u8>((value >> 24) ^ (offset >> 11));
}

void put_le32(u8* at, u32 value)
{
    at[0] = static_cast<u8>(value);
    at[1] = static_cast<u8>(value >> 8);
    at[2] = static_cast<u8>(value >> 16);
    at[3] = static_cast<u8>(value >> 24);
}

void put_both32(u8* at, u32 value)
{
    put_le32(at, value);
    at[4] = static_cast<u8>(value >> 24); // big-endian copy
    at[5] = static_cast<u8>(value >> 16);
    at[6] = static_cast<u8>(value >> 8);
    at[7] = static_cast<u8>(value);
}

// A minimal ISO9660 writer: a primary descriptor and a terminator, directory extents with "." and
// "..", files on whole sectors, records never crossing a sector. No path tables: the reader does
// not use them. Parents are added before their children.
class IsoBuilder
{
public:
    static constexpr u32 kMaxNodes = 128;

    IsoBuilder() { m_nodes[0] = { "", true, 0, 0, 0, 0, 0, 0 }; }
    ~IsoBuilder() { mem::free(m_image); }

    u32 directory(u32 parent, const char* name) { return add(parent, name, true, 0); }
    u32 file(u32 parent, const char* name, u32 bytes) { return add(parent, name, false, bytes); }
    void set_flags(u32 node, u8 flags) { m_nodes[node].flags = flags; }

    // The image, or null when it did not fit kMaxNodes. The data of file node N is
    // file_byte(N, offset).
    const u8* build()
    {
        if (m_overflow)
        {
            return nullptr;
        }

        // Extent sizes, then LBAs: descriptors at 16-17, directories from 18, then files.
        u32 lba = 18;
        for (u32 n = 0; n < m_count; ++n)
        {
            if (m_nodes[n].is_directory)
            {
                m_nodes[n].bytes = directory_bytes(n);
                m_nodes[n].lba = lba;
                lba += m_nodes[n].bytes / kSector;
            }
        }
        for (u32 n = 0; n < m_count; ++n)
        {
            if (!m_nodes[n].is_directory)
            {
                m_nodes[n].lba = m_nodes[n].bytes > 0 ? lba : 0;
                lba += (m_nodes[n].bytes + kSector - 1) / kSector;
            }
        }

        m_sectors = lba;
        m_image = static_cast<u8*>(mem::alloc(m_sectors * kSector, mem::Tag::Tests));
        std::memset(m_image, 0, m_sectors * kSector);

        u8* pvd = m_image + 16 * kSector;
        pvd[0] = 1;
        std::memcpy(pvd + 1, "CD001", 5);
        pvd[6] = 1;
        write_record(pvd + 156, m_nodes[0], "\0", 1);
        u8* terminator = m_image + 17 * kSector;
        terminator[0] = 255;
        std::memcpy(terminator + 1, "CD001", 5);
        terminator[6] = 1;

        for (u32 n = 0; n < m_count; ++n)
        {
            const Node& node = m_nodes[n];
            if (node.is_directory)
            {
                write_directory(n);
            }
            else
            {
                u8* data = m_image + node.lba * kSector;
                for (u32 i = 0; i < node.bytes; ++i)
                {
                    data[i] = file_byte(n, i);
                }
            }
        }
        return m_image;
    }

    u8* image() { return m_image; }
    u32 sectors() const { return m_sectors; }
    u32 lba(u32 node) const { return m_nodes[node].lba; }

private:
    struct Node
    {
        const char* name;
        bool is_directory;
        u32 parent;
        u32 bytes;
        u32 lba;
        u8 flags;
        u8 pad0;
        u16 pad1;
    };

    u32 add(u32 parent, const char* name, bool is_directory, u32 bytes)
    {
        if (m_count == kMaxNodes)
        {
            m_overflow = true;
            return 0;
        }
        m_nodes[m_count] = { name, is_directory, parent, bytes, 0, 0, 0, 0 };
        return m_count++;
    }

    static u32 record_bytes(u32 name_bytes)
    {
        const u32 bytes = 33 + name_bytes;
        return bytes + (bytes & 1u);
    }

    // Walks the records' placement: "." and "..", then the children in node order.
    template<typename Visit>
    u32 place_records(u32 directory, Visit visit) const
    {
        u32 offset = 0;
        const auto place = [&](u32 node, const char* name, u32 name_bytes)
        {
            const u32 bytes = record_bytes(name_bytes);
            if (offset % kSector + bytes > kSector)
            {
                offset = (offset / kSector + 1) * kSector;
            }
            visit(offset, node, name, name_bytes);
            offset += bytes;
        };

        place(directory, "\0", 1);
        place(m_nodes[directory].parent, "\1", 1);
        for (u32 n = 1; n < m_count; ++n)
        {
            if (m_nodes[n].parent == directory)
            {
                place(n, m_nodes[n].name, static_cast<u32>(std::strlen(m_nodes[n].name)));
            }
        }
        return (offset + kSector - 1) / kSector * kSector;
    }

    u32 directory_bytes(u32 directory) const
    {
        return place_records(directory, [](u32, u32, const char*, u32) {});
    }

    void write_record(u8* at, const Node& node, const char* name, u32 name_bytes) const
    {
        at[0] = static_cast<u8>(record_bytes(name_bytes));
        put_both32(at + 2, node.lba);
        put_both32(at + 10, node.bytes);
        at[25] = static_cast<u8>((node.is_directory ? 0x02 : 0x00) | node.flags);
        at[28] = 1; // volume sequence number
        at[31] = 1;
        at[32] = static_cast<u8>(name_bytes);
        std::memcpy(at + 33, name, name_bytes);
    }

    void write_directory(u32 directory)
    {
        u8* extent = m_image + m_nodes[directory].lba * kSector;
        place_records(directory, [&](u32 offset, u32 node, const char* name, u32 name_bytes)
                      { write_record(extent + offset, m_nodes[node], name, name_bytes); });
    }

    Node m_nodes[kMaxNodes];
    u32 m_count = 1;
    bool m_overflow = false;
    u8* m_image = nullptr;
    u32 m_sectors = 0;
};

// Reads sectors out of an image; counts calls and can fail on demand.
struct FakeDrive
{
    const u8* image = nullptr;
    u32 sectors = 0;
    u32 calls = 0;
    u32 misaligned = 0;
    bool fail = false;

    static bool read(void* context, u32 lba, u32 count, void* dst)
    {
        FakeDrive& drive = *static_cast<FakeDrive*>(context);
        ++drive.calls;
        if ((reinterpret_cast<usize>(dst) & 63u) != 0)
        {
            ++drive.misaligned;
        }
        if (drive.fail || lba + count > drive.sectors)
        {
            return false;
        }
        std::memcpy(dst, drive.image + lba * kSector, count * kSector);
        return true;
    }

    SectorSource source() { return { &FakeDrive::read, this }; }
};

// The tree most tests read:
//   SYSTEM.CNF;1 (60 bytes), README.;1 (5000 bytes, no extension)
//   DATA/BIG.BIN;1 (100 KiB + 37), DATA/EMPTY.BIN;1 (0), DATA/SUB/DEEP.TXT;1 (3 bytes)
//   MANY/F00.BIN;1 ... F79.BIN;1 (100 bytes each): the folder's records fill two sectors
struct Tree
{
    IsoBuilder iso;
    u32 system_cnf = 0;
    u32 readme = 0;
    u32 big = 0;
    u32 empty = 0;
    u32 deep = 0;
    u32 many_first = 0;
    char names[80][16];

    Tree()
    {
        system_cnf = iso.file(0, "SYSTEM.CNF;1", 60);
        readme = iso.file(0, "README.;1", 5000);
        const u32 data = iso.directory(0, "DATA");
        const u32 many = iso.directory(0, "MANY");
        big = iso.file(data, "BIG.BIN;1", 100 * 1024 + 37);
        empty = iso.file(data, "EMPTY.BIN;1", 0);
        const u32 sub = iso.directory(data, "SUB");
        deep = iso.file(sub, "DEEP.TXT;1", 3);
        for (u32 i = 0; i < 80; ++i)
        {
            names[i][0] = 'F';
            names[i][1] = static_cast<char>('0' + i / 10);
            names[i][2] = static_cast<char>('0' + i % 10);
            std::memcpy(&names[i][3], ".BIN;1", 7);
            const u32 node = iso.file(many, names[i], 100);
            many_first = i == 0 ? node : many_first;
        }
    }
};

bool matches_file(const u8* bytes, u32 node, u32 offset, u32 count)
{
    for (u32 i = 0; i < count; ++i)
    {
        if (bytes[i] != file_byte(node, offset + i))
        {
            return false;
        }
    }
    return true;
}

u8* alloc_buffer(u32 bytes)
{
    return static_cast<u8*>(mem::alloc(bytes + 128, mem::Tag::Tests, mem::Alignment::Align64));
}

const char* mount_failure(IsoBuilder& iso)
{
    FakeDrive drive{ iso.image(), iso.sectors() };
    DiscReader reader;
    const char* failure = nullptr;
    if (reader.mount(drive.source(), &failure))
    {
        reader.unmount();
        return nullptr;
    }
    return failure != nullptr ? failure : "(no reason)";
}

} // namespace

EMBER_TEST(DiscReader, IndexesAndFindsAnyCase)
{
    Tree tree;
    EMBER_REQUIRE(tree.iso.build() != nullptr);
    FakeDrive drive{ tree.iso.image(), tree.iso.sectors() };

    DiscReader reader;
    const char* failure = nullptr;
    EMBER_REQUIRE(reader.mount(drive.source(), &failure));
    EMBER_CHECK_EQ(reader.stats().files, 85u);
    EMBER_CHECK_EQ(reader.stats().directories, 4u);
    EMBER_CHECK(reader.stats().index_bytes > 0u);

    DiscEntry entry;
    EMBER_CHECK(reader.find("data/big.bin", entry) && !entry.is_directory && entry.bytes == 100u * 1024u + 37u);
    EMBER_CHECK(reader.find("DATA/Big.Bin;1", entry) && entry.lba == tree.iso.lba(tree.big));
    EMBER_CHECK(reader.find("/data//big.bin", entry));
    EMBER_CHECK(reader.find("data\\sub\\deep.txt", entry) && entry.bytes == 3u);
    EMBER_CHECK(reader.find("readme", entry) && entry.bytes == 5000u); // "README.;1"
    EMBER_CHECK(reader.find("system.cnf", entry));
    EMBER_CHECK(reader.find("many/f79.bin", entry) && entry.bytes == 100u); // the folder's second sector
    EMBER_CHECK(reader.find("data", entry) && entry.is_directory);
    EMBER_CHECK(reader.find("data/sub/", entry) && entry.is_directory);
    EMBER_CHECK(reader.find("", entry) && entry.is_directory); // the root
    EMBER_CHECK(!reader.find("data/missing.bin", entry));
    EMBER_CHECK(!reader.find("readme.", entry));
    EMBER_CHECK(!reader.find("big.bin", entry));

    EMBER_CHECK_EQ(reader.open("data"), -1); // a folder
    EMBER_CHECK_EQ(reader.open("nothing"), -1);
    EMBER_CHECK_EQ(drive.misaligned, 0u);
    reader.unmount();
    EMBER_CHECK(!reader.mounted());
    EMBER_CHECK(!reader.find("data/big.bin", entry));
}

EMBER_TEST(DiscReader, FirstOfNamesDifferingInCaseWins)
{
    // ISO9660 names are upper case, but a foreign image can hold "A.BIN" and "a.bin": lookups
    // ignore case, so the first record keeps the name.
    IsoBuilder iso;
    const u32 upper = iso.file(0, "A.BIN;1", 10);
    iso.file(0, "a.bin;1", 20);
    EMBER_REQUIRE(iso.build() != nullptr);
    FakeDrive drive{ iso.image(), iso.sectors() };

    DiscReader reader;
    const char* failure = nullptr;
    EMBER_REQUIRE(reader.mount(drive.source(), &failure));
    EMBER_CHECK_EQ(reader.stats().files, 2u);

    DiscEntry entry;
    EMBER_CHECK(reader.find("a.bin", entry) && entry.bytes == 10u && entry.lba == iso.lba(upper));
    EMBER_CHECK(reader.find("A.BIN;1", entry) && entry.bytes == 10u);
    reader.unmount();
}

EMBER_TEST(DiscReader, ReadsMatchAtAnyOffsetAndDestination)
{
    Tree tree;
    EMBER_REQUIRE(tree.iso.build() != nullptr);
    FakeDrive drive{ tree.iso.image(), tree.iso.sectors() };
    DiscReader reader;
    const char* failure = nullptr;
    EMBER_REQUIRE(reader.mount(drive.source(), &failure));

    const u32 size = 100 * 1024 + 37;
    const s32 file = reader.open("data/big.bin");
    EMBER_REQUIRE(file >= 0);
    EMBER_CHECK_EQ(reader.size(file), static_cast<u64>(size));

    // Whole, into an aligned buffer.
    u8* buffer = alloc_buffer(size);
    EMBER_CHECK_EQ(reader.read(file, buffer, size), static_cast<s64>(size));
    EMBER_CHECK(matches_file(buffer, tree.big, 0, size));
    EMBER_CHECK_EQ(reader.read(file, buffer, 10), 0ll); // at the end

    // Odd offsets, lengths and destinations, against the pattern.
    u32 random = 12345;
    for (u32 i = 0; i < 300; ++i)
    {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        const u32 offset = random % size;
        const u32 bytes = 1 + (random >> 8) % 9000;
        const u32 shift = (random >> 4) % 64;
        const u32 expected = bytes < size - offset ? bytes : size - offset;

        EMBER_REQUIRE(reader.seek(file, offset));
        std::memset(buffer, 0xCD, size);
        EMBER_CHECK_EQ(reader.read(file, buffer + shift, bytes), static_cast<s64>(expected));
        EMBER_CHECK(matches_file(buffer + shift, tree.big, offset, expected));
        EMBER_CHECK_EQ(buffer[shift + expected], 0xCD); // nothing past the clamp
    }

    EMBER_CHECK(reader.seek(file, size));
    EMBER_CHECK(!reader.seek(file, size + 1ull));

    // The empty file and a small one.
    const s32 empty = reader.open("data/empty.bin");
    EMBER_CHECK(empty >= 0 && reader.size(empty) == 0u);
    EMBER_CHECK_EQ(reader.read(empty, buffer, 100), 0ll);
    const s32 deep = reader.open("DATA/SUB/DEEP.TXT;1");
    EMBER_CHECK_EQ(reader.read(deep, buffer + 1, 100), 3ll);
    EMBER_CHECK(matches_file(buffer + 1, tree.deep, 0, 3));

    EMBER_CHECK_EQ(drive.misaligned, 0u);
    reader.close(file);
    reader.close(empty);
    reader.close(deep);
    mem::free(buffer);
    reader.unmount();
}

EMBER_TEST(DiscReader, BounceCacheAndDirectReads)
{
    Tree tree;
    EMBER_REQUIRE(tree.iso.build() != nullptr);
    FakeDrive drive{ tree.iso.image(), tree.iso.sectors() };
    DiscReader reader;
    const char* failure = nullptr;
    EMBER_REQUIRE(reader.mount(drive.source(), &failure));
    EMBER_CHECK_EQ(reader.stats().reads, 0u); // the mount's reads are not counted

    u8* buffer = alloc_buffer(64 * 1024);
    const s32 file = reader.open("data/big.bin");
    EMBER_REQUIRE(file >= 0);

    // 300 sequential 100-byte reads (30000 bytes) fit one 32 KiB fill.
    const u32 before = drive.calls;
    for (u32 i = 0; i < 300; ++i)
    {
        EMBER_CHECK_EQ(reader.read(file, buffer, 100), 100ll);
        EMBER_CHECK(matches_file(buffer, tree.big, i * 100, 100));
    }
    EMBER_CHECK_EQ(drive.calls - before, 1u);
    EMBER_CHECK_EQ(reader.stats().sectors, kDiscCacheSectors);

    // Whole sectors at a sector offset into an aligned destination: one direct call, no bounce.
    EMBER_REQUIRE(reader.seek(file, 40 * 1024));
    const DiscStats direct_before = reader.stats();
    EMBER_CHECK_EQ(reader.read(file, buffer, 8192), 8192ll);
    EMBER_CHECK(matches_file(buffer, tree.big, 40 * 1024, 8192));
    EMBER_CHECK_EQ(reader.stats().reads - direct_before.reads, 1u);
    EMBER_CHECK_EQ(reader.stats().sectors - direct_before.sectors, 4u);

    // The same bytes into a misaligned destination take the bounce buffer (a fill of 16).
    EMBER_REQUIRE(reader.seek(file, 40 * 1024));
    const DiscStats bounce_before = reader.stats();
    EMBER_CHECK_EQ(reader.read(file, buffer + 1, 8192), 8192ll);
    EMBER_CHECK(matches_file(buffer + 1, tree.big, 40 * 1024, 8192));
    EMBER_CHECK_EQ(reader.stats().reads - bounce_before.reads, 1u);
    EMBER_CHECK_EQ(reader.stats().sectors - bounce_before.sectors, kDiscCacheSectors);

    // A fill stops at the file's last sector: README is 3 sectors.
    const s32 readme = reader.open("readme");
    const DiscStats tail_before = reader.stats();
    EMBER_CHECK_EQ(reader.read(readme, buffer + 3, 10), 10ll);
    EMBER_CHECK_EQ(reader.stats().sectors - tail_before.sectors, 3u);
    EMBER_CHECK(matches_file(buffer + 3, tree.readme, 0, 10));

    EMBER_CHECK_EQ(drive.misaligned, 0u);
    reader.close(file);
    reader.close(readme);
    mem::free(buffer);
    reader.unmount();
}

EMBER_TEST(DiscReader, FileSlotsAndDriveErrors)
{
    Tree tree;
    EMBER_REQUIRE(tree.iso.build() != nullptr);
    FakeDrive drive{ tree.iso.image(), tree.iso.sectors() };
    DiscReader reader;
    const char* failure = nullptr;
    EMBER_REQUIRE(reader.mount(drive.source(), &failure));

    s32 files[kDiscMaxOpenFiles];
    for (u32 i = 0; i < kDiscMaxOpenFiles; ++i)
    {
        files[i] = reader.open(tree.names[i]);
        EMBER_CHECK(files[i] < 0); // not at the root
        files[i] = -1;
    }

    char path[32];
    for (u32 i = 0; i < kDiscMaxOpenFiles; ++i)
    {
        std::memcpy(path, "many/", 5);
        std::memcpy(path + 5, tree.names[i], 8); // "F00.BIN"
        path[12] = '\0';
        files[i] = reader.open(path);
        EMBER_CHECK(files[i] >= 0);
    }
    EMBER_CHECK_EQ(reader.open("system.cnf"), -1); // all slots in use
    reader.close(files[7]);
    const s32 again = reader.open("system.cnf");
    EMBER_CHECK_EQ(again, files[7]);
    reader.close(again);
    reader.close(again); // twice: harmless
    EMBER_CHECK_EQ(reader.read(again, path, 1), -1ll);
    EMBER_CHECK_EQ(reader.read(-1, path, 1), -1ll);
    EMBER_CHECK_EQ(reader.size(99), 0ull);

    // A drive error fails the read and counts; the next read retries the drive.
    u8* buffer = alloc_buffer(4096);
    drive.fail = true;
    EMBER_CHECK_EQ(reader.read(files[0], buffer, 50), -1ll);
    EMBER_CHECK_EQ(reader.stats().failures, 1u);
    drive.fail = false;
    EMBER_CHECK_EQ(reader.read(files[0], buffer, 50), 50ll);
    EMBER_CHECK(matches_file(buffer, tree.many_first, 0, 50));

    for (u32 i = 0; i < kDiscMaxOpenFiles; ++i)
    {
        reader.close(files[i]);
    }
    mem::free(buffer);
    reader.unmount(); // closes nothing left: the slots are free
}

EMBER_TEST(DiscReader, RefusesDamagedImages)
{
    {
        Tree tree;
        EMBER_REQUIRE(tree.iso.build() != nullptr);
        tree.iso.image()[16 * kSector + 1] = 'X'; // "XD001"
        EMBER_CHECK(mount_failure(tree.iso) != nullptr);
    }
    {
        Tree tree;
        EMBER_REQUIRE(tree.iso.build() != nullptr);
        tree.iso.image()[16 * kSector] = 2; // a supplementary descriptor, then the terminator
        EMBER_CHECK(mount_failure(tree.iso) != nullptr);
    }
    {
        // The last record of MANY's first sector stretched past the sector's end.
        Tree tree;
        EMBER_REQUIRE(tree.iso.build() != nullptr);
        DiscEntry many;
        {
            FakeDrive drive{ tree.iso.image(), tree.iso.sectors() };
            DiscReader reader;
            const char* failure = nullptr;
            EMBER_REQUIRE(reader.mount(drive.source(), &failure));
            EMBER_REQUIRE(reader.find("many", many));
            reader.unmount();
        }
        u8* sector = tree.iso.image() + many.lba * kSector;
        u32 offset = 0;
        while (offset + sector[offset] < kSector && sector[offset + sector[offset]] != 0)
        {
            offset += sector[offset];
        }
        EMBER_REQUIRE(kSector - offset < 200);
        sector[offset] = static_cast<u8>(kSector - offset + 2);
        EMBER_CHECK(mount_failure(tree.iso) != nullptr);
    }
    {
        // A record shorter than the 34 bytes every record has.
        Tree tree;
        EMBER_REQUIRE(tree.iso.build() != nullptr);
        u8* root = tree.iso.image() + tree.iso.lba(0) * kSector;
        u8* first_child = root + root[0] + root[root[0]]; // past "." and ".."
        first_child[0] = 20;
        EMBER_CHECK(mount_failure(tree.iso) != nullptr);
    }
    {
        Tree tree;
        tree.iso.set_flags(tree.big, 0x80); // more extents follow: over 4 GiB
        EMBER_REQUIRE(tree.iso.build() != nullptr);
        EMBER_CHECK(mount_failure(tree.iso) != nullptr);
    }
    {
        // Nine folders deep is one too many; eight is fine.
        IsoBuilder eight;
        u32 parent = 0;
        for (u32 i = 0; i < kDiscMaxDepth; ++i)
        {
            parent = eight.directory(parent, "D");
        }
        eight.file(parent, "X.BIN;1", 10);
        EMBER_REQUIRE(eight.build() != nullptr);
        EMBER_CHECK(mount_failure(eight) == nullptr);

        IsoBuilder nine;
        parent = 0;
        for (u32 i = 0; i <= kDiscMaxDepth; ++i)
        {
            parent = nine.directory(parent, "D");
        }
        EMBER_REQUIRE(nine.build() != nullptr);
        EMBER_CHECK(mount_failure(nine) != nullptr);
    }
    {
        // A drive that fails at once.
        Tree tree;
        EMBER_REQUIRE(tree.iso.build() != nullptr);
        FakeDrive drive{ tree.iso.image(), tree.iso.sectors() };
        drive.fail = true;
        DiscReader reader;
        const char* failure = nullptr;
        EMBER_CHECK(!reader.mount(drive.source(), &failure));
        EMBER_CHECK(failure != nullptr);
        EMBER_CHECK(!reader.mounted());
    }
}
