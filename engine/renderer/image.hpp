// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: image.hpp
// Brief: A captured frame (renderer::Renderer::request_capture), its PNG writer and reader, and
//        the whole-picture comparison reference tests use.
//
// Captures are RGB8, rows top-down, in Tag::Debug memory: a test or tool's picture of what the
// renderer drew (PS2: read back from VRAM; PC: copied out of the render target). write_png
// deflates them (compression::Deflater) into a plain 8-bit RGB PNG through fs::WriteFile, so a
// capture under user/ can be opened by anything, an agent's image reader included. decode_png
// reads that format back (a reference image, D-65), and compare_images measures how far two
// pictures are apart.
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

// Decodes an 8-bit RGB PNG without interlacing (what encode_png writes, with any of the five row
// filters and any number of IDAT chunks) into `out`. Every chunk's CRC and the zlib stream's
// Adler-32 are checked. False, logged with the reason, for anything else.
bool decode_png(std::span<const u8> png, Image& out);

// Reads and decodes a PNG file (a mount-relative path). False on any failure, logged.
bool read_png(const char* path, Image& out);

// How far two pictures are apart, channel by channel.
struct ImageDiff
{
    bool same_size = false;
    u8 max_error = 0; // the largest difference of any channel of any pixel
    u32 over = 0;     // pixels with a channel more than the tolerance apart
    u32 first_x = 0;  // the first such pixel, in reading order
    u32 first_y = 0;
};

// Compares `got` with `want`: a pixel is over when any channel differs by more than `tolerance`.
// Pictures of different sizes compare as not the same size, nothing else counted.
ImageDiff compare_images(const Image& got, const Image& want, u8 tolerance);

// A picture of the differences: `want` at a third of its brightness, with every pixel over the
// tolerance in red. False when the sizes differ or memory ran out.
bool make_diff_image(const Image& got, const Image& want, u8 tolerance, Image& out);

// Where captures go: one folder, so a run's pictures stay apart from its logs and saves.
constexpr const char* kCaptureDirectory = "user/captures";

// Writes the image to kCaptureDirectory/<name>.png, making the folder first if it is missing.
// False on any failure, logged.
bool write_capture(const Image& image, const char* name);

} // namespace ember::renderer
