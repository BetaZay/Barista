#pragma once

#include <barista/engine/api/keyboard.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace barista::drh
{
struct HomeMenuUpdate
{
	bool display_changed = false;
	bool play_sound = false;
	std::optional<uint8_t> brightness;
};

class GamepadHomeMenu
{
public:
	GamepadHomeMenu();
	~GamepadHomeMenu();
	GamepadHomeMenu(const GamepadHomeMenu&) = delete;
	GamepadHomeMenu& operator=(const GamepadHomeMenu&) = delete;

	HomeMenuUpdate process_input(std::span<uint8_t> report);
	void render(std::span<uint8_t> i420, bool battery_valid, uint8_t battery_charge,
		uint8_t opacity = 255) const;

    bool show_keyboard(const barista::api::KeyboardRequest& request);
    void cancel_keyboard(uint32_t id = 0);
    std::optional<barista::api::KeyboardResult> take_keyboard_result();
    bool keyboard_open() const;

	bool open() const { return m_open.load(); }
	uint64_t revision() const { return m_revision.load(); }
	// Keyboard edits invalidate pixels without restarting the video stream.
	uint64_t keyframe_revision() const { return m_keyframe_revision.load(); }
	uint8_t opacity() const;
	bool rumble_enabled() const;
	bool rumble_active() const;

private:
    void activate_keyboard_key(size_t key);
    void finish_keyboard(barista::api::KeyboardOutcome outcome);
    bool m_keyboard_open = false, m_keyboard_shift = false, m_keyboard_symbols = false;
    barista::api::KeyboardRequest m_keyboard_request;
    std::string m_keyboard_text;
    size_t m_keyboard_selected = 10;
    uint32_t m_keyboard_captured_buttons = 0;
    bool m_keyboard_captured_touch = false;
    std::optional<barista::api::KeyboardResult> m_keyboard_result;
	struct FontData;
	mutable std::mutex m_mutex;
	std::unique_ptr<FontData> m_fonts;
	std::atomic_bool m_open{false};
	std::atomic_uint64_t m_revision{0};
	std::atomic_uint64_t m_keyframe_revision{0};
	std::atomic_int64_t m_rumble_until_ms{0};
	uint32_t m_previous_buttons = 0;
	bool m_touch_pressed = false;
	bool m_touch_captured = false;
	uint8_t m_selected_row = 0;
	uint8_t m_brightness = 3;
	bool m_rumble_enabled = true;
	int64_t m_transition_started_ms = 0;
	uint8_t m_transition_from = 0;
	mutable std::mutex m_render_mutex;
	mutable std::vector<uint8_t> m_cached_menu;
	mutable uint64_t m_cached_revision = static_cast<uint64_t>(-1);
	mutable uint8_t m_cached_battery = 0;
	mutable bool m_cached_battery_valid = false;
};
}
