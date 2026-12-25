#pragma once

#include "pipkin/render.h"

#include <algorithm>

namespace pipkin {

// Touch and backlight updates keep running between frames. At rest, redraw only at
// a visual deadline, on a page change, or when new input may have changed the pixels.
class FrameSchedule {
    uint64_t next_ms = 0;
    uint64_t revision = 0;
    bool animating = false;
    bool host_confirmed = false;

    static uint64_t next_change(const State& state, uint64_t now) {
        if (state.boot.active && !state.about_open) {
            // animation_active handles the blinks, even while waiting for a reading.
            for (auto delay : {kBootHintMs, kBootQrMs})
                if (now < state.boot.started_ms + delay)
                    return state.boot.started_ms + delay;
            return UINT64_MAX;
        }

        uint64_t next = UINT64_MAX;
        const auto after = [&](uint64_t delay) {
            if (delay < next - now)
                next = now + delay;
        };
        const auto expires = [&](const Freshness& reading, uint64_t limit) {
            const auto age = reading.observation_age_ms(now);
            if (age && *age < limit)
                after(limit - *age);
        };
        if (state.about_open) {
            if (const auto time = unix_now(state, now)) {
                // The Status clock displays minutes, aligned to the host clock.
                const auto seconds = std::min(60 - *time % 60, kMaxUnix + 1 - *time);
                after(seconds * 1000 - (now - state.clock.anchor_ms) % 1000);
            }
        }
        const auto page = effective_page(state);
        const bool compact = page == Page::Overview && visible_pages(state).count == 3;
        for (std::size_t i = 0; i < state.providers.size(); ++i) {
            if ((page == Page::Codex && i != 0) || (page == Page::Claude && i != 1) ||
                !provider_visible(state, static_cast<Provider>(i)))
                continue;
            const auto& data = state.providers[i];
            // A newly stale group can also change which age Status displays.
            for (const auto* reading : visible_readings(data))
                if (reading)
                    expires(*reading, kStaleAfterMs);
            if (state.about_open) {
                if (const auto* reading = status_reading(data, now)) {
                    const auto age =
                        reading->observation_age_ms(now).value_or(now - reading->received_ms);
                    const uint64_t unit =
                        age < 60'000 ? 1000 : age < 3'600'000 ? 60'000 : 3'600'000;
                    after(unit - age % unit);
                }
                continue;
            }
            const auto& tasks = state.tasks[i];
            if (tasks.coverage == TaskCoverage::Partial &&
                (tasks.working || tasks.attention || tasks.blocked))
                expires(tasks.freshness, kTaskFreshMs);
            // Compact rows only display a countdown for a lone weekly window.
            if (!compact || !usable(data.session) || data.session.state == AllowanceState::NoCap) {
                next = std::min(next, next_countdown_ms(state, data.session, now));
                next = std::min(next, next_countdown_ms(state, data.weekly, now));
            }
        }
        return next;
    }

  public:
    bool receive(State& state, std::string_view line, uint64_t now) {
        bool changed = false;
        if (!ingest(state, line, now, &changed))
            return false;
        if (changed)
            next_ms = 0;
        else if (!animating && now < next_ms)
            next_ms = next_change(state, now); // Expiry can move on an identical task report.
        return true;
    }

    bool due(const State& state, uint64_t now, bool awake, bool demo = false) {
        if (!awake) {
            next_ms = 0; // Present the latest state immediately on wake.
            return false;
        }
        const bool moving = animation_active(state, now);
        const bool confirmed = state.about_open && host_alive(state, now);
        if (now < next_ms && state.view_revision == revision && moving == animating &&
            confirmed == host_confirmed)
            return false;
        // Both edges matter: the final frame can fall between animation ticks.
        animating = moving;
        revision = state.view_revision;
        host_confirmed = confirmed;
        // Demo time and observation ages stand still between page changes.
        next_ms = moving ? now + 33 : demo ? UINT64_MAX : next_change(state, now);
        return true;
    }
};

} // namespace pipkin
