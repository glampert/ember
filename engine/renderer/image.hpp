// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: image.hpp
// Brief: A captured frame (renderer::Renderer::request_capture) and its PNG writer.
//
// Captures are RGB8, rows top-down, in Tag::Debug memory: a test or tool's picture of what the
// renderer drew (PS2: read back from VRAM; PC: copied out of the swapchain image). write_png
// deflates them (compression::Deflater) into a plain 8-bit RGB PNG through fs::WriteFile, so a
// capture under user/ can be opened by anything, an agent's image reader included.
// ================================================================================================
#pragma once

#include "ember/engine/mem/mem.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::renderer
{

struct Image
{
    u32 width = 0;
    u32 height = 0;
    mem::UniquePtr<u8[]> rgb; // width * height * 3 bytes

    bool valid() const { return rgb != nullptr && width > 0 && height > 0; }
    usize bytes() const { return static_cast<usize>(width) * height * 3; }
    std::span<u8> pixels() { return { rgb.get(), bytes() }; }
    std::span<const u8> pixels() const { return { rgb.get(), bytes() }; }

    // Allocates the pixels (uninitialized); frees what the image held.
    void allocate(u32 new_width, u32 new_height);
    void reset();
};

// The PNG encoding of an image: the signature, IHDR, one IDAT (a zlib stream) and IEND. Returns
// the bytes written to `out`, or 0 when it is too small (png_bound) or deflate's state could not
// be allocated.
usize encode_png(const Image& image, std::span<u8> out);

// The most encode_png can write for an image of this size.
usize png_bound(u32 width, u32 height);

// Writes the image as a PNG file (a mount-relative path, "user/captures/capture-120.png"). False
// on any failure, logged.
bool write_png(const Image& image, const char* path);

// Where captures go: one folder, so a run's pictures stay apart from its logs and saves.
constexpr const char* kCaptureDirectory = "user/captures";

// Writes the image to kCaptureDirectory/<name>.png, making the folder first if it is missing.
// False on any failure, logged.
bool write_capture(const Image& image, const char* name);

} // namespace ember::renderer
