// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: renderer.cpp
// Brief: The common renderer: records the frame (clear colour, canvas triangles) and hands it to
//        the platform backend at end_frame().
// ================================================================================================

#include "ember/engine/renderer/renderer.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/sys/window.hpp"
#include "ember/engine/time/time.hpp"

namespace ember::renderer
{

// ---- Canvas -----------------------------------------------------------------------------------

void Canvas::overflow(const char* what)
{
    if (!m_overflowed) [[unlikely]]
    {
        log::warning(log::Channel::Renderer, "Canvas full (%s): dropping drawing this frame", what);
    }
    m_overflowed = true;
}

bool Canvas::add_command(CanvasCommandType type, u32 first, u32 count)
{
    if (!m_commands.empty() && m_commands.back().type == type)
    {
        m_commands.back().count += count;
        return true;
    }
    if (m_commands.full()) [[unlikely]]
    {
        overflow("commands");
        return false;
    }
    m_commands.push_back({ type, first, count });
    return true;
}

void Canvas::triangles(std::span<const CanvasVertex> vertices)
{
    EMBER_ASSERT_MSG(vertices.size() % 3 == 0, "invalid triangle list of %zu vertices", vertices.size());

    const u32 free_vertices = m_vertices.capacity() - m_vertices.size();
    u32 count = static_cast<u32>(vertices.size());
    if (count > free_vertices) [[unlikely]]
    {
        overflow("vertices");
        count = free_vertices - (free_vertices % 3);
    }
    if (count == 0 || !add_command(CanvasCommandType::Triangles, m_vertices.size(), count))
    {
        return;
    }
    m_vertices.append(vertices.first(count));
}

void Canvas::sprite(const Sprite& sprite)
{
    if (m_sprites.full()) [[unlikely]]
    {
        overflow("sprites");
        return;
    }
    if (add_command(CanvasCommandType::Sprites, m_sprites.size(), 1))
    {
        m_sprites.push_back(sprite);
    }
}

void Canvas::rect(const Rect& dst, Color color)
{
    Sprite untextured;
    untextured.dst = dst;
    untextured.color = color;
    sprite(untextured);
}

void Canvas::reset()
{
    m_vertices.clear();
    m_sprites.clear();
    m_commands.clear();
    m_overflowed = false;
}

bool Renderer::init(const Config& config, sys::Window& window)
{
    EMBER_VERIFY_MSG(!m_initialized, "renderer initialized twice");
    EMBER_VERIFY_MSG(config.width > 0 && config.height > 0, "invalid renderer size %ux%u",
                     static_cast<u32>(config.width), static_cast<u32>(config.height));

    m_config = config;
    m_display = config.display;

    if (!m_textures.init(config.max_textures, mem::Tag::Renderer) ||
        !m_palettes.init(config.max_palettes, mem::Tag::Renderer))
    {
        return false;
    }

    if (!m_backend.init(config, window)) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Renderer backend failed to initialize");
        m_textures.shutdown();
        m_palettes.shutdown();
        return false;
    }

    m_window = &window;
    m_init_time = time::now();
    m_initialized = true;
    return true;
}

void Renderer::hold_splash(u32 min_ms)
{
    EMBER_ASSERT(m_initialized);

    // In 10 ms steps: no 64-bit division to turn the ticks left into microseconds.
    const u64 wanted = time::ms_to_ticks(min_ms);
    while (time::now() - m_init_time < wanted && !m_window->close_requested())
    {
        m_window->poll_events();
        sys::sleep_us(10'000);
    }
}

bool Renderer::set_display(const DisplayConfig& display)
{
    EMBER_ASSERT(m_initialized);

    if (!m_backend.set_display(display))
    {
        return false;
    }

    m_display = display;
    return true;
}

bool Renderer::capture_displayed(Image& out)
{
    EMBER_ASSERT(m_initialized && !m_in_frame);
    return m_backend.capture_displayed(out);
}

void Renderer::shutdown()
{
    if (!m_initialized)
    {
        return;
    }

    // What the game left behind goes with the backend.
    m_backend.shutdown();
    m_textures.shutdown();
    m_palettes.shutdown();
    m_initialized = false;
}

void Renderer::begin_frame()
{
    EMBER_ASSERT(m_initialized && !m_in_frame);

    m_backend.begin_frame();
    m_canvas.reset();
    m_clear_color = Color::opaque(0, 0, 0);
    m_in_frame = true;
}

void Renderer::end_frame()
{
    EMBER_ASSERT(m_initialized && m_in_frame);

    resolve_sprites();

    FrameData frame;
    frame.clear_color = m_clear_color;
    frame.vertices = m_canvas.vertices();
    frame.sprites = { m_draw_sprites.data(), m_draw_sprites.size() };
    frame.commands = m_canvas.commands();

    m_backend.submit(frame, m_capture);
    m_capture = nullptr;
    m_in_frame = false;
}

// ------------------------------------------------------------------------------------------------
// Textures and palettes

namespace
{

constexpr bool is_texture_size(u32 size)
{
    return size >= 8 && size <= 1024 && (size & (size - 1)) == 0;
}

// Why `desc` cannot be a texture; nullptr when it can.
const char* texture_problem(const TextureDesc& desc)
{
    if (!is_texture_size(desc.width) || !is_texture_size(desc.height))
    {
        return "its width and height must be powers of two from 8 to 1024";
    }
    if (desc.format == TextureFormat::Indexed8 && desc.width < 128)
    {
        return "an Indexed8 texture is at least 128 texels wide (PSMT8's TBW is even)";
    }
    const usize texel_bytes = desc.format == TextureFormat::Rgba32 ? 4 : 1;
    if (desc.pixels.size() != static_cast<usize>(desc.width) * desc.height * texel_bytes)
    {
        return "its pixels are not width * height texels";
    }
    if ((reinterpret_cast<usize>(desc.pixels.data()) & 15u) != 0)
    {
        return "its pixels are not 16-byte aligned";
    }
    return nullptr;
}

} // namespace

TextureId Renderer::create_texture(const TextureDesc& desc)
{
    EMBER_ASSERT(m_initialized && !m_in_frame);

    if (const char* problem = texture_problem(desc); problem != nullptr) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Texture %ux%u refused: %s", static_cast<u32>(desc.width),
                   static_cast<u32>(desc.height), problem);
        return {};
    }

    const TextureId texture = m_textures.try_create(TextureRecord{ desc });
    if (!texture.is_valid()) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Texture refused: all %u textures are taken", m_textures.capacity());
        return {};
    }

    if (!m_backend.create_texture(texture.index(), desc)) [[unlikely]]
    {
        m_textures.destroy(texture);
        return {};
    }

    return texture;
}

void Renderer::destroy_texture(TextureId texture)
{
    EMBER_ASSERT(m_initialized && !m_in_frame);
    if (!m_textures.contains(texture))
    {
        return;
    }
    m_backend.destroy_texture(texture.index());
    m_textures.destroy(texture);
}

PaletteId Renderer::create_palette()
{
    EMBER_ASSERT(m_initialized);
    const PaletteId palette = m_palettes.try_create();
    if (!palette.is_valid()) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Palette refused: all %u palettes are taken", m_palettes.capacity());
        return {};
    }
    m_backend.create_palette(palette.index());
    return palette;
}

PaletteId Renderer::create_palette(std::span<const PaletteColor, kPaletteColors> colors)
{
    const PaletteId palette = create_palette();
    if (palette.is_valid())
    {
        update_palette(palette, colors);
    }
    return palette;
}

void Renderer::update_palette(PaletteId palette, std::span<const PaletteColor, kPaletteColors> colors)
{
    EMBER_ASSERT(m_initialized);
    if (m_palettes.contains(palette))
    {
        m_backend.update_palette(palette.index(), colors);
    }
}

void Renderer::destroy_palette(PaletteId palette)
{
    EMBER_ASSERT(m_initialized);
    if (!m_palettes.contains(palette))
    {
        return;
    }
    m_backend.destroy_palette(palette.index());
    m_palettes.destroy(palette);
}

// Handles to backend indices. A stale texture, or an indexed one without a live palette, draws
// untextured: the sprite's rect in its colour.
void Renderer::resolve_sprites()
{
    m_draw_sprites.clear();
    for (const Sprite& sprite : m_canvas.sprites())
    {
        DrawSprite draw;
        draw.dst = sprite.dst;
        draw.uv = sprite.uv;
        draw.color = sprite.color;
        draw.filter = sprite.filter;
        draw.address_u = sprite.address_u;
        draw.address_v = sprite.address_v;

        if (const TextureRecord* record = m_textures.get(sprite.texture); record != nullptr)
        {
            const bool indexed = record->desc.format == TextureFormat::Indexed8;
            if (!indexed || m_palettes.contains(sprite.palette))
            {
                draw.texture = sprite.texture.index();
                draw.palette = indexed ? sprite.palette.index() : kNoTexture;
            }
        }
        m_draw_sprites.push_back(draw);
    }
}

} // namespace ember::renderer
