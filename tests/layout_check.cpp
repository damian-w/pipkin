#include "pipkin/render.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <vector>

namespace {
using namespace pipkin;
using Frame = std::vector<uint16_t>;

int panel(int n) {
    return (n * kScaleNumerator + kScaleDenominator / 2) / kScaleDenominator;
}

Frame frame(const State& state, int rows = kDisplayHeight) {
    Frame pixels(kDisplayWidth * kDisplayHeight);
    for (int y = 0; y < kDisplayHeight; y += rows)
        render(state, 1000, pixels.data() + y * kDisplayWidth, y,
               std::min(rows, kDisplayHeight - y));
    return pixels;
}

// Locate each element by the fully covered pixels in its RGB565 colour. This checks the
// rendered result independently of which elements the layout decides to wrap.
struct Bounds {
    int left = kDisplayWidth, right = -1, top = kDisplayHeight, bottom = -1;

    void add(int x, int y) {
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
    }
    bool present() const { return right >= left; }
    bool separate(const Bounds& other) const {
        return right < other.left || other.right < left || bottom < other.top || other.bottom < top;
    }
};

void check_heading(const Frame& pixels, int top, int end, bool warning, bool tasks) {
    Bounds title, badge, status, dots;
    for (int y = panel(top); y < panel(end); ++y)
        for (int x = 0; x < kDisplayWidth; ++x) {
            const auto color = pixels[y * kDisplayWidth + x];
            if (color == 0xefbe)
                title.add(x, y);
            if (color == 0x29c8)
                badge.add(x, y);
            if (color == 0xf5d0)
                status.add(x, y);
            if (color == 0x6d5f || color == 0xf5e8 || color == 0xf30c)
                dots.add(x, y);
        }
    assert(title.present() && badge.present());
    assert(status.present() == warning && dots.present() == tasks);
    assert(title.separate(badge) && title.separate(status) && title.separate(dots));
    assert(badge.separate(status) && badge.separate(dots) && status.separate(dots));
}

void crowded_headings() {
    State s;
    for (auto& p : s.providers) {
        p.session.state = AllowanceState::Metered;
        p.session.used_tenths = 500;
        p.session.freshness.age_on_receipt_ms = kStaleAfterMs;
        p.banked_resets = 2;
    }
    // The original CYD overlap involved Claude Code, two resets, six dots and a stale warning.
    constexpr int all_counts_full = 3 * kMaxTaskCount;
    for (int n : {0, 5, 6, 7, all_counts_full}) {
        for (auto& t : s.tasks) {
            t.coverage = TaskCoverage::Partial;
            t.freshness.age_on_receipt_ms = 0;
            t.working = n / 3;
            t.attention = n / 3;
            t.blocked = n - 2 * (n / 3);
        }
        if (n == all_counts_full)
            for (auto& p : s.providers) {
                p.banked_resets = 1000000;
                p.app = AppState::Unsupported;
            }
        const auto overview = frame(s);
        check_heading(overview, 0, 45, true, n != 0);
        check_heading(overview, kOverviewSplit + 1, 151, true, n != 0);
        assert(overview == frame(s, 16));
        if (n == all_counts_full)
            assert(overview == frame(s, 1));

        State single = s;
        single.providers[0] = {};
        check_heading(frame(single), 0, 81, true, n != 0);
        single.page = Page::Claude;
        const auto detail = frame(single);
        check_heading(detail, 0, 38, false, n != 0);
        assert(detail == frame(single, 16));
        if (n == all_counts_full)
            assert(detail == frame(single, 1));
    }
}

void durations() {
    for (auto page : {Page::Overview, Page::Codex}) {
        State s;
        s.page = page;
        auto& p = s.providers[0];
        p.session.state = p.weekly.state = AllowanceState::Metered;
        p.session.used_tenths = p.weekly.used_tenths = 500;
        const auto usual = frame(s);
        p.session.duration_seconds = 5 * 3600;
        p.weekly.duration_seconds = 7 * 86400;
        assert(frame(s) == usual);
        for (auto* window : {&p.session, &p.weekly}) {
            const auto original = window->duration_seconds;
            auto previous = usual;
            for (int seconds : {1, 59, 60, 90 * 60, 90 * 60 + 1, 3 * 3600, 366 * 86400}) {
                window->duration_seconds = seconds;
                const auto current = frame(s);
                assert(current != usual && current != previous);
                previous = current;
            }
            window->duration_seconds = original;
        }
        // Wide eight-digit second counts must leave a gutter between paired labels.
        p.session.duration_seconds = p.weekly.duration_seconds = 24444444;
        const auto wide = frame(s);
        const int y = page == Page::Overview ? 81 : 50;
        for (int row = panel(y); row < panel(y + 14); ++row)
            for (int x = kDisplayWidth / 2 - 3; x < kDisplayWidth / 2 + 3; ++x)
                assert(wide[row * kDisplayWidth + x] == wide[0]);
    }
}
} // namespace

int main() {
    crowded_headings();
    durations();
    std::puts("Crowded provider headings and allowance duration labels passed.");
}
