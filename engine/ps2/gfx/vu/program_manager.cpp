// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: program_manager.cpp
// Brief: The VU1 program manager: the resident region, the swap region and the clipper library,
//        and the uploads a bind writes into the display list.
//
// Ported from doom3-bfg-ps2: src/ps2/renderer/vu.cpp (docs/reuse.md).
// ================================================================================================

#include "ember/engine/ps2/gfx/vu/program_manager.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/ps2/gfx/vu/layout.hpp"

namespace ember::gfx::vu
{

const char* program_name(Program program)
{
    // No default: -Wswitch names a Program added without a name here.
    switch (program)
    {
    case Program::Passthrough: return "Passthrough";
    case Program::CanvasTriangles: return "CanvasTriangles";
    case Program::StaticLit: return "StaticLit";
    case Program::Displace: return "Displace";
    case Program::Count: break;
    }
    return "?";
}

bool ProgramManager::measure(const ProgramCode& code, Entry& out)
{
    out = {};
    out.name = code.name;
    out.code = code.code;
    out.instructions = static_cast<u32>(code.code.size()) * 2; // MPG moves whole qwords
    out.residency = code.residency;
    out.calls_clipper = code.calls_clipper;

    const bool aligned = (reinterpret_cast<usize>(code.code.data()) & 15u) == 0;
    if (!aligned || out.instructions == 0 || out.instructions > kMicroMemoryInstructions) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "VU1 program %s is unusable: %u instructions at %p",
                   code.name != nullptr ? code.name : "?", out.instructions,
                   static_cast<const void*>(code.code.data()));
        return false;
    }
    return true;
}

bool ProgramManager::init(std::span<const ProgramCode> programs, const ProgramCode& clipper, u32 clipper_address)
{
    EMBER_VERIFY_MSG(!m_initialized, "VU program manager initialized twice");
    EMBER_VERIFY_MSG(programs.size() == kProgramCount, "VU program table of %zu entries, not %u", programs.size(),
                     kProgramCount);

    if (!measure(clipper, m_clipper))
    {
        return false;
    }
    m_clipper.address = clipper_address;

    u32 resident_end = 0;
    u32 largest_swappable = 0;
    for (u32 i = 0; i < kProgramCount; ++i)
    {
        Entry& entry = m_entries[i];
        if (!measure(programs[i], entry))
        {
            return false;
        }

        if (entry.residency == Residency::Resident)
        {
            entry.address = resident_end;
            resident_end += entry.instructions;
        }
        else
        {
            largest_swappable = entry.instructions > largest_swappable ? entry.instructions : largest_swappable;
        }
    }

    // The clipper's address is fixed: its callers reach it with JALR there.
    if (resident_end + largest_swappable > clipper_address ||
        clipper_address + m_clipper.instructions > kMicroMemoryInstructions) [[unlikely]]
    {
        log::error(log::Channel::Renderer,
                   "VU1 programs do not fit micro memory: resident %u + largest swappable %u, clipper %u at %u",
                   resident_end, largest_swappable, m_clipper.instructions, clipper_address);
        return false;
    }

    m_swap_base = resident_end;
    m_swap_next = resident_end;
    m_stats = {};
    m_initialized = true;

    log::info(log::Channel::Renderer, "VU1 programs: %u, resident %u instructions, swap region %u, clipper %u at %u",
              kProgramCount, resident_end, clipper_address - resident_end, m_clipper.instructions, clipper_address);
    return true;
}

void ProgramManager::shutdown()
{
    m_entries = {};
    m_clipper = {};
    m_swap_base = 0;
    m_swap_next = 0;
    m_initialized = false;
}

const ProgramManager::Entry& ProgramManager::entry(Program program) const
{
    EMBER_ASSERT_MSG(static_cast<u32>(program) < kProgramCount, "VU1 program %u", static_cast<u32>(program));
    return m_entries[static_cast<u32>(program)];
}

void ProgramManager::upload(dma::DisplayList& list, const Entry& entry)
{
    list.mpg_upload(entry.address, entry.code);
    m_stats.upload_qwords += static_cast<u32>(entry.code.size());
}

u32 ProgramManager::bind(dma::DisplayList& list, Program program)
{
    EMBER_ASSERT_MSG(m_initialized, "VU1 program bound before the manager's init");
    EMBER_ASSERT_MSG(static_cast<u32>(program) < kProgramCount, "VU1 program %u", static_cast<u32>(program));
    Entry& entry = m_entries[static_cast<u32>(program)];

    if (entry.calls_clipper && !m_clipper.loaded)
    {
        upload(list, m_clipper);
        m_clipper.loaded = true;
        ++m_stats.library_uploads;
    }

    if (entry.loaded)
    {
        return entry.address;
    }

    if (entry.residency == Residency::Swappable)
    {
        // Bump allocation; a program that does not fit behind the loaded ones evicts them all.
        // With one or two programs per phase of a frame this is the policy it needs.
        if (m_swap_next + entry.instructions > m_clipper.address)
        {
            for (Entry& other : m_entries)
            {
                other.loaded = other.loaded && other.residency == Residency::Resident;
            }
            m_swap_next = m_swap_base;
            ++m_stats.evictions;
        }

        entry.address = m_swap_next;
        m_swap_next += entry.instructions;
    }

    upload(list, entry);
    entry.loaded = true;
    ++m_stats.uploads;
    return entry.address;
}

const char* ProgramManager::program_name_for_address(u32 address) const
{
    const auto holds = [address](const Entry& entry)
    {
        return entry.loaded && address >= entry.address && address < entry.address + entry.instructions;
    };

    for (u32 i = 0; i < kProgramCount; ++i)
    {
        if (holds(m_entries[i]))
        {
            return program_name(static_cast<Program>(i));
        }
    }
    return holds(m_clipper) ? "Clipper" : nullptr;
}

void ProgramManager::invalidate()
{
    for (Entry& entry : m_entries)
    {
        entry.loaded = false;
    }
    m_clipper.loaded = false;
    m_swap_next = m_swap_base;
}

} // namespace ember::gfx::vu
