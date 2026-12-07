// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: iop_tests.cpp
// Brief: PS2 only: the IOP module manager on the runner's HostFs boot (no reset): ROM modules
//        load once, embedded modules start with their dependencies, a driver chain without its
//        hardware fails cleanly, and releasing the boot data ends embedded starts. Empty on PC.
//
// The tests share one IOP and one manager, so they run in this file's order (one translation
// unit): the release comes last. What PCSX2 emulates decides whether the HDD drivers start (DEV9
// and an HDD image are PCSX2 settings), so that test checks consistency, not the outcome.
// ================================================================================================

#include "ember/engine/test/test.hpp"

#if EMBER_PLATFORM_PS2

    #include "ember/engine/hash.hpp"
    #include "ember/engine/log.hpp"
    #include "ember/engine/mem/mem.hpp"
    #include "ember/engine/ps2/sys/iop/irx.hpp"
    #include "ember/engine/ps2/sys/iop/module_manager.hpp"
    #include "ember/engine/sys/boot.hpp"

    #define NEWLIB_PORT_AWARE
    #include <fileXio_rpc.h>

    #include <cstring>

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

using namespace ember;
using sys::iop::ModuleId;
using sys::iop::ModuleState;

namespace
{

sys::iop::ModuleManager& manager()
{
    return sys::iop::module_manager();
}

// Started by us (a positive id and a resident result), or found running.
bool started_or_resident(ModuleId id)
{
    const sys::iop::ModuleStatus& status = manager().status(id);
    return status.state == ModuleState::Up && (status.was_resident || (status.id > 0 && status.result != 1));
}

} // namespace

EMBER_TEST(Iop, BootedOnHost)
{
    EMBER_CHECK(sys::boot_profile() == sys::BootProfile::HostFs);
    EMBER_CHECK(!manager().boot_data_released());
    EMBER_CHECK(manager().resident_count() > 5); // the boot ROM's modules at least
    EMBER_CHECK(!manager().is_resident("no such module"));
}

EMBER_TEST(Iop, EveryStorageModuleEmbedded)
{
    const sys::iop::IrxImage images[] = {
        EMBER_IRX_IMAGE(iomanX), EMBER_IRX_IMAGE(fileXio),    EMBER_IRX_IMAGE(bdm),     EMBER_IRX_IMAGE(bdmfs_fatfs),
        EMBER_IRX_IMAGE(usbd),   EMBER_IRX_IMAGE(usbmass_bd), EMBER_IRX_IMAGE(ps2dev9), EMBER_IRX_IMAGE(ps2atad),
        EMBER_IRX_IMAGE(ps2hdd), EMBER_IRX_IMAGE(ps2fs),      EMBER_IRX_IMAGE(libsd)
    };

    for (const sys::iop::IrxImage& image : images)
    {
        EMBER_REQUIRE(image.data != nullptr);
        EMBER_CHECK(image.size > 1024);
        EMBER_CHECK((reinterpret_cast<usize>(image.data) & 63) == 0);
        EMBER_CHECK(image.data[0] == 0x7F && image.data[1] == 'E' && image.data[2] == 'L' && image.data[3] == 'F');
    }
}

EMBER_TEST(Iop, RomModulesLoadOnce)
{
    EMBER_REQUIRE(manager().require(ModuleId::Padman));
    EMBER_CHECK(started_or_resident(ModuleId::Sio2man));
    EMBER_CHECK(started_or_resident(ModuleId::Padman));
    EMBER_CHECK(manager().is_resident("sio2man"));
    EMBER_CHECK(manager().is_resident("padman"));

    // Asking again, or for the shared dependency, loads nothing.
    const u32 resident = manager().resident_count();
    EMBER_CHECK(manager().require(ModuleId::Padman));
    EMBER_CHECK(manager().require(ModuleId::Sio2man));
    EMBER_CHECK_EQ(manager().resident_count(), resident);

    // The memory card modules share the ROM's SIO2MAN.
    EMBER_REQUIRE(manager().require(ModuleId::Mcserv));
    EMBER_CHECK(started_or_resident(ModuleId::Mcman));
    EMBER_CHECK(started_or_resident(ModuleId::Mcserv));
    EMBER_CHECK(manager().is_resident("mcman"));
}

EMBER_TEST(Iop, EmbeddedFileXio)
{
    EMBER_REQUIRE(manager().require(ModuleId::Filexio));
    EMBER_CHECK(started_or_resident(ModuleId::Iomanx));
    EMBER_CHECK(started_or_resident(ModuleId::Filexio));
    EMBER_CHECK(manager().is_resident("IOX/File_Manager_Rpc"));

    // Its RPC server answers: fs::init bound it already (the runner's), and binding again is a no-op.
    // Never fileXioExit here: fs reads every file through it.
    EMBER_CHECK(fileXioInit() >= 0);

    const u32 resident = manager().resident_count();
    EMBER_CHECK(manager().require(ModuleId::Filexio));
    EMBER_CHECK_EQ(manager().resident_count(), resident);
}

// A second manager on the same IOP, as after a boot that did not reset (PCSX2, ps2link): what the
// first one started is found running, by IRX_ID name or (iomanX) by export library, and nothing
// loads twice.
EMBER_TEST(Iop, ResidentModulesReused)
{
    sys::iop::ModuleManager fresh;
    EMBER_REQUIRE(fresh.boot(sys::BootProfile::HostFs));

    const u32 resident = fresh.resident_count();
    EMBER_CHECK(fresh.require(ModuleId::Padman));
    EMBER_CHECK(fresh.require(ModuleId::Filexio));

    for (const ModuleId id : { ModuleId::Sio2man, ModuleId::Padman, ModuleId::Iomanx, ModuleId::Filexio })
    {
        EMBER_CHECK(fresh.status(id).state == ModuleState::Up);
        EMBER_CHECK(fresh.status(id).was_resident);
    }
    EMBER_CHECK_EQ(fresh.resident_count(), resident);
}

EMBER_TEST(Iop, EmbeddedUsbDrivers)
{
    EMBER_REQUIRE(manager().require(ModuleId::UsbmassBd));

    for (const ModuleId id : { ModuleId::Bdm, ModuleId::Usbd, ModuleId::UsbmassBd })
    {
        EMBER_CHECK(started_or_resident(id));
    }

    // bdmfs_fatfs is no dependency of usbmass_bd's; the USB boot profile starts it too.
    EMBER_REQUIRE(manager().require(ModuleId::BdmFatfs));
    EMBER_CHECK(manager().is_resident("bdmff"));
    EMBER_CHECK(manager().is_resident("usbmass_bd"));
}

EMBER_TEST(Iop, HddChainIsConsistent)
{
    const bool up = manager().require(ModuleId::Pfs);
    log::info(log::Channel::Test, "HDD drivers in this PCSX2: %s (dev9 %d/%d, atad %d/%d)", up ? "up" : "failed",
              manager().status(ModuleId::Dev9).id, manager().status(ModuleId::Dev9).result,
              manager().status(ModuleId::Atad).id, manager().status(ModuleId::Atad).result);

    EMBER_CHECK_EQ(manager().is_loaded(ModuleId::Pfs), up);
    EMBER_CHECK_EQ(manager().require(ModuleId::Pfs), up); // the first outcome, cached

    // Down the chain, every module before the first failure is up and every one after it failed
    // without a load.
    const ModuleId chain[] = { ModuleId::Dev9, ModuleId::Atad, ModuleId::Hdd, ModuleId::Pfs };
    bool failed = false;
    for (const ModuleId id : chain)
    {
        const sys::iop::ModuleStatus& status = manager().status(id);
        EMBER_CHECK(status.state != ModuleState::NotTried);
        if (status.state == ModuleState::Up)
        {
            EMBER_CHECK(started_or_resident(id)); // never a module that unloaded itself (result 1)
        }
        if (failed)
        {
            EMBER_CHECK(status.state == ModuleState::Failed);
            EMBER_CHECK_EQ(status.id, 0);
        }
        failed = failed || status.state == ModuleState::Failed;
    }
    EMBER_CHECK_EQ(failed, !up);
}

// Last in this file: the boot data goes back to the heap. Until then the heap never touches it
// (it holds it as the arena's first block, engine/ps2/mem/heap.cpp).
EMBER_TEST(Iop, ReleaseBootData)
{
    EMBER_REQUIRE(!manager().boot_data_released());
    EMBER_CHECK(manager().status(ModuleId::Libsd).state == ModuleState::NotTried);

    const sys::iop::IrxImage first = EMBER_IRX_IMAGE(iomanX);
    const sys::iop::IrxImage last = EMBER_IRX_IMAGE(libsd);
    const usize span = static_cast<usize>(last.data + last.size - first.data);

    // Hash it all, churn the heap, hash again.
    const u32 hash = fnv1a32_bytes(first.data, span);
    void* blocks[32];

    for (u32 i = 0; i < 32; ++i)
    {
        blocks[i] = mem::alloc(i % 2 == 0 ? 64 : 9000, mem::Tag::Tests);
        std::memset(blocks[i], 0xEE, i % 2 == 0 ? 64 : 9000);
    }

    for (void* block : blocks)
    {
        mem::free(block);
    }

    EMBER_CHECK_EQ(fnv1a32_bytes(first.data, span), hash);

    const usize released = sys::release_boot_data();
    EMBER_CHECK(released >= span);
    EMBER_CHECK(manager().boot_data_released());
    EMBER_CHECK_EQ(sys::release_boot_data(), 0u);

    // Libsd was embedded but never started: too late now. Modules already up stay up.
    EMBER_CHECK(!manager().require(ModuleId::Libsd));
    EMBER_CHECK(manager().status(ModuleId::Libsd).state == ModuleState::Failed);
    EMBER_CHECK(manager().require(ModuleId::Filexio));
}

#endif // EMBER_PLATFORM_PS2
