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
#include "ember/engine/math/matrix.hpp"
#include "ember/engine/math/scalar.hpp"
#include "ember/engine/renderer/displacement_image.hpp"
#include "ember/engine/renderer/texture_lod.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/sys/window.hpp"
#include "ember/engine/time/time.hpp"

#include "font/debug_font.font.hpp"

#include <cstdarg>
#include <cstdio>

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

void Canvas::set_font(FontId font, TextureId texture, PaletteId palette, const FontImage* image)
{
    EMBER_ASSERT(font.index < kMaxFonts);
    m_fonts[font.index] = { texture, palette, image };
}

namespace
{

constexpr f32 kGlyphUvInset = 1.0f / 16.0f;

} // namespace

Vec2 Canvas::text(FontId font, Vec2 position, Color color, u32 scale, const char* format, ...)
{
    EMBER_ASSERT_MSG(font.index < kMaxFonts && m_fonts[font.index].image != nullptr, "text in no font");
    const Font& f = m_fonts[font.index];
    const FontImage& image = *f.image;

    char buffer[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    const f32 cell_width = static_cast<f32>(image.cell_width * scale);
    const f32 cell_height = static_cast<f32>(image.cell_height * scale);
    const f32 advance = static_cast<f32>(image.advance * scale);
    const f32 line_height = static_cast<f32>(image.line_height * scale);

    Vec2 pen = position;
    for (const char* c = buffer; *c != '\0'; ++c)
    {
        if (*c == '\n')
        {
            pen = { position.x, pen.y + line_height };
            continue;
        }

        u32 glyph = static_cast<u8>(*c);
        if (glyph < image.first_glyph || glyph >= image.first_glyph + image.glyph_count)
        {
            glyph = '?';
        }
        if (glyph != ' ')
        {
            const u32 cell = glyph - image.first_glyph;
            Sprite sprite;
            sprite.texture = f.texture;
            sprite.palette = f.palette;
            sprite.dst = { pen.x, pen.y, cell_width, cell_height };
            // The uv is 1/16 texel (the GS's UV step) short of the cell: a nearest sprite samples
            // texel floor(u + 0.5) a pixel, so at scale 2 and up a whole cell's last column and
            // row would land on the next cell's first. Every texel still covers `scale` pixels
            // (to scale 7).
            sprite.uv = { static_cast<f32>((cell % image.columns) * image.cell_width),
                          static_cast<f32>((cell / image.columns) * image.cell_height),
                          static_cast<f32>(image.cell_width) - kGlyphUvInset,
                          static_cast<f32>(image.cell_height) - kGlyphUvInset };
            sprite.color = color;
            this->sprite(sprite);
        }
        pen.x += advance;
    }
    return pen;
}

Vec2 Canvas::text_size(FontId font, u32 scale, const char* text) const
{
    EMBER_ASSERT_MSG(font.index < kMaxFonts && m_fonts[font.index].image != nullptr, "text in no font");
    const FontImage& image = *m_fonts[font.index].image;

    u32 longest = 0;
    u32 line = 0;
    u32 lines = 1;
    for (const char* c = text; *c != '\0'; ++c)
    {
        if (*c == '\n')
        {
            ++lines;
            line = 0;
            continue;
        }
        ++line;
        longest = line > longest ? line : longest;
    }
    return { static_cast<f32>(longest * image.advance * scale), static_cast<f32>(lines * image.line_height * scale) };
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
        !m_palettes.init(config.max_palettes, mem::Tag::Renderer) ||
        !m_static_meshes.init(config.max_static_meshes, mem::Tag::Renderer) ||
        !m_displaced_surfaces.init(config.max_displaced_surfaces, mem::Tag::Renderer))
    {
        m_textures.shutdown();
        m_palettes.shutdown();
        m_static_meshes.shutdown();
        m_displaced_surfaces.shutdown();
        return false;
    }

    if (!m_backend.init(config, window)) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Renderer backend failed to initialize");
        m_textures.shutdown();
        m_palettes.shutdown();
        m_static_meshes.shutdown();
        m_displaced_surfaces.shutdown();
        return false;
    }

    m_camera = {};
    m_lights = {};

    m_window = &window;
    m_init_time = time::now();
    m_initialized = true;

    m_debug_font = create_font(font::kDebugFont);
    if (!m_debug_font.is_valid()) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "The debug font could not be made");
        shutdown();
        return false;
    }

    m_last_present = 0;
    m_clock.reset();
    m_stats = {};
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

    destroy_font(m_debug_font);
    m_debug_font = {};

    // What the game left behind goes with the backend.
    for (u32 i = 0; i < kMaxFonts; ++i)
    {
        m_font_live[i] = false;
        m_canvas.set_font(FontId{ static_cast<u8>(i) }, {}, {}, nullptr);
    }
    m_backend.shutdown();
    m_textures.shutdown();
    m_palettes.shutdown();
    m_static_meshes.shutdown();
    m_displaced_surfaces.shutdown();
    m_initialized = false;
}

void Renderer::begin_frame()
{
    EMBER_ASSERT(m_initialized && !m_in_frame);

    m_backend.begin_frame();
    m_canvas.reset();
    m_draws.clear();
    m_draws_overflowed = false;
    m_clear_color = Color::opaque(0, 0, 0);
    m_in_frame = true;
}

void Renderer::end_frame()
{
    EMBER_ASSERT(m_initialized && m_in_frame);

    resolve_sprites();

    // The camera's projection, its aspect the display's unless the game set one, its near plane
    // no nearer than the PS2's clipper allows (kMinNear) on either platform.
    const f32 aspect = m_camera.aspect > 0.0f ? m_camera.aspect : display_aspect();
    const f32 near_z = m_camera.near_z > kMinNear ? m_camera.near_z : kMinNear;
    const f32 far_z = m_camera.far_z > near_z ? m_camera.far_z : near_z * 2.0f;

    f32 sin_half = 0.0f;
    f32 cos_half = 0.0f;
    math::sincos(m_camera.fov_y * 0.5f, &sin_half, &cos_half);

    FrameData frame;
    frame.clear_color = m_clear_color;
    frame.view_projection = m_camera.view * perspective(m_camera.fov_y, aspect, near_z, far_z);
    frame.focal_y = cos_half / sin_half; // as perspective's
    frame.lights = &m_lights;
    frame.draws = { m_draws.data(), m_draws.size() };
    frame.vertices = m_canvas.vertices();
    frame.sprites = { m_draw_sprites.data(), m_draw_sprites.size() };
    frame.commands = m_canvas.commands();

    const u64 work_end = time::now();
    m_backend.submit(frame, m_capture);
    m_capture = nullptr;
    m_in_frame = false;

    // The frame's period and work, from the previous present (the first frame has none).
    const u64 presented = time::now();
    if (m_last_present != 0)
    {
        m_clock.add(time::ticks_to_ms(presented - m_last_present), time::ticks_to_ms(work_end - m_last_present));
        m_stats = m_clock.stats();
    }
    m_last_present = presented;
}

// ------------------------------------------------------------------------------------------------
// Textures and palettes

namespace
{

constexpr bool is_texture_size(u32 size)
{
    return size >= 8 && size <= 1024 && (size & (size - 1)) == 0;
}

// Why `pixels` cannot be the texels of `desc`; nullptr when they can.
const char* pixels_problem(const TextureDesc& desc, std::span<const u8> pixels)
{
    const usize bits = static_cast<usize>(desc.width) * desc.height * texture_bits_per_texel(desc.format);
    if (pixels.size() != bits / 8)
    {
        return "its pixels are not width * height texels";
    }
    if ((reinterpret_cast<usize>(pixels.data()) & 15u) != 0)
    {
        return "its pixels are not 16-byte aligned";
    }
    return nullptr;
}

// Why `desc` cannot be a texture; nullptr when it can.
const char* texture_problem(const TextureDesc& desc)
{
    if (!is_texture_size(desc.width) || !is_texture_size(desc.height))
    {
        return "its width and height must be powers of two from 8 to 1024";
    }
    if (is_indexed(desc.format) && desc.width < 128)
    {
        return "an indexed texture is at least 128 texels wide (PSMT8's and PSMT4's TBW is even)";
    }
    return pixels_problem(desc, desc.pixels);
}

// Why `desc` cannot be a cooked texture; nullptr when it can. The loader checked the file
// (assets::parse_texture_file): this is what the renderer relies on.
const char* cooked_texture_problem(const CookedTextureDesc& desc)
{
    if (!is_texture_size(desc.width) || !is_texture_size(desc.height))
    {
        return "its width and height must be powers of two from 8 to 1024";
    }
    if (desc.levels.empty() || desc.levels.size() > kMaxTextureLevels || desc.levels[0].width != desc.width ||
        desc.levels[0].height != desc.height)
    {
        return "its levels are not 1 to 7 from its size down";
    }
    if (desc.rects.empty() || desc.upload.size() != static_cast<usize>(desc.blocks) * 256u ||
        (reinterpret_cast<usize>(desc.upload.data()) & 15u) != 0)
    {
        return "its upload is not its blocks' words, 16-byte aligned";
    }
    return nullptr;
}

} // namespace

TextureId Renderer::create_cooked_texture(const CookedTextureDesc& desc)
{
    EMBER_ASSERT(m_initialized && !m_in_frame);

    if (const char* problem = cooked_texture_problem(desc); problem != nullptr) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Cooked texture %ux%u refused: %s", static_cast<u32>(desc.width),
                   static_cast<u32>(desc.height), problem);
        return {};
    }

    const TextureRecord record{ TextureDesc{ desc.format, desc.width, desc.height, {} },
                                static_cast<u8>(desc.levels.size()), true };
    const TextureId texture = m_textures.try_create(record);
    if (!texture.is_valid()) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Texture refused: all %u textures are taken", m_textures.capacity());
        return {};
    }

    if (!m_backend.create_cooked_texture(texture.index(), desc)) [[unlikely]]
    {
        m_textures.destroy(texture);
        return {};
    }

    return texture;
}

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

bool Renderer::update_texture(TextureId texture, std::span<const u8> pixels)
{
    EMBER_ASSERT(m_initialized && !m_in_frame);

    TextureRecord* record = m_textures.get(texture);
    if (record == nullptr) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Texture update refused: the texture is gone");
        return false;
    }
    if (record->cooked) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Texture update refused: a cooked texture's pixels are its file's");
        return false;
    }
    if (const char* problem = pixels_problem(record->desc, pixels); problem != nullptr) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Texture %ux%u update refused: %s", static_cast<u32>(record->desc.width),
                   static_cast<u32>(record->desc.height), problem);
        return false;
    }

    record->desc.pixels = pixels;
    m_backend.update_texture(texture.index(), record->desc);
    return true;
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

PaletteId Renderer::create_cooked_palette(std::span<const u32, kPaletteColors> clut)
{
    const PaletteId palette = create_palette();
    if (palette.is_valid())
    {
        m_backend.update_palette_clut(palette.index(), clut);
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

FontId Renderer::create_font(const FontImage& image)
{
    EMBER_ASSERT(m_initialized && !m_in_frame);

    u32 index = 0;
    while (index < kMaxFonts && m_font_live[index])
    {
        ++index;
    }
    if (index == kMaxFonts)
    {
        log::error(log::Channel::Renderer, "Font %s refused: all %u fonts are taken", image.name, kMaxFonts);
        return {};
    }

    const TextureId texture =
        create_texture({ TextureFormat::Indexed8, image.atlas_width, image.atlas_height, image.indices });
    const PaletteId palette =
        create_palette(std::span<const PaletteColor, kPaletteColors>{ image.palette, kPaletteColors });
    if (!texture.is_valid() || !palette.is_valid())
    {
        destroy_texture(texture);
        destroy_palette(palette);
        return {};
    }

    const FontId font{ static_cast<u8>(index) };
    m_font_live[index] = true;
    m_font_textures[index] = texture;
    m_font_palettes[index] = palette;
    m_canvas.set_font(font, texture, palette, &image);
    return font;
}

void Renderer::destroy_font(FontId font)
{
    EMBER_ASSERT(m_initialized && !m_in_frame);
    if (!font.is_valid() || font.index >= kMaxFonts || !m_font_live[font.index])
    {
        return;
    }
    destroy_texture(m_font_textures[font.index]);
    destroy_palette(m_font_palettes[font.index]);
    m_font_live[font.index] = false;
    m_canvas.set_font(font, {}, {}, nullptr);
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
            const bool indexed = is_indexed(record->desc.format);
            if (!indexed || m_palettes.contains(sprite.palette))
            {
                draw.texture = sprite.texture.index();
                draw.palette = indexed ? sprite.palette.index() : kNoTexture;
                if (record->levels > 1 && sprite.mip_filter != MipFilter::None)
                {
                    draw.mip_filter = sprite.mip_filter;
                    draw.levels = record->levels;
                }
            }
        }
        m_draw_sprites.push_back(draw);
    }
}

// ------------------------------------------------------------------------------------------------
// Static meshes

StaticMeshId Renderer::create_static_mesh(const StaticMeshDesc& desc)
{
    EMBER_ASSERT(m_initialized && !m_in_frame);

    const char* problem = nullptr;
    if (desc.vertices.empty() || desc.indices.empty() || desc.indices.size() % 3 != 0)
    {
        problem = "not a triangle list";
    }
    else if (desc.vertices.size() > 0x10000u)
    {
        problem = "more vertices than u16 indices reach";
    }
    else
    {
        for (const u16 index : desc.indices)
        {
            if (index >= desc.vertices.size())
            {
                problem = "an index past the vertices";
                break;
            }
        }
    }
    if (problem != nullptr) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Static mesh of %zu vertices refused: %s", desc.vertices.size(), problem);
        return {};
    }

    const StaticMeshId mesh = m_static_meshes.try_create(StaticMeshRecord{ static_cast<u32>(desc.vertices.size()),
                                                                           static_cast<u32>(desc.indices.size()),
                                                                           uv_density(desc.vertices, desc.indices) });
    if (!mesh.is_valid()) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Static mesh refused: all %u meshes are taken", m_static_meshes.capacity());
        return {};
    }

    if (!m_backend.create_static_mesh(mesh.index(), desc)) [[unlikely]]
    {
        m_static_meshes.destroy(mesh);
        return {};
    }
    return mesh;
}

void Renderer::destroy_static_mesh(StaticMeshId mesh)
{
    EMBER_ASSERT(m_initialized && !m_in_frame);
    if (!m_static_meshes.contains(mesh))
    {
        return;
    }
    m_backend.destroy_static_mesh(mesh.index());
    m_static_meshes.destroy(mesh);
}

void Renderer::set_camera(const Camera& camera)
{
    EMBER_ASSERT_MSG(camera.near_z >= kMinNear, "the near plane is at least kMinNear (types.hpp)");
    m_camera = camera;
}

void Renderer::draw_static_mesh(StaticMeshId mesh, const Mat4& transform, const Material& material)
{
    EMBER_ASSERT(m_initialized && m_in_frame);
    const StaticMeshRecord* record = m_static_meshes.get(mesh);
    if (record == nullptr)
    {
        return;
    }
    add_draw(MeshKind::Static, mesh.index(), record->uv_density, transform, material, {});
}

bool Renderer::add_draw(MeshKind kind, u32 mesh, f32 uv_density, const Mat4& transform, const Material& material,
                        const Displacement& displacement)
{
    if (m_draws.size() == m_draws.capacity()) [[unlikely]]
    {
        if (!m_draws_overflowed)
        {
            log::warning(log::Channel::Renderer, "More than %u 3D draws this frame: dropped", kMaxMeshDraws);
            m_draws_overflowed = true;
        }
        return false;
    }

    DrawMesh draw;
    draw.kind = kind;
    draw.mesh = mesh;
    draw.transform = transform;
    draw.color = material.color;
    draw.displacement = displacement;

    for (const MaterialPass& pass : material.passes)
    {
        DrawPass out;
        out.filter = pass.filter;
        out.address_u = pass.address_u;
        out.address_v = pass.address_v;
        out.function = pass.function;
        out.blend = pass.blend;
        out.fix = pass.fix;

        if (const TextureRecord* record = m_textures.get(pass.texture); record != nullptr)
        {
            const bool indexed = is_indexed(record->desc.format);
            if (!indexed || m_palettes.contains(pass.palette))
            {
                out.texture = pass.texture.index();
                out.palette = indexed ? pass.palette.index() : kNoTexture;

                // A mipmapped texture's level comes from its texels a unit (texture_lod.hpp).
                if (record->levels > 1 && pass.mip_filter != MipFilter::None)
                {
                    out.mip_filter = pass.mip_filter;
                    out.levels = record->levels;
                    out.texel_density_log2 =
                        texel_density_log2(record->desc.width, record->desc.height, uv_density, transform);
                }
            }
        }
        draw.passes.push_back(out);
    }
    if (draw.passes.empty())
    {
        draw.passes.push_back(DrawPass{});
    }

    m_draws.push_back(draw);
    return true;
}

// ------------------------------------------------------------------------------------------------
// Displaced surfaces

DisplacedSurfaceId Renderer::create_displaced_surface(const DisplacedSurfaceDesc& desc)
{
    EMBER_ASSERT(m_initialized && !m_in_frame);

    const char* problem = nullptr;
    const DisplacementImage* image = desc.image;
    if (image == nullptr)
    {
        problem = "no image";
    }
    else if (!(desc.half_extent > 0.0f))
    {
        problem = "an extent that is not positive";
    }
    else if (!(image->gradient_scale > 0.0f) || !(image->depth > 0.0f))
    {
        problem = "a gradient scale or depth that is not positive";
    }
    else
    {
        for (u32 level = 0; level < kDisplacementLevels; ++level)
        {
            if (image->levels[level].size() != displacement_level_points(1u << level))
            {
                problem = "a level of the wrong size";
                break;
            }
        }
    }
    if (problem != nullptr) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Displaced surface of %s refused: %s",
                   image != nullptr && image->name != nullptr ? image->name : "?", problem);
        return {};
    }

    const DisplacedSurfaceId surface = m_displaced_surfaces.try_create(DisplacedSurfaceRecord{ desc });
    if (!surface.is_valid()) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Displaced surface refused: all %u surfaces are taken",
                   m_displaced_surfaces.capacity());
        return {};
    }

    if (!m_backend.create_displaced_surface(surface.index(), desc)) [[unlikely]]
    {
        m_displaced_surfaces.destroy(surface);
        return {};
    }
    return surface;
}

void Renderer::destroy_displaced_surface(DisplacedSurfaceId surface)
{
    EMBER_ASSERT(m_initialized && !m_in_frame);
    if (!m_displaced_surfaces.contains(surface))
    {
        return;
    }
    m_backend.destroy_displaced_surface(surface.index());
    m_displaced_surfaces.destroy(surface);
}

void Renderer::draw_displaced_surface(DisplacedSurfaceId surface, const Mat4& transform, const Material& material,
                                      const Displacement& displacement)
{
    EMBER_ASSERT(m_initialized && m_in_frame);
    EMBER_ASSERT_MSG(displacement_level(displacement.quads) < kDisplacementLevels,
                     "a displaced surface's level is 1, 2, 4 or 8 quads a patch side, not %u",
                     static_cast<u32>(displacement.quads));
    const DisplacedSurfaceRecord* record = m_displaced_surfaces.get(surface);
    if (record == nullptr || displacement_level(displacement.quads) >= kDisplacementLevels)
    {
        return;
    }

    // Its texture coordinates go from 0 to 1 across its side of 2 * half_extent.
    const f32 uv_density = 0.5f / record->desc.half_extent;
    add_draw(MeshKind::Displaced, surface.index(), uv_density, transform, material, displacement);
}

f32 Renderer::display_aspect() const
{
#if EMBER_PLATFORM_PS2
    // An SD mode fills a 4:3 TV whatever its lines; the HD modes' pixels are square on a 16:9 one
    // (1080i's 1920x1024 is letterboxed in its 1080 lines).
    return width() > 640 ? static_cast<f32>(width()) / static_cast<f32>(height()) : 4.0f / 3.0f;
#else  // EMBER_PLATFORM_PS2
    return static_cast<f32>(width()) / static_cast<f32>(height());
#endif // EMBER_PLATFORM_PS2
}

// ------------------------------------------------------------------------------------------------
// The stats overlay

namespace
{

// `value` with one decimal ("16.7"), without printf's %f (it goes through double, cpp-style.md).
struct Tenths
{
    u32 whole;
    u32 tenth;
};

Tenths tenths(f32 value)
{
    const f32 clamped = value < 0.0f ? 0.0f : (value > 99999.0f ? 99999.0f : value);
    const u32 total = static_cast<u32>(clamped * 10.0f + 0.5f);
    return { total / 10, total % 10 };
}

} // namespace

void draw_stats(Canvas& canvas, FontId font, const FrameStats& stats, Vec2 at)
{
    const Tenths fps = tenths(stats.fps);
    const Tenths frame = tenths(stats.frame_ms);
    const Tenths max = tenths(stats.max_frame_ms);
    const Tenths work = tenths(stats.work_ms);

    char line[96];
    std::snprintf(line, sizeof(line), "%u.%u FPS  %u.%u MS  MAX %u.%u  WORK %u.%u MS", fps.whole, fps.tenth,
                  frame.whole, frame.tenth, max.whole, max.tenth, work.whole, work.tenth);

    // A band two pixels larger than the text all round, then the text over it.
    const Vec2 size = canvas.text_size(font, 1, line);
    canvas.rect({ at.x - 2.0f, at.y - 2.0f, size.x + 4.0f, size.y + 4.0f }, Color::translucent(0, 0, 0, 0.55f));
    canvas.text(font, at, Color::opaque(255, 255, 255), 1, "%s", line);
}

} // namespace ember::renderer
