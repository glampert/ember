// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: vk_tests.cpp
// Brief: The PC Vulkan layer (engine/pc/gfx/vk/): its pure helpers (the present pass's fit, pixel
//        and palette conversions, the frame bump allocator, image states, result names), then a
//        headless device's uploads read back. GPU tests log a skip and pass when no Vulkan device
//        is found (CI without a GPU).
// ================================================================================================

#include "ember/engine/log.hpp"
#include "ember/engine/pc/gfx/vk/buffer.hpp"
#include "ember/engine/pc/gfx/vk/bump_allocator.hpp"
#include "ember/engine/pc/gfx/vk/check.hpp"
#include "ember/engine/pc/gfx/vk/device.hpp"
#include "ember/engine/pc/gfx/vk/fit.hpp"
#include "ember/engine/pc/gfx/vk/frame.hpp"
#include "ember/engine/pc/gfx/vk/image.hpp"
#include "ember/engine/pc/gfx/vk/pixels.hpp"
#include "ember/engine/pc/gfx/vk/upload.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;
namespace vk = ember::gfx::vk;

namespace
{

constexpr u32 kSize = 64;
constexpr usize kBytes = kSize * kSize * 4;

static u8 s_pattern[kBytes];

void fill_pattern(u8 seed)
{
    for (usize i = 0; i < kBytes; ++i)
    {
        s_pattern[i] = static_cast<u8>((i * 7 + seed) ^ (i >> 8));
    }
}

VkResult returns(VkResult result)
{
    return result;
}

bool equal_fit(const vk::FitRect& rect, u32 x, u32 y, u32 width, u32 height)
{
    return rect.x == x && rect.y == y && rect.width == width && rect.height == height;
}

} // namespace

// ---- Pure helpers -----------------------------------------------------------------------------

EMBER_TEST(VkFit, ExactAndLetterboxed)
{
    EMBER_CHECK(equal_fit(vk::fit_nearest(640, 448, 640, 448), 0, 0, 640, 448));
    EMBER_CHECK(equal_fit(vk::fit_nearest(640, 448, 1280, 896), 0, 0, 1280, 896));

    // A wider window: full height, bars left and right.
    EMBER_CHECK(equal_fit(vk::fit_nearest(640, 448, 1920, 1080), 189, 0, 1542, 1080));

    // A taller window: full width, bars above and below.
    EMBER_CHECK(equal_fit(vk::fit_nearest(640, 480, 800, 800), 0, 100, 800, 600));
    EMBER_CHECK(equal_fit(vk::fit_nearest(640, 448, 641, 1000), 0, 276, 641, 448));
}

EMBER_TEST(VkFit, SmallAndEmpty)
{
    // Smaller than the frame: scaled down, still centred.
    EMBER_CHECK(equal_fit(vk::fit_nearest(640, 448, 320, 320), 0, 48, 320, 224));

    // Never below one pixel per side.
    EMBER_CHECK(equal_fit(vk::fit_nearest(4000, 10, 100, 100), 0, 49, 100, 1));

    EMBER_CHECK(equal_fit(vk::fit_nearest(640, 448, 0, 0), 0, 0, 0, 0));
    EMBER_CHECK(equal_fit(vk::fit_nearest(0, 448, 640, 448), 0, 0, 0, 0));
}

EMBER_TEST(VkPixels, RgbaToRgbDropsAlphaOnly)
{
    const u8 rgba[] = { 1, 2, 3, 4, 10, 20, 30, 40, 200, 201, 202, 203 };
    u8 rgb[9] = {};
    vk::rgba8_to_rgb8(rgba, rgb);

    const u8 expected[] = { 1, 2, 3, 10, 20, 30, 200, 201, 202 };
    EMBER_CHECK(std::memcmp(rgb, expected, sizeof(expected)) == 0);
}

EMBER_TEST(VkPixels, Csm1MatchesTheGsAndIsItsOwnInverse)
{
    for (u32 i = 0; i < 256; ++i)
    {
        EMBER_CHECK_EQ(vk::csm1_index(i), gfx::gs::csm1_index(i));
        EMBER_CHECK_EQ(vk::csm1_index(vk::csm1_index(i)), i);
    }

    EMBER_CHECK_EQ(vk::csm1_index(0x08), 0x10u);
    EMBER_CHECK_EQ(vk::csm1_index(0x10), 0x08u);
    EMBER_CHECK_EQ(vk::csm1_index(0xE7), 0xE7u);
}

EMBER_TEST(VkPixels, GsPaletteToLinearRgba)
{
    // Entry i of the GS CLUT (CSM1 order) holds colour i, with GS alpha i & 0x80.
    static u32 clut[256];
    for (u32 i = 0; i < 256; ++i)
    {
        clut[i] = i | (i << 8) | ((255 - i) << 16) | ((i & 1) != 0 ? 0x80000000u : 0x40000000u);
    }

    static u32 rgba[256];
    vk::gs_palette_to_rgba8(clut, rgba);

    for (u32 i = 0; i < 256; ++i)
    {
        const u32 source = vk::csm1_index(i);
        EMBER_CHECK_EQ(rgba[i] & 0x00FFFFFFu, clut[source] & 0x00FFFFFFu);
        EMBER_CHECK_EQ(rgba[i] >> 24, (source & 1) != 0 ? 0xFFu : 0x80u);
    }

    EMBER_CHECK_EQ(vk::gs_alpha_to_unorm(0x80), 0xFFu);
    EMBER_CHECK_EQ(vk::gs_alpha_to_unorm(0xFF), 0xFFu);
    EMBER_CHECK_EQ(vk::gs_alpha_to_unorm(0), 0u);
}

EMBER_TEST(VkBumpAllocator, AlignsFillsAndResets)
{
    vk::BumpAllocator bump;
    bump.reset(256);

    usize offset = 99;
    EMBER_CHECK(bump.allocate(10, 1, &offset));
    EMBER_CHECK_EQ(offset, usize{ 0 });

    EMBER_CHECK(bump.allocate(16, 16, &offset));
    EMBER_CHECK_EQ(offset, usize{ 16 });

    EMBER_CHECK(bump.allocate(1, 64, &offset));
    EMBER_CHECK_EQ(offset, usize{ 64 });
    EMBER_CHECK_EQ(bump.used(), usize{ 65 });

    // Exactly the rest fits; one more byte does not, and a failure changes nothing.
    EMBER_CHECK(!bump.allocate(256 - 80 + 1, 16, &offset));
    EMBER_CHECK_EQ(bump.used(), usize{ 65 });
    EMBER_CHECK(bump.allocate(256 - 80, 16, &offset));
    EMBER_CHECK_EQ(offset, usize{ 80 });
    EMBER_CHECK(!bump.allocate(1, 1, &offset));

    bump.reset();
    EMBER_CHECK(bump.allocate(256, 4, &offset));
    EMBER_CHECK_EQ(offset, usize{ 0 });
}

EMBER_TEST(VkImageState, EveryStateHasALayoutAndAStage)
{
    for (u32 i = 0; i < static_cast<u32>(vk::ImageState::Count); ++i)
    {
        const vk::ImageState state = static_cast<vk::ImageState>(i);
        const vk::ImageStateInfo info = vk::image_state_info(state);

        EMBER_CHECK(info.stages != 0);
        EMBER_CHECK(state == vk::ImageState::Undefined || info.layout != VK_IMAGE_LAYOUT_UNDEFINED);
    }

    EMBER_CHECK(vk::image_state_info(vk::ImageState::Present).layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    EMBER_CHECK(vk::image_state_info(vk::ImageState::ShaderRead).access == VK_ACCESS_SHADER_READ_BIT);
}

EMBER_TEST(VkCheck, NamesResults)
{
    EMBER_CHECK(std::strcmp(vk::result_name(VK_SUCCESS), "VK_SUCCESS") == 0);
    EMBER_CHECK(std::strcmp(vk::result_name(VK_ERROR_OUT_OF_DATE_KHR), "VK_ERROR_OUT_OF_DATE_KHR") == 0);
    EMBER_CHECK(std::strcmp(vk::result_name(static_cast<VkResult>(-12345)), "VK_RESULT_UNKNOWN") == 0);
    EMBER_CHECK(vk::check(VK_SUCCESS, "nothing"));
}

EMBER_TEST(VkCheck, MacroChecksTheCall)
{
    // Logs "returns failed: VK_ERROR_DEVICE_LOST": the call's name, not its arguments.
    EMBER_CHECK(EMBER_VK_CHECK(returns(VK_SUCCESS)));
    EMBER_CHECK(!EMBER_VK_CHECK(returns(VK_ERROR_DEVICE_LOST)));
}

// ---- A headless device ------------------------------------------------------------------------

namespace
{

// The two round trips: immediate, then staged in a frame.
void check_round_trips(test::Context& ember_ctx, vk::Device& device, vk::Frames& frames, vk::UploadQueue& uploads,
                       vk::Image& image, vk::Buffer& readback)
{
    fill_pattern(1);
    EMBER_CHECK(uploads.upload_image(image, s_pattern));

    VkCommandBuffer command_buffer = device.begin_immediate();
    vk::record_image_to_buffer(command_buffer, image, readback);
    EMBER_CHECK(device.end_immediate());
    readback.invalidate(device, 0, kBytes);
    EMBER_CHECK(std::memcmp(readback.bytes().data(), s_pattern, kBytes) == 0);

    // In a frame: staged in the frame's upload buffer, copied before the frame's other work.
    fill_pattern(77);
    vk::FrameContext& frame = frames.begin(device);
    uploads.begin_frame(frame);
    EMBER_CHECK(uploads.upload_image(image, s_pattern));
    uploads.end_frame();
    vk::record_image_to_buffer(frame.command_buffer(), image, readback);
    EMBER_CHECK(frames.submit(device, VK_NULL_HANDLE, VK_NULL_HANDLE));
    frames.wait_last_submit(device);
    readback.invalidate(device, 0, kBytes);
    EMBER_CHECK(std::memcmp(readback.bytes().data(), s_pattern, kBytes) == 0);
}

} // namespace

// Uploads an RGBA image, outside a frame (immediately) and inside one, and reads each back.
EMBER_TEST(VkDevice, UploadsReadBack)
{
    vk::Device device;
    vk::DeviceConfig config;
    config.validation = true;
    if (!device.init(config))
    {
        log::info(log::Channel::Renderer, "VkDevice.UploadsReadBack: skip: no Vulkan device");
        return;
    }
    const u32 messages = vk::validation_message_count();

    vk::Frames frames;
    vk::UploadQueue uploads;
    vk::Image image;
    vk::Buffer readback;

    vk::ImageDesc desc;
    desc.width = kSize;
    desc.height = kSize;
    desc.format = VK_FORMAT_R8G8B8A8_UNORM;
    desc.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    // No early return from here: every object is released at the end (their destructors assert it).
    const bool ready = frames.init(device) && image.create(device, desc) &&
                       readback.create(device, kBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUsage::Readback);
    EMBER_CHECK(ready);
    uploads.init(device);

    if (ready)
    {
        check_round_trips(ember_ctx, device, frames, uploads, image, readback);
    }

    device.wait_idle();
    readback.destroy(device);
    image.destroy(device);
    frames.shutdown(device);
    device.shutdown();

    EMBER_CHECK_EQ(vk::validation_message_count(), messages);
}
