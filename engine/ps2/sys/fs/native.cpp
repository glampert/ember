// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: native.cpp
// Brief: fs's PS2 file calls (engine/sys/fs/native.hpp): fileXio directly on every device and
//        every boot profile, with no newlib or libcglue in the path. The data root search is
//        data_root.cpp.
//
// What the devices do differently (iop.md, ps2-platform.md):
//   - fileXioClose/Dclose return the descriptor's slot on mass:/pfs: (bdmfs_fatfs closedir: 2):
//     only a negative result fails. host: returns 0, so a PCSX2 HostFs run cannot tell.
//   - FAT keeps a file's last sector and its directory size until close (bdmfs_fatfs sync is EIO):
//     flush closes and reopens. PFS mounted without PFS_MT_ROBUST keeps metadata until
//     fileXioSync, so flush syncs pfs0:.
//   - Append opens write-only and seeks to the end, as both earlier ports did: neither trusted
//     O_APPEND through every device.
//   - host: is an old-ioman device behind iomanX's compatibility layer, which has no 64-bit seek
//     (fileXioLseek64 returns -9 there): host: files seek with the 32-bit call. Its remove returns
//     -19 (ENODEV) whether or not a file was removed (PCSX2 HostFs), so success is "it existed
//     and is gone". Both measured in PCSX2 through fileXio.
//   - The disc (cdrom0:) is not fileXio's: its files go to the DiscReader (cdvd.hpp), read-only.
//   - Memory cards (mc0:, mc1:) are not fileXio's either: libmc (memory_card.hpp), which tells a
//     missing card from a missing file.
// ================================================================================================

#include "ember/engine/sys/fs/native.hpp"

#include "ember/engine/ps2/sys/fs/cdvd.hpp"
#include "ember/engine/ps2/sys/fs/host.hpp"
#include "ember/engine/ps2/sys/fs/memory_card.hpp"
#include "ember/engine/ps2/sys/iop/module_manager.hpp"

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#include <fileio.h>

namespace ember::sys::fs
{

bool detail::NativeFile::valid() const
{
    return fd >= 0;
}

namespace detail
{
namespace
{

// iomanX's open flags (io_common.h, which C++ must not include).
constexpr int kOpenRead = 0x0001;
constexpr int kOpenWrite = 0x0002;
constexpr int kOpenCreate = 0x0200;
constexpr int kOpenTruncate = 0x0400;

// Mode for a file open creates: octal 0644, the Unix permission rw-r--r--. PFS stores it;
// FAT (USB) and host: ignore it.
constexpr int kCreateMode = 0644;

constexpr int kSeekSet = 0;
constexpr int kSeekEnd = 2;

constexpr const char* kHddMount = "pfs0:";
constexpr s64 kMaxHostOffset = 0x7FFFFFFF;

// The position after the seek, or a negative error.
s64 seek_to(s32 fd, Device device, s64 offset, int whence)
{
    if (device == Device::Host)
    {
        return offset <= kMaxHostOffset ? fileXioLseek(fd, static_cast<int>(offset), whence) : -1;
    }

    return fileXioLseek64(fd, offset, whence);
}

bool is_host_path(const char* device_path)
{
    const char* host = "host:";
    while (*host != '\0' && *device_path == *host)
    {
        ++host;
        ++device_path;
    }
    return *host == '\0';
}

} // namespace

EMBER_COLD_FN bool native_init()
{
    // HostFs boots start nothing; Usb and Hdd boots started fileXio and bound it already, and
    // fileXioInit returns at once when bound.
    if (!iop::module_manager().require(iop::ModuleId::Filexio))
    {
        return false;
    }

    return fileXioInit() >= 0;
}

EMBER_COLD_FN void native_shutdown()
{
    cdvd_unmount();
}

bool native_open(const ResolvedPath& path, OpenMode mode, NativeFile& out)
{
    if (path.device == Device::Disc)
    {
        // Read-only; fd is the DiscReader's file slot.
        const char* relative = disc_relative_path(path.path.c_str());
        const s32 slot = mode == OpenMode::Read && relative != nullptr ? disc_reader().open(relative) : -1;
        if (slot < 0)
        {
            return false;
        }

        out.fd = slot;
        out.device = Device::Disc;
        return true;
    }

    if (path.device == Device::MemoryCard)
    {
        MemoryCardPort port = MemoryCardPort::Port0;
        const char* mc_path = card_path(path.path.c_str(), port);
        const s32 fd = mc_path != nullptr ? card_open(port, mc_path, mode) : -1;
        if (fd < 0)
        {
            return false;
        }

        out.fd = fd;
        out.device = Device::MemoryCard;
        return true;
    }

    int flags = kOpenRead;
    if (mode == OpenMode::Truncate)
    {
        flags = kOpenWrite | kOpenCreate | kOpenTruncate;
    }
    else if (mode == OpenMode::Append)
    {
        flags = kOpenWrite | kOpenCreate;
    }

    const int fd = fileXioOpen(path.path.c_str(), flags, kCreateMode);
    if (fd < 0)
    {
        return false;
    }

    if (mode == OpenMode::Append && seek_to(fd, path.device, 0, kSeekEnd) < 0)
    {
        fileXioClose(fd);
        return false;
    }

    out.fd = fd;
    out.device = path.device;
    return true;
}

bool native_close(NativeFile& file)
{
    if (file.device == Device::Disc)
    {
        disc_reader().close(file.fd);
        file.fd = -1;
        return true;
    }

    if (file.device == Device::MemoryCard)
    {
        const bool closed = card_close(file.fd);
        file.fd = -1;
        return closed;
    }

    const int result = fileXioClose(file.fd);
    file.fd = -1;
    return result >= 0;
}

s64 native_read(NativeFile& file, void* dst, u32 bytes)
{
    if (file.device == Device::Disc)
    {
        return disc_reader().read(file.fd, dst, bytes);
    }
    if (file.device == Device::MemoryCard)
    {
        return card_read(file.fd, dst, bytes);
    }

    return fileXioRead(file.fd, dst, static_cast<int>(bytes));
}

s64 native_write(NativeFile& file, const void* src, u32 bytes)
{
    if (file.device == Device::Disc)
    {
        return -1; // never opened for writing
    }
    if (file.device == Device::MemoryCard)
    {
        return card_write(file.fd, src, bytes);
    }

    return fileXioWrite(file.fd, src, static_cast<int>(bytes));
}

bool native_seek(NativeFile& file, u64 offset)
{
    if (file.device == Device::Disc)
    {
        return disc_reader().seek(file.fd, offset);
    }
    if (file.device == Device::MemoryCard)
    {
        return card_seek(file.fd, static_cast<s64>(offset), false) == static_cast<s64>(offset);
    }

    return seek_to(file.fd, file.device, static_cast<s64>(offset), kSeekSet) == static_cast<s64>(offset);
}

bool native_size(NativeFile& file, u64& out)
{
    if (file.device == Device::Disc)
    {
        out = disc_reader().size(file.fd);
        return disc_reader().seek(file.fd, out);
    }
    if (file.device == Device::MemoryCard)
    {
        const s64 end = card_seek(file.fd, 0, true);
        out = end >= 0 ? static_cast<u64>(end) : 0;
        return end >= 0;
    }

    const s64 end = seek_to(file.fd, file.device, 0, kSeekEnd);
    if (end < 0)
    {
        return false;
    }

    out = static_cast<u64>(end);
    return true;
}

bool native_flush(NativeFile& file, const ResolvedPath& path)
{
    switch (file.device)
    {
    case Device::Hdd: return fileXioSync(kHddMount, 0) >= 0;

    case Device::Usb:
    {
        // Only close puts the data on the drive; reopen where it ended.
        if (fileXioClose(file.fd) < 0)
        {
            file.fd = -1;
            return false;
        }

        file.fd = fileXioOpen(path.path.c_str(), kOpenWrite, kCreateMode);
        return file.fd >= 0 && seek_to(file.fd, file.device, 0, kSeekEnd) >= 0;
    }

    case Device::MemoryCard:
    {
        // MCMAN commits a file through its cache on close: reopen where it ended.
        MemoryCardPort port = MemoryCardPort::Port0;
        const char* mc_path = card_path(path.path.c_str(), port);
        if (!card_close(file.fd) || mc_path == nullptr)
        {
            file.fd = -1;
            return false;
        }

        file.fd = card_open(port, mc_path, OpenMode::Append);
        return file.fd >= 0;
    }

    case Device::Host:
    case Device::Disc:
    case Device::Count: break;
    }

    return true;
}

bool native_file_exists(const char* device_path)
{
    if (const char* relative = disc_relative_path(device_path))
    {
        DiscEntry entry;
        return disc_reader().find(relative, entry) && !entry.is_directory;
    }

    MemoryCardPort port = MemoryCardPort::Port0;
    if (const char* mc_path = card_path(device_path, port))
    {
        return card_file_exists(port, mc_path);
    }

    const int fd = fileXioOpen(device_path, kOpenRead, 0);
    if (fd < 0)
    {
        return false;
    }

    fileXioClose(fd);
    return true;
}

bool native_directory_exists(const char* device_path)
{
    if (const char* relative = disc_relative_path(device_path))
    {
        DiscEntry entry;
        return disc_reader().find(relative, entry) && entry.is_directory;
    }

    MemoryCardPort port = MemoryCardPort::Port0;
    if (const char* mc_path = card_path(device_path, port))
    {
        return card_directory_exists(port, mc_path);
    }

    const int fd = fileXioDopen(device_path);
    if (fd < 0)
    {
        return false;
    }

    fileXioDclose(fd);
    return true;
}

bool native_make_directory(const char* device_path)
{
    if (disc_relative_path(device_path) != nullptr)
    {
        return native_directory_exists(device_path); // read-only: only what is there
    }

    MemoryCardPort port = MemoryCardPort::Port0;
    if (const char* mc_path = card_path(device_path, port))
    {
        return card_make_directory(port, mc_path);
    }

    return fileXioMkdir(device_path, 0777) >= 0 || native_directory_exists(device_path);
}

bool native_remove(const char* device_path)
{
    if (disc_relative_path(device_path) != nullptr)
    {
        return false;
    }

    MemoryCardPort port = MemoryCardPort::Port0;
    if (const char* mc_path = card_path(device_path, port))
    {
        return card_file_exists(port, mc_path) && card_remove(port, mc_path);
    }

    if (is_host_path(device_path))
    {
        if (!native_file_exists(device_path))
        {
            return false;
        }
        fileXioRemove(device_path);
        return !native_file_exists(device_path);
    }

    return fileXioRemove(device_path) >= 0;
}

bool native_remove_directory(const char* device_path)
{
    if (disc_relative_path(device_path) != nullptr)
    {
        return false;
    }

    MemoryCardPort port = MemoryCardPort::Port0;
    if (const char* mc_path = card_path(device_path, port))
    {
        return card_directory_exists(port, mc_path) && card_remove(port, mc_path);
    }

    return fileXioRmdir(device_path) >= 0;
}

// Before any module starts (sys::boot), so through ROM FILEIO: fileXio is not running yet.
EMBER_COLD_FN bool host_answers()
{
    const int fd = fioDopen("host:");
    if (fd < 0)
    {
        return false;
    }

    fioDclose(fd);
    return true;
}

} // namespace detail
} // namespace ember::sys::fs
