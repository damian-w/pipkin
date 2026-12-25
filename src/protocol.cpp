#include "pipkin/model.h"

#include <algorithm>
#include <charconv>
#include <initializer_list>
#include <limits>
#include <utility>

namespace pipkin {
namespace {

struct Token {
    std::string_view key;
    std::string_view value;
};

struct Packet {
    std::array<Token, 32> tokens{};
    std::size_t count = 0;

    std::optional<std::string_view> get(std::string_view key) const {
        for (std::size_t i = 0; i < count; ++i)
            if (tokens[i].key == key)
                return tokens[i].value;
        return std::nullopt;
    }

    bool only(std::initializer_list<std::string_view> keys) const {
        for (std::size_t i = 0; i < count; ++i)
            if (std::find(keys.begin(), keys.end(), tokens[i].key) == keys.end())
                return false;
        return true;
    }
};

bool tokenize(std::string_view line, Packet& packet) {
    if (line.empty() || line.size() > kMaxPacketBytes)
        return false;
    for (const char c : line)
        if (c < 32 || c > 126)
            return false;
    while (!line.empty()) {
        if (packet.count == packet.tokens.size())
            return false;
        const auto space = line.find(' ');
        const auto token = line.substr(0, space);
        const auto equals = token.find('=');
        if (equals == 0 || equals == token.npos || equals + 1 == token.size() ||
            token.find('=', equals + 1) != token.npos)
            return false;
        const auto key = token.substr(0, equals);
        if (packet.get(key))
            return false;
        packet.tokens[packet.count++] = {key, token.substr(equals + 1)};
        if (space == line.npos)
            break;
        line.remove_prefix(space + 1);
        if (line.empty())
            return false;
    }
    return true;
}

template <typename T>
bool number(std::optional<std::string_view> text, T minimum, T maximum, T& value) {
    if (!text || text->empty())
        return false;
    T parsed{};
    const auto result = std::from_chars(text->data(), text->data() + text->size(), parsed);
    if (result.ec != std::errc{} || result.ptr != text->data() + text->size() || parsed < minimum ||
        parsed > maximum)
        return false;
    value = parsed;
    return true;
}

// An absent or null value stays unknown.
template <typename T>
bool nullable(std::optional<std::string_view> text, T minimum, T maximum, std::optional<T>& value) {
    if (!text || text == "null")
        return true;
    T parsed{};
    if (!number(text, minimum, maximum, parsed))
        return false;
    value = parsed;
    return true;
}

bool identifier(std::string_view text) {
    if (text.empty() || text.size() > 32 || text == "null")
        return false;
    for (const char c : text)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '-' || c == '_' || c == '.'))
            return false;
    return true;
}

bool provider(const Packet& packet, std::size_t& index) {
    const auto value = packet.get("provider");
    if (value == "codex")
        index = 0;
    else if (value == "claude")
        index = 1;
    else
        return false;
    return true;
}

bool freshness(Freshness& result, const Freshness& previous, std::optional<int64_t> observed,
               const State& state, uint64_t now_ms) {
    const bool same_epoch = previous.observation_epoch == state.clock.observation_epoch;
    const auto watermark = same_epoch ? previous.last_observed_unix : std::nullopt;
    if (observed && watermark && *observed < *watermark)
        return false;
    Freshness previous_watermark = previous;
    previous_watermark.age_on_receipt_ms =
        same_epoch ? previous.last_observed_age_ms : std::nullopt;
    const auto previous_age = previous_watermark.observation_age_ms(now_ms);
    result = Freshness{};
    result.observed_unix = observed;
    result.received_ms = now_ms;
    result.observation_epoch = state.clock.observation_epoch;
    if (const auto now = unix_now(state, now_ms); now && observed)
        result.age_on_receipt_ms =
            static_cast<uint64_t>(std::max<int64_t>(0, *now - *observed)) * 1000;
    if (observed && observed == watermark && previous_age)
        result.age_on_receipt_ms = std::max(*previous_age, result.age_on_receipt_ms.value_or(0));
    result.last_observed_unix = observed ? observed : watermark;
    result.last_observed_age_ms = observed ? result.age_on_receipt_ms : previous_age;
    return true;
}

// Observations must belong to the current clock epoch; the initial epoch can be omitted.
bool current_epoch(const Packet& packet, const State& state) {
    uint64_t epoch = 0;
    return (!packet.get("clock_epoch") ||
            number<uint64_t>(packet.get("clock_epoch"), 0, std::numeric_limits<uint64_t>::max(),
                             epoch)) &&
           epoch == state.clock.observation_epoch;
}

bool window(const Packet& packet, bool session, Window& result, bool full,
            std::optional<int64_t> observed, const State& state, uint64_t now_ms) {
    const auto status = packet.get(session ? "session" : "weekly");
    const auto id = packet.get(session ? "session_id" : "weekly_id");
    const auto used = packet.get(session ? "session_used" : "weekly_used");
    const auto reset = packet.get(session ? "session_reset" : "weekly_reset");
    const auto seconds = packet.get(session ? "session_seconds" : "weekly_seconds");
    const bool details = id || used || reset || seconds;
    // Omitting a group in a full snapshot is an observed clear. Patches leave it alone.
    if (!status && !full)
        return !details;
    const Window previous = result;
    result = Window{};
    if (!freshness(result.freshness, previous.freshness, observed, state, now_ms))
        return false;
    if (!status || status == "null")
        return !details;
    if (status == "metered")
        result.state = AllowanceState::Metered;
    else if (status == "no_cap" && session)
        result.state = AllowanceState::NoCap;
    else if (status == "not_started")
        result.state = AllowanceState::NotStarted;
    else if (status == "unsupported")
        result.state = AllowanceState::Unsupported;
    else
        return false;
    if (result.state == AllowanceState::NoCap || result.state == AllowanceState::Unsupported)
        return !details;
    if (!id || !identifier(*id))
        return false;
    if (result.state == AllowanceState::Metered) {
        uint16_t value = 0;
        if (!number<uint16_t>(used, 0, 1000, value))
            return false;
        result.used_tenths = value;
        if (previous.state == AllowanceState::Metered && previous.used_tenths &&
            shown_used(previous, now_ms) != value) {
            result.from_used_tenths = shown_used(previous, now_ms);
            result.changed_ms = now_ms;
        }
    } else if (used)
        return false;
    return nullable<int64_t>(reset, kMinUnix, kMaxUnix, result.reset_unix) &&
           nullable<uint32_t>(seconds, 1, 366 * 24 * 60 * 60, result.duration_seconds);
}

bool usage(const Packet& packet, State& state, uint64_t now_ms) {
    if (!packet.only({"v", "kind", "seq", "provider", "mode", "account", "observed", "clock_epoch",
                      "session", "session_id", "session_used", "session_reset", "session_seconds",
                      "weekly", "weekly_id", "weekly_used", "weekly_reset", "weekly_seconds",
                      "banked"}))
        return false;
    std::size_t index = 0;
    if (!provider(packet, index))
        return false;
    const auto mode = packet.get("mode");
    if (mode != "full" && mode != "patch")
        return false;
    const auto account = packet.get("account");
    if (!account)
        return false;
    auto& data = state.providers[index];
    if (account == "null") {
        if (mode != "full" || !packet.only({"v", "kind", "seq", "provider", "mode", "account"}))
            return false;
        data = ProviderData{};
        data.app = AppState::Unavailable;
        return true;
    }
    if (!identifier(*account))
        return false;
    std::array<char, 33> account_id{};
    std::copy(account->begin(), account->end(), account_id.begin());
    const bool same_account = data.account == account_id;
    if ((mode == "patch" && !same_account) || !current_epoch(packet, state))
        return false;
    std::optional<int64_t> observed;
    if (!packet.get("observed") ||
        !nullable<int64_t>(packet.get("observed"), kMinUnix, kMaxUnix, observed))
        return false;
    const auto now = unix_now(state, now_ms);
    if (now && observed && *observed > *now + 30)
        return false;
    if (!same_account)
        data = ProviderData{};
    data.account = account_id;
    const bool full = mode == "full";
    if (!window(packet, true, data.session, full, observed, state, now_ms) ||
        !window(packet, false, data.weekly, full, observed, state, now_ms))
        return false;
    const auto banked = packet.get("banked");
    if (full || banked) {
        const auto previous = data.banked_freshness;
        data.banked_resets.reset();
        if (!freshness(data.banked_freshness, previous, observed, state, now_ms) ||
            !nullable<uint32_t>(banked, 0, 1000000, data.banked_resets))
            return false;
    }
    return true;
}

// Each record replaces the provider's observed counts; only partial coverage carries counts.
bool tasks(const Packet& packet, State& state, uint64_t now_ms) {
    if (!packet.only({"v", "kind", "seq", "provider", "coverage", "observed", "clock_epoch",
                      "working", "attention", "blocked"}))
        return false;
    std::size_t index = 0;
    int64_t observed = 0;
    if (!provider(packet, index) || !current_epoch(packet, state) ||
        !number<int64_t>(packet.get("observed"), kMinUnix, kMaxUnix, observed))
        return false;
    if (const auto now = unix_now(state, now_ms); now && observed > *now + 30)
        return false;
    Tasks result;
    const auto coverage = packet.get("coverage");
    if (coverage == "partial")
        result.coverage = TaskCoverage::Partial;
    else if (coverage == "unavailable")
        result.coverage = TaskCoverage::Unavailable;
    else if (coverage == "unsupported")
        result.coverage = TaskCoverage::Unsupported;
    else
        return false;
    const std::pair<std::string_view, uint16_t*> counts[] = {{"working", &result.working},
                                                             {"attention", &result.attention},
                                                             {"blocked", &result.blocked}};
    for (const auto& [key, count] : counts) {
        const auto value = packet.get(key);
        if (result.coverage == TaskCoverage::Partial
                ? !number<uint16_t>(value, 0, kMaxTaskCount, *count)
                : value.has_value())
            return false;
    }
    auto& stored = state.tasks[index];
    if (!freshness(result.freshness, stored.freshness, observed, state, now_ms))
        return false;
    stored = result;
    return true;
}

bool apply(const Packet& packet, std::string_view kind, State& state, uint64_t sequence,
           uint64_t now_ms) {
    if (kind == "usage")
        return usage(packet, state, now_ms);
    if (kind == "tasks")
        return tasks(packet, state, now_ms);
    if (kind == "clock") {
        if (!packet.only({"v", "kind", "seq", "unix", "tz", "rebase"}))
            return false;
        int64_t epoch = 0;
        int16_t offset = 0;
        if (!number<int64_t>(packet.get("unix"), kMinUnix, kMaxUnix, epoch) ||
            !number<int16_t>(packet.get("tz"), -840, 840, offset))
            return false;
        const auto rebase = packet.get("rebase");
        if (rebase && rebase != "1")
            return false;
        const auto previous = unix_now(state, now_ms);
        if (previous && (epoch < *previous - 300 || epoch > *previous + 300) && !rebase)
            return false;
        // A rebase's sequence number becomes the new observation epoch.
        if (rebase && !sequence)
            return false;
        state.clock = {epoch, now_ms, offset, rebase ? sequence : state.clock.observation_epoch};
        // A rebase follows a wake or clock jump; earlier task lists no longer apply.
        if (rebase)
            state.tasks = {};
        return true;
    }
    if (kind == "host") {
        if (!packet.only({"v", "kind", "seq", "state"}))
            return false;
        const auto status = packet.get("state");
        if (status == "awake") {
            // Ordinary heartbeats must not continually restart the wake grace.
            // A real wake or recovery from missing heartbeats lights stale readings
            // while the helper fetches fresh observations.
            if (state.host != HostState::Awake || !state.host_received_ms ||
                now_ms - *state.host_received_ms >= kHostPresenceMs)
                state.host_woke_ms = now_ms;
            state.host = HostState::Awake;
        } else if (status == "asleep")
            state.host = HostState::Asleep;
        else if (status == "disconnected")
            state.host = HostState::Disconnected;
        else
            return false;
        state.host_received_ms = now_ms;
        // Never carry working or attention dots across host sleep or helper exit.
        if (state.host != HostState::Awake)
            state.tasks = {};
        return true;
    }
    if (kind == "app") {
        if (!packet.only({"v", "kind", "seq", "provider", "state"}))
            return false;
        std::size_t index = 0;
        if (!provider(packet, index))
            return false;
        auto& data = state.providers[index];
        const auto status = packet.get("state");
        if (status == "available")
            data.app = AppState::Available;
        else if (status == "unavailable")
            data.app = AppState::Unavailable;
        else if (status == "unsupported")
            data.app = AppState::Unsupported;
        else if (status == "signed_out") {
            data = ProviderData{};
            data.app = AppState::Unavailable;
        } else
            return false;
        return true;
    }
    return false;
}

} // namespace

bool ingest(State& state, std::string_view line, uint64_t now_ms, bool* content_changed) {
    Packet packet;
    uint64_t sequence = 0;
    if (!tokenize(line, packet) || packet.get("v") != PIPKIN_PROTOCOL ||
        now_ms < state.last_received_ms)
        return false;
    const auto kind = packet.get("kind");
    if (!kind)
        return false;
    // Sequence is optional so stateless senders need no identify round trip; usage ordering is
    // enforced independently by per-group observation watermarks.
    const bool sequenced = packet.get("seq").has_value();
    if (sequenced &&
        (!number<uint64_t>(packet.get("seq"), 1, std::numeric_limits<uint64_t>::max(), sequence) ||
         sequence <= state.last_sequence))
        return false;
    State next = state;
    if (next.host == HostState::Disconnected) {
        next.host = HostState::Unknown;
        next.host_received_ms.reset();
    }
    next.transport_connected = true;
    if (!apply(packet, *kind, next, sequence, now_ms))
        return false;
    const auto lost = [&](Page page, Provider provider) {
        return state.page == page && provider_visible(state, provider) &&
               !provider_visible(next, provider);
    };
    if (lost(Page::Codex, Provider::Codex) || lost(Page::Claude, Provider::Claude))
        next.page = selected_page(next);
    if (effective_page(next) != effective_page(state))
        view_changed(next, now_ms);
    if (next.host == HostState::Disconnected)
        next.transport_connected = false;
    if (sequenced)
        next.last_sequence = sequence;
    next.last_received_ms = now_ms;
    if (content_changed) {
        // Repeated reports still advance timestamps and sequence numbers. A reconnect or
        // newly current task list must redraw even if its counts are unchanged.
        *content_changed = true;
        if (kind == "host" && next.host == HostState::Awake && host_alive(state, now_ms))
            *content_changed = false;
        if (kind == "tasks" && state.transport_connected) {
            const auto same = [now_ms](const Tasks& a, const Tasks& b) {
                return a.working == b.working && a.attention == b.attention &&
                       a.blocked == b.blocked &&
                       tasks_current(a, now_ms) == tasks_current(b, now_ms);
            };
            *content_changed = !std::equal(state.tasks.begin(), state.tasks.end(),
                                           next.tasks.begin(), same);
        }
    }
    state = next;
    return true;
}

} // namespace pipkin
