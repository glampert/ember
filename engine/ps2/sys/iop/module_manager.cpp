// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: module_manager.cpp
// Brief: The IOP module manager (module_manager.hpp): the module table, the reset and loader
//        patches, starting modules, the resident probe and the boot report.
//
// Derived from doom3-bfg-ps2: src/ps2/system/iop_boot.cpp (ResetIop, PatchModuleLoader,
// StartEmbedded, StartFromPath, SetFileXioBuffer), with quake2-ps2's check of the first load after
// an unpatched LOADFILE and its free IOP memory probe.
//
// - SifExecModuleBuffer returns a positive id even for a module whose start returned
//   NO_RESIDENT_END (1) and was unloaded again, and some drivers return a negative init error:
//   success is id >= 0, result >= 0 and result != 1. ROM modules return no init error.
// - sbv_patch_enable_lmb() answers 1 without patching for a LOADFILE it does not know (or one
//   already patched). Unpatched, SifExecModuleBuffer hands back the request buffer, which reads as
//   a started module, so the next buffer start is checked against the IOP's module list.
// - Nothing may log between SifIopReset and the second SifInitRpc: stdout goes through the IOP's
//   FILEIO, which the reset takes down.
// - fileXio frees its read buffer before allocating the new one and keeps a null one when that
//   fails, so a failed raise puts the stock size back.
// ================================================================================================

#include "ember/engine/ps2/sys/iop/module_manager.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/ps2/sys/iop/irx.hpp"
#include "ember/engine/ps2/sys/sync.hpp"
#include "ember/engine/time/time.hpp"

#include <iopcontrol.h>
#include <iopheap.h>
#include <kernel.h>
#include <loadfile.h>
#include <sbv_patches.h>
#include <sifrpc.h>
#include <slib.h>
#include <smod.h>

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>

#include <cstring>
#include <span>

// At global scope: extern "C" inside an anonymous namespace would give the symbols internal
// linkage. Weak: a module the executable does not embed has an empty image.
EMBER_DECLARE_IRX(iomanX);
EMBER_DECLARE_IRX(fileXio);
EMBER_DECLARE_IRX(bdm);
EMBER_DECLARE_IRX(bdmfs_fatfs);
EMBER_DECLARE_IRX(usbd);
EMBER_DECLARE_IRX(usbmass_bd);
EMBER_DECLARE_IRX(ps2dev9);
EMBER_DECLARE_IRX(ps2atad);
EMBER_DECLARE_IRX(ps2hdd);
EMBER_DECLARE_IRX(ps2fs);
EMBER_DECLARE_IRX(libsd);
EMBER_DECLARE_IRX(ps2kbd);

namespace ember::sys::iop
{
namespace
{

// ------------------------------------------------------------------------------------------------
// The module table

enum class Source : u8
{
    Rom,
    Embedded,
};

struct ModuleDesc
{
    const char* label; // the IRX file name, or the rom0: path
    Source source;
    IrxImage (*image)();          // Embedded
    std::span<const char> args;   // NUL-separated, the last NUL included
    const char* resident_name;    // the IRX_ID name the IOP lists it as, or nullptr
    const char* resident_library; // the export library it registers, or nullptr
    u32 depends;                  // bit(ModuleId) of the modules it needs started first
};

constexpr u32 bit(ModuleId id)
{
    return 1u << static_cast<u32>(id);
}

// APA holds an open handle per PFS mount plus one while listing partitions; PFS defaults to two
// open files. Its cache needs at least 2 * open files + 8 buffers.
constexpr char kHddArgs[] = "-o\0"
                            "4\0"
                            "-n\0"
                            "20";
constexpr char kPfsArgs[] = "-m\0"
                            "1\0"
                            "-o\0"
                            "16\0"
                            "-n\0"
                            "40";

constexpr std::span<const char> kNoArgs{};

// Names from the IRX_IDs in the ps2sdk sources and the boot ROM's modules. iomanX has no IRX_ID:
// it is known by its export library.
constexpr ModuleDesc kModules[] = {
    { "iomanX", Source::Embedded, [] { return EMBER_IRX_IMAGE(iomanX); }, kNoArgs, nullptr, "iomanx", 0 },
    { "fileXio", Source::Embedded, [] { return EMBER_IRX_IMAGE(fileXio); }, kNoArgs, "IOX/File_Manager_Rpc", nullptr,
      bit(ModuleId::Iomanx) },
    { "bdm", Source::Embedded, [] { return EMBER_IRX_IMAGE(bdm); }, kNoArgs, "bdm", nullptr, bit(ModuleId::Iomanx) },
    { "bdmfs_fatfs", Source::Embedded, [] { return EMBER_IRX_IMAGE(bdmfs_fatfs); }, kNoArgs, "bdmff", nullptr,
      bit(ModuleId::Bdm) },
    { "usbd", Source::Embedded, [] { return EMBER_IRX_IMAGE(usbd); }, kNoArgs, "USB_driver", "usbd", 0 },
    { "usbmass_bd", Source::Embedded, [] { return EMBER_IRX_IMAGE(usbmass_bd); }, kNoArgs, "usbmass_bd", nullptr,
      bit(ModuleId::Bdm) | bit(ModuleId::Usbd) },
    { "ps2dev9", Source::Embedded, [] { return EMBER_IRX_IMAGE(ps2dev9); }, kNoArgs, "dev9", nullptr, 0 },
    { "ps2atad", Source::Embedded, [] { return EMBER_IRX_IMAGE(ps2atad); }, kNoArgs, "atad", nullptr,
      bit(ModuleId::Dev9) },
    { "ps2hdd", Source::Embedded, [] { return EMBER_IRX_IMAGE(ps2hdd); }, std::span{ kHddArgs }, "hdd_driver", nullptr,
      bit(ModuleId::Iomanx) | bit(ModuleId::Atad) },
    { "ps2fs", Source::Embedded, [] { return EMBER_IRX_IMAGE(ps2fs); }, std::span{ kPfsArgs }, "pfs_driver", nullptr,
      bit(ModuleId::Hdd) },
    { "rom0:SIO2MAN", Source::Rom, nullptr, kNoArgs, "sio2man", nullptr, 0 },
    { "rom0:PADMAN", Source::Rom, nullptr, kNoArgs, "padman", nullptr, bit(ModuleId::Sio2man) },
    { "rom0:MCMAN", Source::Rom, nullptr, kNoArgs, "mcman", nullptr, bit(ModuleId::Sio2man) },
    { "rom0:MCSERV", Source::Rom, nullptr, kNoArgs, "mcserv", nullptr, bit(ModuleId::Mcman) },
    { "libsd", Source::Embedded, [] { return EMBER_IRX_IMAGE(libsd); }, kNoArgs, "freesd", nullptr, 0 },
    { "ps2kbd", Source::Embedded, [] { return EMBER_IRX_IMAGE(ps2kbd); }, kNoArgs, "PS2 USB keyboard driver", nullptr,
      bit(ModuleId::Usbd) },
};
static_assert(array_length(kModules) == static_cast<u32>(ModuleId::Count));

constexpr ModuleId kUsbDrivers[] = { ModuleId::Bdm, ModuleId::BdmFatfs, ModuleId::Usbd, ModuleId::UsbmassBd };
constexpr ModuleId kHddDrivers[] = { ModuleId::Dev9, ModuleId::Atad, ModuleId::Hdd, ModuleId::Pfs };

constexpr int kFileXioBufferBytes = 64 * 1024;
constexpr int kStockFileXioBufferBytes = 16 * 1024;

const ModuleDesc& desc(ModuleId id)
{
    return kModules[static_cast<u32>(id)];
}

u32 elapsed_us(u64 start_ticks)
{
    return static_cast<u32>((time::now() - start_ticks) * 1'000'000u / time::kTicksPerSecond);
}

// ------------------------------------------------------------------------------------------------
// The IOP's module list

constexpr u32 kModuleNameBytes = 64;

// A SIF DMA target: aligned to, and as large as, a cache line, so no neighbour's dirty line can be
// written back over the transfer.
alignas(64) static char s_name_buffer[kModuleNameBytes];

// Copies a module's IRX_ID name out of IOP memory; "" for a module without one.
EMBER_COLD_FN void read_module_name(const smod_mod_info_t& info, char (&name)[kModuleNameBytes])
{
    name[0] = '\0';
    if (info.name == nullptr)
    {
        return;
    }

    sys::write_back(std::span{ s_name_buffer });
    SifRpcReceiveData_t receive{};
    if (SifRpcGetOtherData(&receive, info.name, s_name_buffer, kModuleNameBytes, 0) >= 0)
    {
        std::memcpy(name, s_name_buffer, kModuleNameBytes);
        name[kModuleNameBytes - 1] = '\0';
    }
}

EMBER_COLD_FN bool library_registered(const char* library)
{
    // slib caches where the IOP keeps its library list: read it afresh, the IOP may have been reset.
    return slib_exp_lib_list() != nullptr && slib_get_exp_lib(library, nullptr) > 0;
}

#if EMBER_ENABLE_LOG
// The largest block the IOP heap can still give, to 4 KiB: no RPC reports free IOP memory.
EMBER_COLD_FN u32 largest_free_iop_block()
{
    if (SifInitIopHeap() < 0)
    {
        return 0;
    }

    constexpr int kIopRamBytes = 2 * 1024 * 1024;
    constexpr int kPrecisionBytes = 4 * 1024;

    int fits = 0;
    int fails = kIopRamBytes;
    while (fails - fits > kPrecisionBytes)
    {
        const int size = ((fits + fails) / 2) & ~255;
        void* block = SifAllocIopHeap(size);
        if (block != nullptr)
        {
            SifFreeIopHeap(block);
            fits = size;
        }
        else
        {
            fails = size;
        }
    }

    return static_cast<u32>(fits);
}

const char* state_name(ModuleState state)
{
    switch (state)
    {
    case ModuleState::NotTried: return "not tried";
    case ModuleState::Up: return "up";
    case ModuleState::Failed: return "failed";
    }
    return "?";
}
#endif // EMBER_ENABLE_LOG

constinit static ModuleManager s_module_manager;

} // namespace

const char* module_label(ModuleId id)
{
    return desc(id).label;
}

ModuleManager& module_manager()
{
    return s_module_manager;
}

// ------------------------------------------------------------------------------------------------
// Boot

EMBER_COLD_FN bool ModuleManager::boot(BootProfile profile)
{
    EMBER_VERIFY_MSG(!m_booted, "IOP boot: booted twice");
    m_profile = profile;

    if (profile == BootProfile::HostFs)
    {
        // PCSX2's HostFs or ps2link: a reset would drop host: (and kill ps2link's network). Patch
        // the loader so embedded modules can start later, and ROM FILEIO's remove().
        SifInitRpc(0);
        if (!patch_loader())
        {
            log::warning(log::Channel::Iop, "IOP boot: the module loader patches failed; embedded modules won't start");
        }

        if (sbv_patch_fileio() != 0)
        {
            log::warning(log::Channel::Iop, "IOP boot: ROM FILEIO not patched (remove() also runs mkdir())");
        }

        m_booted = true;
        log_report();
        return true;
    }

    // A console boot: a fresh IOP with the boot ROM's modules only, whatever the launcher left.
    reset_iop();
    if (!patch_loader()) [[unlikely]]
    {
        fatal_error("IOP boot: the module loader patches failed after the reset");
    }
    m_booted = true;

    if (profile == BootProfile::Disc)
    {
        // The ROM's CDVDMAN serves the disc; fs reads it with sceCdRead.
        log_report();
        return true;
    }

    if (!start(ModuleId::Filexio)) [[unlikely]]
    {
        fatal_error("IOP boot: %s didn't start", is_loaded(ModuleId::Iomanx) ? "fileXio" : "iomanX");
    }

    const int filexio = fileXioInit();
    if (filexio < 0) [[unlikely]]
    {
        fatal_error("IOP boot: fileXioInit failed (%d)", filexio);
    }
    m_filexio_ready = true;

    // An HDD boot starts only the HDD drivers; the USB ones stay embedded for a subsystem to
    // require() until the boot data goes. Missing hardware or a failed driver falls through to
    // USB (iop.md).
    bool need_usb = true;
    if (profile == BootProfile::Hdd)
    {
        bool hdd_up = true;
        for (const ModuleId id : kHddDrivers)
        {
            hdd_up = hdd_up && start(id);
        }

        need_usb = !hdd_up;
        if (!hdd_up)
        {
            m_hdd_fell_back = true;
            log::warning(log::Channel::Iop, "IOP boot: the HDD drivers didn't start; booting from USB");
        }
    }

    if (need_usb)
    {
        for (const ModuleId id : kUsbDrivers)
        {
            if (!start(id)) [[unlikely]]
            {
                fatal_error("IOP boot: %s didn't start", module_label(id));
            }
        }
    }

    set_filexio_buffer();
    log_report();
    return true;
}

EMBER_COLD_FN void ModuleManager::reset_iop()
{
    const u64 start_ticks = time::now();

    // Not one log line from here to the second SifInitRpc: stdout goes through the IOP.
    SifInitRpc(0);

    while (!SifIopReset("", 0))
    {
    }

    while (!SifIopSync())
    {
    }

    SifInitRpc(0);

    m_reset = true;
    m_reset_us = elapsed_us(start_ticks);
}

// The boot ROM's LOADFILE 1.x cannot load a module out of EE memory and on some models refuses a
// path off rom0:; the sbv patches lift both. sbv answers 1 without patching for a LOADFILE that
// already loads from EE memory, or one it doesn't recognise: check the next load instead.
EMBER_COLD_FN bool ModuleManager::patch_loader()
{
    const int lmb = sbv_patch_enable_lmb();
    m_loader_patched = lmb == 0;
    m_verify_next_load = lmb == 1;
    return lmb >= 0 && sbv_patch_disable_prefix_check() == 0;
}

// The larger read buffer, once the drives' own modules have taken their IOP memory.
EMBER_COLD_FN void ModuleManager::set_filexio_buffer()
{
    if (fileXioSetRWBufferSize(kFileXioBufferBytes) == 0)
    {
        m_filexio_buffer_bytes = kFileXioBufferBytes;
        return;
    }

    log::warning(log::Channel::Iop, "IOP boot: no IOP memory for a %d KiB fileXio buffer; keeping %d KiB",
                 kFileXioBufferBytes / 1024, kStockFileXioBufferBytes / 1024);

    if (fileXioSetRWBufferSize(kStockFileXioBufferBytes) != 0) [[unlikely]]
    {
        fatal_error("IOP boot: fileXio has no read buffer left");
    }
    m_filexio_buffer_bytes = kStockFileXioBufferBytes;
}

// ------------------------------------------------------------------------------------------------
// Starting modules

EMBER_COLD_FN bool ModuleManager::require(ModuleId id)
{
    EMBER_ASSERT_MSG(m_booted, "require(%s) before the IOP boot", module_label(id));
    return start(id);
}

bool ModuleManager::is_loaded(ModuleId id) const
{
    return status(id).state == ModuleState::Up;
}

const ModuleStatus& ModuleManager::status(ModuleId id) const
{
    EMBER_ASSERT(id < ModuleId::Count);
    return m_modules[static_cast<u32>(id)];
}

EMBER_COLD_FN bool ModuleManager::start(ModuleId id)
{
    ModuleStatus& entry = m_modules[static_cast<u32>(id)];
    if (entry.state != ModuleState::NotTried)
    {
        return entry.state == ModuleState::Up;
    }

    const ModuleDesc& module = desc(id);
    for (u32 dependency = 0; dependency < static_cast<u32>(ModuleId::Count); ++dependency)
    {
        if ((module.depends & (1u << dependency)) != 0 && !start(static_cast<ModuleId>(dependency)))
        {
            log::warning(log::Channel::Iop, "IOP: %s not started: it needs %s", module.label,
                         module_label(static_cast<ModuleId>(dependency)));
            entry.state = ModuleState::Failed;
            return false;
        }
    }

    // An IOP that was not reset (PCSX2, ps2link) may run it already: a second copy would find its
    // export library, RPC server or device name taken.
    if (found_resident(id))
    {
        entry.state = ModuleState::Up;
        entry.was_resident = true;
        log::info(log::Channel::Iop, "IOP: %s already resident", module.label);
        return true;
    }

    const bool started = module.source == Source::Rom ? start_rom(id, entry) : start_embedded(id, entry);
    entry.state = started ? ModuleState::Up : ModuleState::Failed;
    return started;
}

EMBER_COLD_FN bool ModuleManager::start_embedded(ModuleId id, ModuleStatus& entry)
{
    const ModuleDesc& module = desc(id);

    if (m_boot_data_released)
    {
        log::error(log::Channel::Iop, "IOP: %s not started: the boot data was released", module.label);
        return false;
    }

    const IrxImage image = module.image();
    if (image.data == nullptr)
    {
        log::error(log::Channel::Iop, "IOP: %s not started: not embedded (add it to IRX_MODULES)", module.label);
        return false;
    }

    EMBER_ASSERT_MSG((reinterpret_cast<usize>(image.data) & 63) == 0, "IOP: %s's image is not 64-byte aligned",
                     module.label);

    const u64 start_ticks = time::now();
    int result = 0;
    const int module_id = SifExecModuleBuffer(const_cast<u8*>(image.data), image.size,
                                              static_cast<u32>(module.args.size()), module.args.data(), &result);
    entry.id = module_id;
    entry.result = result;
    entry.start_us = elapsed_us(start_ticks);

    if (module_id < 0 || result < 0 || result == 1)
    {
        log::warning(log::Channel::Iop, "IOP: %s didn't start (id %d, result %d)", module.label, module_id, result);
        return false;
    }

    if (m_verify_next_load)
    {
        if (!found_resident(id))
        {
            log::error(log::Channel::Iop,
                       "IOP: %s reported started but isn't resident: LOADFILE can't load from EE memory", module.label);
            return false;
        }
        m_verify_next_load = false;
    }

    log::info(log::Channel::Iop, "IOP: started %s (%u bytes, id %d, result %d) in %u us", module.label, image.size,
              module_id, result, entry.start_us);
    return true;
}

EMBER_COLD_FN bool ModuleManager::start_rom(ModuleId id, ModuleStatus& entry)
{
    const ModuleDesc& module = desc(id);

    // LOADFILE blocks until the module's start returns: this line names the module a hang is in.
    log::info(log::Channel::Iop, "IOP: starting %s", module.label);

    const u64 start_ticks = time::now();
    int result = 0;
    const int module_id = SifLoadStartModule(module.label, 0, nullptr, &result);
    entry.id = module_id;
    entry.result = result;
    entry.start_us = elapsed_us(start_ticks);

    // ROM modules return no init error, only NO_RESIDENT_END.
    if (module_id < 0 || result == 1)
    {
        log::warning(log::Channel::Iop, "IOP: %s didn't start (id %d, result %d)", module.label, module_id, result);
        return false;
    }

    log::info(log::Channel::Iop, "IOP: started %s (id %d) in %u us", module.label, module_id, entry.start_us);
    return true;
}

// ------------------------------------------------------------------------------------------------
// What runs on the IOP

EMBER_COLD_FN bool ModuleManager::found_resident(ModuleId id) const
{
    const ModuleDesc& module = desc(id);
    return (module.resident_name != nullptr && is_resident(module.resident_name)) ||
           (module.resident_library != nullptr && library_registered(module.resident_library));
}

EMBER_COLD_FN bool ModuleManager::is_resident(const char* irx_name) const
{
    smod_mod_info_t info{};
    if (smod_get_next_mod(nullptr, &info) == 0)
    {
        return false;
    }

    char name[kModuleNameBytes];
    do
    {
        read_module_name(info, name);
        if (std::strcmp(name, irx_name) == 0)
        {
            return true;
        }
    } while (smod_get_next_mod(&info, &info) != 0);

    return false;
}

EMBER_COLD_FN u32 ModuleManager::resident_count() const
{
    smod_mod_info_t info{};
    if (smod_get_next_mod(nullptr, &info) == 0)
    {
        return 0;
    }

    u32 count = 1;
    while (smod_get_next_mod(&info, &info) != 0)
    {
        ++count;
    }
    return count;
}

// ------------------------------------------------------------------------------------------------
// Boot data and the report

EMBER_COLD_FN usize ModuleManager::release_boot_data()
{
    m_boot_data_released = true;
    return mem::release_boot_data();
}

EMBER_COLD_FN void ModuleManager::log_report() const
{
#if EMBER_ENABLE_LOG
    log::info(log::Channel::Iop, "IOP boot: profile %s, %s, module loader %s", boot_profile_name(m_profile),
              m_reset ? "reset" : "not reset (host:)",
              m_loader_patched     ? "patched to load from EE memory"
              : m_verify_next_load ? "left as it was (sbv answered 1)"
                                   : "not patched");

    if (m_reset)
    {
        log::info(log::Channel::Iop, "  reset in %u us", m_reset_us);
    }

    for (u32 i = 0; i < static_cast<u32>(ModuleId::Count); ++i)
    {
        const ModuleStatus& module = m_modules[i];
        if (module.state == ModuleState::NotTried)
        {
            continue;
        }

        log::info(log::Channel::Iop, "  %-13s %-6s id %3d result %d %6u us%s", kModules[i].label,
                  state_name(module.state), module.id, module.result, module.start_us,
                  module.was_resident ? " (resident)" : "");
    }

    if (m_hdd_fell_back)
    {
        log::info(log::Channel::Iop, "  the HDD drivers failed: USB only");
    }

    if (m_filexio_buffer_bytes != 0)
    {
        log::info(log::Channel::Iop, "  fileXio read buffer %u KiB", m_filexio_buffer_bytes / 1024);
    }

    // Read first: log arguments must be free of side effects.
    const u32 resident = resident_count();
    const u32 free_kib = largest_free_iop_block() / 1024;
    log::info(log::Channel::Iop, "  %u modules resident, largest free IOP block %u KiB", resident, free_kib);
#endif // EMBER_ENABLE_LOG
}

} // namespace ember::sys::iop
