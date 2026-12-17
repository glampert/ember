// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: smoketest.cpp
// Brief: game::Smoketest: captures at listed frames, compared with references or blessed. See
//        smoketest.hpp.
// ================================================================================================

#include "ember/engine/game/smoketest.hpp"

#include "ember/engine/log.hpp"
#include "ember/engine/renderer/renderer.hpp"
#include "ember/engine/sys/cmdline.hpp"

#include <cstdio>

namespace ember::game
{

bool Smoketest::init(const char* name, std::span<const u32> frames, const SmoketestTolerance& tolerance)
{
    m_name = name;
    m_tolerance = tolerance;
    m_active = sys::cmdline::has_flag("--smoketest");
    m_bless = m_active && sys::cmdline::has_flag("--bless");
    if (!m_active)
    {
        return true;
    }

    if (frames.empty() || frames.size() > kMaxFrames)
    {
        log::error(log::Channel::Game, "%s: a smoketest lists 1 to %u frames, not %zu", name, kMaxFrames,
                   frames.size());
        return false;
    }
    for (usize i = 0; i < frames.size(); ++i)
    {
        if (i > 0 && frames[i] <= frames[i - 1])
        {
            log::error(log::Channel::Game, "%s: a smoketest's frames must rise", name);
            return false;
        }
        m_frames[i] = frames[i];
    }
    m_count = static_cast<u32>(frames.size());

    log::info(log::Channel::Game, "%s: smoketest %s %u frames", name, m_bless ? "blessing" : "checking", m_count);
    return true;
}

SmoketestStatus Smoketest::frame(renderer::Renderer& renderer, u32 frame)
{
    if (!m_active)
    {
        return SmoketestStatus::Off;
    }

    // The capture requested at a listed frame is filled when that frame ends.
    if (m_waiting && frame > m_pending)
    {
        m_waiting = false;
        if (!check(m_pending))
        {
            ++m_failures;
        }
    }

    // A listed frame the game never drew (frames skipped) fails rather than passing unchecked.
    while (!m_waiting && m_next < m_count && frame > m_frames[m_next])
    {
        log::error(log::Channel::Game, "%s: smoketest frame %u FAIL (never drawn)", m_name, m_frames[m_next]);
        ++m_failures;
        ++m_next;
    }

    if (!m_waiting && m_next == m_count)
    {
        if (m_failures == 0)
        {
            log::info(log::Channel::Game, "%s: smoketest %s (%u frames)", m_name, m_bless ? "BLESSED" : "PASS",
                      m_count);
            return SmoketestStatus::Passed;
        }
        log::error(log::Channel::Game, "%s: smoketest FAIL (%u of %u frames)", m_name, m_failures, m_count);
        return SmoketestStatus::Failed;
    }

    if (!m_waiting && frame == m_frames[m_next])
    {
        renderer.request_capture(m_capture);
        m_pending = frame;
        m_waiting = true;
        ++m_next;
    }
    return SmoketestStatus::Running;
}

bool Smoketest::check(u32 frame)
{
    if (!m_capture.valid())
    {
        log::error(log::Channel::Game, "%s: smoketest frame %u FAIL (no capture)", m_name, frame);
        return false;
    }

    char path[96];
    if (m_bless)
    {
        std::snprintf(path, sizeof(path), "user/references/%s/frame-%04u.png", m_name, frame);
        const bool written = renderer::write_png(m_capture, path);
        m_capture.reset();
        if (!written)
        {
            log::error(log::Channel::Game, "%s: smoketest frame %u FAIL (could not write %s)", m_name, frame, path);
        }
        return written;
    }

    std::snprintf(path, sizeof(path), "data/references/%s/frame-%04u.png", m_name, frame);
    renderer::Image reference;
    if (!renderer::read_png(path, reference))
    {
        log::error(log::Channel::Game, "%s: smoketest frame %u FAIL (no reference %s)", m_name, frame, path);
        m_capture.reset();
        return false;
    }

    const renderer::ImageDiff diff = renderer::compare_images(m_capture, reference, m_tolerance.channel);
    const u32 pixels = reference.width * reference.height;
    const u32 allowed = static_cast<u32>(static_cast<u64>(pixels) * m_tolerance.max_over / 1000u);
    const bool passed = diff.same_size && diff.over <= allowed && diff.max_error <= m_tolerance.max_error;

    if (!diff.same_size)
    {
        log::error(log::Channel::Game, "%s: smoketest frame %u FAIL (%ux%u, the reference is %ux%u)", m_name, frame,
                   m_capture.width, m_capture.height, reference.width, reference.height);
    }
    else if (passed)
    {
        log::info(log::Channel::Game, "%s: smoketest frame %u PASS (max error %u, %u of %u pixels over %u)", m_name,
                  frame, diff.max_error, diff.over, pixels, m_tolerance.channel);
    }
    else
    {
        log::error(log::Channel::Game,
                   "%s: smoketest frame %u FAIL (max error %u of %u allowed, %u pixels over %u of %u allowed; first at "
                   "%u,%u)",
                   m_name, frame, diff.max_error, m_tolerance.max_error, diff.over, m_tolerance.channel, allowed,
                   diff.first_x, diff.first_y);
    }

    if (!passed)
    {
        char name[64];
        std::snprintf(name, sizeof(name), "%s-frame-%04u", m_name, frame);
        renderer::write_capture(m_capture, name);

        renderer::Image picture;
        if (renderer::make_diff_image(m_capture, reference, m_tolerance.channel, picture))
        {
            std::snprintf(name, sizeof(name), "%s-frame-%04u-diff", m_name, frame);
            renderer::write_capture(picture, name);
        }
    }

    m_capture.reset();
    return passed;
}

} // namespace ember::game
