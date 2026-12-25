#include "frame_schedule.h"
#include "pipkin/demo.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

using namespace pipkin;

namespace {

constexpr auto heartbeat = "v=2 kind=host state=awake";
constexpr auto snapshot = "v=2 kind=usage provider=codex account=a mode=full observed=1800000000 "
                          "session=metered session_id=s session_used=500 "
                          "weekly=metered weekly_id=w weekly_used=800";

struct Display {
    State state;
    FrameSchedule frames;
    std::vector<uint16_t> pixels;

    void send(std::string_view line, uint64_t now = 0) {
        assert(frames.receive(state, line, now));
    }

    void tick(uint64_t now, bool expect_draw, bool demo = false) {
        if (demo)
            play_demo(state, now);
        idle(state, now);
        const bool lit = backlight_level(state, now) != 0;
        const bool draw = frames.due(state, now, lit, demo);
        assert(draw == expect_draw);
        if (!lit) {
            assert(!draw);
            return;
        }
        // Every skipped, settled frame must match a fresh render pixel for pixel.
        std::vector<uint16_t> reference(kDisplayWidth * kDisplayHeight);
        render(state, now, reference.data());
        if (draw)
            pixels.swap(reference);
        else if (!animation_active(state, now))
            assert(reference == pixels);
    }
};

void idle_and_power() {
    Display d;
    d.send("v=2 kind=clock unix=1800000000 tz=0");
    d.send(heartbeat);
    d.send(snapshot);
    d.state.page = Page::Codex;
    d.tick(1000, true);
    for (uint64_t t = 2000; t <= 60000; t += 1000) {
        if (t % 30000 == 0)
            d.send(heartbeat, t);
        d.tick(t, false);
    }
    assert(!d.frames.receive(d.state, "v=2 kind=host state=bad", 60000));
    d.tick(60000, false);
    d.send("v=2 kind=host state=asleep", 61000);
    d.tick(61000, false);
    d.send("v=2 kind=app provider=codex state=unavailable", 62000);
    d.tick(62000, false);
    d.send(heartbeat, 63000);
    d.tick(63000, true);
    d.tick(63000 + kHostPresenceMs, false);
    touch(d.state, true, 40, 70, 154000);
    d.tick(154000, true);
    d.send("v=2 kind=host state=disconnected", 155000);
    d.tick(155000, false);
    // A task packet can implicitly restore the transport, even without visible tasks.
    d.send("v=2 kind=tasks provider=codex coverage=unavailable observed=1800000156", 156000);
    d.tick(156000, true);
}

void tasks_and_expiry() {
    Display d;
    d.send("v=2 kind=clock unix=1800000000 tz=0");
    d.send(heartbeat);
    d.send(snapshot);
    const std::string tasks =
        "v=2 kind=tasks provider=codex coverage=partial working=2 attention=0 blocked=0 observed=";
    d.send(tasks + "1800000000");
    d.tick(0, true);
    const auto dots = d.pixels;
    d.send(tasks + "1800000015", 15000);
    d.tick(15000, false);
    d.tick(kTaskFreshMs, false); // Identical task counts moved the expiry by 15 seconds.
    d.tick(kTaskFreshMs + 14999, false);
    d.tick(kTaskFreshMs + 15000, true);
    assert(d.pixels != dots);
    d.send(tasks + "1800000060", 60000);
    d.send(heartbeat, 60000);
    d.tick(60000, true);
    assert(d.pixels == dots);
}

void countdown_boundaries() {
    // The host clock's seconds need not start on a whole second of uptime.
    constexpr uint64_t start = 231;
    constexpr unsigned cases[][2] = {{59, 59}, {60, 1}, {61, 2}, {3600, 1},
                                     {86400, 1}, {86402, 3}, {604800, 1}, {604802, 3}};
    for (const auto& example : cases) {
        Display d;
        d.send("v=2 kind=clock unix=1800000000 tz=0", start);
        d.send(std::string(snapshot) + " session_reset=" + std::to_string(1800000000 + example[0]),
               start);
        d.tick(start, true);
        const auto initial = d.pixels;
        const auto change = start + example[1] * 1000;
        d.tick(change - 1, false);
        d.tick(change, true);
        assert(d.pixels != initial);
    }

    // A compact two-provider Overview hides paired countdowns but shows a lone weekly one.
    Display compact;
    compact.send("v=2 kind=clock unix=1800000000 tz=0");
    compact.send(std::string(snapshot) + " session_reset=1800000060");
    compact.send("v=2 kind=usage provider=claude account=b mode=full observed=1800000000 "
                 "session=no_cap weekly=metered weekly_id=w weekly_used=200 "
                 "weekly_reset=1800000061");
    compact.tick(0, true);
    compact.tick(1000, false);
    compact.tick(2000, true);
}

void freshness_and_status() {
    Display d;
    d.send("v=2 kind=clock unix=1800000000 tz=0");
    d.send("v=2 kind=usage provider=codex account=a mode=full observed=1799999705 "
           "session=metered session_id=s session_used=500");
    d.send("v=2 kind=usage provider=codex account=a mode=patch observed=1799999900 "
           "weekly=metered weekly_id=w weekly_used=800");
    d.state.about_open = true;
    d.tick(0, true);
    const auto fresh = d.pixels;
    d.tick(4999, false);
    d.tick(5000, true); // The session became stale before the displayed weekly age changed.
    assert(d.pixels != fresh);

    Display balance;
    balance.send("v=2 kind=clock unix=1800000000 tz=0");
    balance.send(heartbeat);
    balance.send("v=2 kind=usage provider=codex account=a mode=full observed=1799999705 banked=2");
    balance.tick(0, true);
    balance.tick(4999, false);
    balance.send(heartbeat, 5000); // Repeated reports cannot postpone an already-due frame.
    balance.tick(5000, true);

    Display status;
    status.send(heartbeat);
    status.send("v=2 kind=clock unix=1800000057 tz=480", 125);
    status.state.about_open = true;
    status.state.gesture.active = true; // Keep Status open past the host timeout.
    status.tick(125, true);
    status.tick(3124, false);
    status.tick(3125, true); // Clock changed minutes.
    status.tick(kHostLivenessMs - 1, false);
    status.tick(kHostLivenessMs, true);
    status.send(heartbeat, kHostLivenessMs);
    status.tick(kHostLivenessMs, true);
    status.send("v=2 kind=usage provider=codex account=a mode=full observed=null banked=1", 60150);
    status.tick(60150, true);
    status.tick(61149, false);
    status.tick(61150, true); // Unsynchronized reading shows receipt age.
}

void boot_and_animation() {
    Display boot;
    start_boot(boot.state, 100);
    boot.tick(100, true);
    boot.tick(4100, true);
    boot.tick(6100, false);
    boot.tick(7300, true); // Blink while waiting.
    boot.tick(7500, true);
    for (const auto delay : {kBootHintMs, kBootQrMs}) {
        boot.tick(100 + delay - 1, false);
        boot.tick(100 + delay, true);
    }

    Display demo;
    start_boot(demo.state, 0);
    demo.tick(3200, true, true);
    demo.tick(7200, true, true);
    demo.tick(7220, false, true);
    demo.tick(7240, true, true);
    demo.tick(7840, true, true);
    demo.tick(7850, true, true); // Final reveal frame before the next 33 ms tick.
    demo.tick(11000, false, true);
    demo.tick(11200, true, true);
    assert(effective_page(demo.state) == Page::Codex);
}

} // namespace

int main() {
    idle_and_power();
    tasks_and_expiry();
    countdown_boundaries();
    freshness_and_status();
    boot_and_animation();
    std::puts("Frame scheduling, redraw boundaries and skipped pixel checks passed.");
}
