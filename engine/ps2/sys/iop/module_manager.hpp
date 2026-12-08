// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: module_manager.hpp
// Brief: The IOP module manager: resets and patches the IOP for a boot profile, starts drivers
//        once each, probes what is resident, and returns the embedded modules' memory to the heap
//        (system.md §2, D-46). PS2 only.
//
// sys::boot() (engine/sys/boot.hpp) calls boot() with the profile. Subsystems ask for a driver
// with require() and set up only their EE library; nothing else loads IOP modules (ember-lint's
// iop-api rule). Finding the game's data on a drive (USB unit polling, HDD partition search,
// mounting pfs0:) is fs's job (system.md §3): the manager only starts the drivers.
// ================================================================================================
#pragma once

#include "ember/engine/sys/boot.hpp"
#include "ember/engine/types.hpp"

#if !EMBER_PLATFORM_PS2
    #error "module_manager.hpp is PS2-only"
#endif // !EMBER_PLATFORM_PS2

namespace ember::sys::iop
{

enum class ModuleId : u8
{
    // The storage set, embedded in every executable (EMBER_BOOT_IRX_MODULES).
    Iomanx,
    Filexio,
    Bdm,
    BdmFatfs,
    Usbd,
    UsbmassBd,
    Dev9,
    Atad,
    Hdd,
    Pfs,

    // From the boot ROM.
    Sio2man,
    Padman,
    Mcman,
    Mcserv,

    // Embedded when a game asks for it (IRX_MODULES).
    Libsd,
    Ps2kbd, // the USB keyboard (sys::input::Keyboard); needs Usbd

    Count,
};

enum class ModuleState : u8
{
    NotTried,
    Up,     // started, or found resident
    Failed, // did not start, or a dependency did not
};

struct ModuleStatus
{
    ModuleState state = ModuleState::NotTried;
    bool was_resident = false; // found running, not started by us
    s32 id = 0;                // the IOP module id (SifExecModuleBuffer/SifLoadStartModule)
    s32 result = 0;            // the module's own start result (0 resident, 1 no-resident, 2 removable)
    u32 start_us = 0;          // how long the start took
};

const char* module_label(ModuleId id); // "ps2hdd", "rom0:SIO2MAN"

class ModuleManager final
{
public:
    constexpr ModuleManager() = default;

    ModuleManager(const ModuleManager&) = delete;
    ModuleManager& operator=(const ModuleManager&) = delete;

    // HostFs: no reset; the loader patches only, nothing started. Usb: reset, patches, iomanX,
    // fileXio, the USB drivers. Hdd: as Usb with the HDD drivers instead of the USB ones, falling
    // back to the USB drivers when they fail; a subsystem that wants USB on an HDD boot requires
    // BdmFatfs and UsbmassBd itself. Disc: reset and patches. Fatal when a module the profile cannot go on
    // without fails after a reset (there is nothing to fall back on). Once per run.
    bool boot(BootProfile profile);

    // Starts the module and its dependencies, each once: later calls return the first outcome. A
    // module already resident (an IOP that was not reset) counts as started.
    bool require(ModuleId id);

    bool is_loaded(ModuleId id) const;
    const ModuleStatus& status(ModuleId id) const;

    // Whether a module whose IRX_ID name is `irx_name` runs on the IOP (smod walk, exact match).
    bool is_resident(const char* irx_name) const;

    // The number of modules on the IOP's list (smod walk).
    u32 resident_count() const;

    // Hands .bootdata to the heap (mem::release_boot_data) and returns its bytes. Embedded
    // modules not started by then can no longer start. game::run calls it after game.init().
    usize release_boot_data();
    bool boot_data_released() const { return m_boot_data_released; }

    // Logs the boot: profile, reset time, each module's id, result and time, and the largest free
    // IOP block.
    void log_report() const;

private:
    bool start(ModuleId id);
    bool start_embedded(ModuleId id, ModuleStatus& entry);
    bool start_rom(ModuleId id, ModuleStatus& entry);
    bool found_resident(ModuleId id) const;
    void reset_iop();
    bool patch_loader();
    void set_filexio_buffer();

    ModuleStatus m_modules[static_cast<u32>(ModuleId::Count)] = {};

    BootProfile m_profile = BootProfile::HostFs;
    bool m_booted = false;
    bool m_reset = false;
    bool m_loader_patched = false;   // sbv_patch_enable_lmb patched LOADFILE (0, not 1)
    bool m_verify_next_load = false; // it answered 1: check the next buffer start is resident
    bool m_filexio_ready = false;
    bool m_boot_data_released = false;
    u32 m_reset_us = 0;
    u32 m_filexio_buffer_bytes = 0;
    bool m_hdd_fell_back = false;
};

ModuleManager& module_manager();

} // namespace ember::sys::iop
