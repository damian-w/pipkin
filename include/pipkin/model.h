#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace pipkin {

// Panel pixels. The 4-inch build (PIPKIN_DISPLAY_480X320) draws the 320 x 240 layout 4/3 larger,
// using the extra width; layout and touch coordinates are panel pixels divided by that scale.
#if PIPKIN_DISPLAY_480X320
constexpr int kDisplayWidth = 480;
constexpr int kDisplayHeight = 320;
constexpr int kScaleNumerator = 4;
constexpr int kScaleDenominator = 3;
#else
constexpr int kDisplayWidth = 320;
constexpr int kDisplayHeight = 240;
constexpr int kScaleNumerator = 1;
constexpr int kScaleDenominator = 1;
#endif
constexpr int kLayoutWidth = kDisplayWidth * kScaleDenominator / kScaleNumerator;
constexpr int kLayoutHeight = kDisplayHeight * kScaleDenominator / kScaleNumerator;
static_assert(kLayoutHeight == 240);
// Touch regions follow the rendered layout.
constexpr int kOverviewSplit = 110;
constexpr int kNavigationTop = 208;
// Supported wall-clock range in Unix seconds.
constexpr int64_t kMinUnix = 1577836800;
constexpr int64_t kMaxUnix = 4102444800;
// The protocol version is the major version shared with the CLI; every record carries it.
#define PIPKIN_PROTOCOL "2"
constexpr std::string_view kIdentifyRequest = "v=" PIPKIN_PROTOCOL " kind=identify";
constexpr std::size_t kMaxPacketBytes = 768;
constexpr uint64_t kStaleAfterMs = 5 * 60 * 1000;
constexpr uint64_t kHostLivenessMs = 60 * 1000;
// Allow three missed 30-second heartbeats before blanking a powered USB display.
constexpr uint64_t kHostPresenceMs = 90 * 1000;
constexpr uint64_t kHostWakeMs = 60 * 1000;
constexpr uint64_t kTransitionMs = 650;
constexpr uint64_t kStatusIdleMs = 60 * 1000;
constexpr uint64_t kAboutHoldMs = 3000;
constexpr uint64_t kTouchReleaseGraceMs = 100;
constexpr uint64_t kBootIntroMs = 1440;
constexpr uint64_t kBootFinishMs = 4000;
// Dim/off delays start when the latest reading becomes stale.
constexpr uint64_t kDimAfterStaleMs = 5 * 60 * 1000;
constexpr uint64_t kOffAfterStaleMs = 15 * 60 * 1000;
constexpr uint64_t kTouchWakeMs = 60 * 1000;
constexpr uint8_t kDimLevel = 20;
// The helper sends task counts on change and at least every 15 seconds.
constexpr uint64_t kTaskFreshMs = 45 * 1000;
constexpr uint16_t kMaxTaskCount = 999;

enum class Provider : uint8_t { Codex, Claude };
enum class Page : uint8_t { Overview, Codex, Claude, About };
enum class AllowanceState : uint8_t { Unknown, Metered, NoCap, NotStarted, Unsupported };
enum class AppState : uint8_t { Unknown, Available, Unavailable, Unsupported };
enum class HostState : uint8_t { Unknown, Awake, Asleep, Disconnected };
enum class TaskCoverage : uint8_t { Unknown, Partial, Unavailable, Unsupported };

struct Freshness {
    std::optional<int64_t> observed_unix;
    uint64_t received_ms = 0;
    std::optional<uint64_t> age_on_receipt_ms;
    uint64_t observation_epoch = 0;
    // Preserve ordering and age across an explicitly unknown observation.
    std::optional<int64_t> last_observed_unix;
    std::optional<uint64_t> last_observed_age_ms;

    std::optional<uint64_t> observation_age_ms(uint64_t now_ms) const;
    // An unknown observation age is never reported as stale.
    bool known_stale(uint64_t now_ms) const;
};

struct Window {
    AllowanceState state = AllowanceState::Unknown;
    std::optional<uint16_t> used_tenths;
    std::optional<int64_t> reset_unix;
    std::optional<uint32_t> duration_seconds;
    Freshness freshness;
    // Animate from the value on screen when an update arrives.
    std::optional<uint16_t> from_used_tenths;
    uint64_t changed_ms = 0;
};

struct ProviderData {
    std::array<char, 33> account{};
    AppState app = AppState::Unknown;
    Window session;
    Window weekly;
    std::optional<uint32_t> banked_resets;
    Freshness banked_freshness;
};

// Observed local GUI tasks; counts are partial, and idle or unknown tasks are not sent.
// Kept apart from ProviderData so allowance updates and sign-out never touch them.
struct Tasks {
    TaskCoverage coverage = TaskCoverage::Unknown;
    uint16_t working = 0;
    uint16_t attention = 0;
    uint16_t blocked = 0;
    Freshness freshness;
};

struct Clock {
    std::optional<int64_t> anchor_unix;
    uint64_t anchor_ms = 0;
    int16_t utc_offset_minutes = 0;
    uint64_t observation_epoch = 0;
};

struct DeviceInfo {
    // Static firmware metadata; never populated from usage packets.
    std::string_view firmware_version = "Unknown";
    std::string_view git_revision = "Unknown";
};

struct TouchGesture {
    bool active = false;
    // Taps stay precise while holds allow more finger drift.
    bool moved = false;
    bool hold_moved = false;
    bool consumed = false;
    int16_t start_x = 0;
    int16_t start_y = 0;
    int16_t last_x = 0;
    int16_t last_y = 0;
    uint64_t started_ms = 0;
    std::optional<uint64_t> release_started_ms;
};

struct Boot {
    bool active = false;
    uint64_t started_ms = 0;
    std::optional<uint64_t> ready_ms;
};

struct State {
    std::array<ProviderData, 2> providers{};
    std::array<Tasks, 2> tasks{};
    Boot boot;
    Clock clock;
    HostState host = HostState::Unknown;
    std::optional<uint64_t> host_received_ms;
    std::optional<uint64_t> host_woke_ms;
    bool transport_connected = false;
    Page page = Page::Overview;
    bool about_open = false;
    DeviceInfo device_info;
    TouchGesture gesture;
    uint64_t page_entered_ms = 0;
    uint64_t touched_ms = 0;
    uint64_t view_revision = 0;
    uint64_t last_sequence = 0;
    uint64_t last_received_ms = 0;
};

struct VisiblePages {
    std::array<Page, 3> pages{};
    uint8_t count = 0;
};

std::optional<int64_t> unix_now(const State& state, uint64_t now_ms);
bool host_alive(const State& state, uint64_t now_ms);
double transition(uint64_t start_ms, uint64_t now_ms);
uint16_t shown_used(const Window& window, uint64_t now_ms);
bool changing(const Window& window, uint64_t now_ms);
bool metered(const Window& window);
// Metered, uncapped or not started: enough to show the window.
bool usable(const Window& window);
// Session, weekly and banked, with null entries for groups that have no visible reading.
std::array<const Freshness*, 3> visible_readings(const ProviderData& provider);
// Restarts the page reveal.
void view_changed(State& state, uint64_t now_ms);
// Applies one record without its line ending. Unchanged heartbeats and task reports can
// refresh deadlines without changing displayed content. A rejected record changes nothing.
bool ingest(State& state, std::string_view line, uint64_t now_ms, bool* content_changed = nullptr);
// Partial counts observed recently by the synchronized clock; anything else shows no tasks.
bool tasks_current(const Tasks& tasks, uint64_t now_ms);
// Tasks alone never make a provider visible.
bool provider_visible(const State& state, Provider provider);
VisiblePages visible_pages(const State& state);
bool page_visible(const State& state, Page page);
Page effective_page(const State& state);
void restore_page(State& state, Page page, uint64_t now_ms = 0);
Page selected_page(const State& state);
// Touch coordinates are layout coordinates (kLayoutWidth x kLayoutHeight).
void tap(State& state, int x, int y, uint64_t now_ms);
void swipe(State& state, int direction, uint64_t now_ms);
void touch(State& state, bool pressed, int x, int y, uint64_t now_ms);
void start_boot(State& state, uint64_t now_ms);
// Finish after both the intro and the first reading.
std::optional<uint64_t> boot_finish_ms(const Boot& boot);
void idle(State& state, uint64_t now_ms);
// Newest visible reading's observation age, falling back to time since receipt for dimming.
std::optional<uint64_t> newest_reading_age_ms(const State& state, uint64_t now_ms);
uint8_t backlight_level(const State& state, uint64_t now_ms);

} // namespace pipkin
