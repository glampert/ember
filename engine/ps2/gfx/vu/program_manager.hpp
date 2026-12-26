// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: program_manager.hpp
// Brief: The VU1 program manager (rendering.md §1.4): micro memory as a resident region from 0, a
//        swap region above it, and the clipper library at its fixed address at the top. A bind
//        writes the uploads a program needs into the display list being built (REF + MPG pieces,
//        D-59), so nothing is prebuilt or rewritten, and residency tracked while building a chain
//        is what micro memory holds when VIF1 runs it: chains run in order. Host-safe: the code
//        spans are handed in, so the tests run on both platforms with fake programs.
//
//   vu::ProgramManager programs;
//   programs.init(table, clipper, vusl::Clipper::kMicroAddress);    // engine/ps2/gfx/vu/programs.hpp
//   const u32 entry = programs.bind(list, vu::Program::StaticLit); // uploads it if absent
//   ... list.unpack(..., vif::UnpackAddress::AddTops); list.mscal(entry);
//
// Ported from doom3-bfg-ps2: src/ps2/renderer/vu.{h,cpp} (docs/reuse.md); its prebuilt CALLed
// chains, rewritten after an idle wait when a program moved, became REFs written per bind.
// ================================================================================================
#pragma once

#include "ember/engine/ps2/gfx/dma/display_list.hpp"
#include "ember/engine/types.hpp"

#include <array>
#include <span>

namespace ember::gfx::vu
{

// The engine's programs, in the table's order (programs.cpp).
enum class Program : u8
{
    Passthrough,     // passthrough.vusl: a GIF packet kicked as it is
    CanvasTriangles, // canvas_triangles.vusl: renderer::Canvas's triangles
    StaticLit,       // static_lit.vusl: a static mesh's batch, lit per vertex, clipped, up to 3 passes
    Displace,        // displace.vusl: a displaced surface's patch, displaced, lit, strips or clipped, up to 3 passes
    Count
};

constexpr u32 kProgramCount = static_cast<u32>(Program::Count);

// The program's name, as the logs and dumps give it ("CanvasTriangles").
const char* program_name(Program program);

enum class Residency : u8
{
    Resident,  // placed from micro address 0 at init, uploaded on first use, never evicted
    Swappable, // bump-allocated in the swap region, evicted wholesale when the next does not fit
};

// An assembled program: its code (whole qwords, 16-byte aligned, written back from the D-cache
// before the first bind), where it lives, and whether it calls the clipper library.
struct ProgramCode
{
    const char* name = nullptr;
    std::span<const Qword> code;
    Residency residency = Residency::Resident;
    bool calls_clipper = false;
};

struct ProgramStats
{
    u32 uploads = 0;         // programs uploaded by a bind
    u32 library_uploads = 0; // the clipper's uploads
    u32 evictions = 0;       // swap region resets that dropped the programs in it
    u32 upload_qwords = 0;   // code qwords REF'd by those uploads
};

class ProgramManager final
{
public:
    ProgramManager() = default;
    ProgramManager(const ProgramManager&) = delete;
    ProgramManager& operator=(const ProgramManager&) = delete;

    // `programs` in Program order. Places the resident ones from 0 and checks that every
    // swappable one fits between them and the clipper, and the clipper below the end of micro
    // memory. False (logged) when they do not; nothing is resident until a bind.
    bool init(std::span<const ProgramCode> programs, const ProgramCode& clipper, u32 clipper_address);
    void shutdown();
    bool initialized() const { return m_initialized; }

    // Makes `program` current in micro memory for the chain `list` is building: writes the
    // clipper's upload first when the program calls it and it is absent, then the program's when
    // it is absent. Returns the program's entry, for MSCAL.
    u32 bind(dma::DisplayList& list, Program program);

    // Micro memory is unknown again (a VU reset, a mode restart, code uploaded behind the
    // manager's back): every program uploads on its next bind.
    void invalidate();

    bool loaded(Program program) const { return entry(program).loaded; }
    bool clipper_loaded() const { return m_clipper.loaded; }
    u32 address(Program program) const { return entry(program).address; }

    // What micro memory holds at `address` (an MSCAL entry, or any instruction inside), as far as
    // the manager knows: a loaded program's name, "Clipper", or nullptr. For the stall dumps.
    const char* program_name_for_address(u32 address) const;

    u32 resident_instructions() const { return m_swap_base; }
    u32 swap_instructions() const { return m_clipper.address - m_swap_base; }
    const ProgramStats& stats() const { return m_stats; }

private:
    struct Entry
    {
        const char* name = nullptr;
        std::span<const Qword> code;
        u32 instructions = 0;
        u32 address = 0;
        Residency residency = Residency::Resident;
        bool calls_clipper = false;
        bool loaded = false;
    };

    const Entry& entry(Program program) const;
    void upload(dma::DisplayList& list, const Entry& entry);
    static bool measure(const ProgramCode& code, Entry& out);

    std::array<Entry, kProgramCount> m_entries{};
    Entry m_clipper;
    u32 m_swap_base = 0; // the swap region's first instruction: the resident programs' end
    u32 m_swap_next = 0; // the next free instruction in it; it ends at the clipper
    ProgramStats m_stats;
    bool m_initialized = false;
};

} // namespace ember::gfx::vu
