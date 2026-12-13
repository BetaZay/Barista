#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace barista::drh
{
// The format clock must continue while the encoder is busy or recovery omits
// video. One producer reserves one future slot; encoded reference frames are
// never dropped. An empty publish result retries the same slot next tick.
class FormatSlotScheduler
{
public:
	using Clock = std::chrono::steady_clock;
	// 1001/60000 seconds, retaining fractional microseconds on the host.
	static constexpr auto Period = std::chrono::nanoseconds(16683333);
	struct Slot { uint32_t timestamp{}; Clock::time_point published{}; };
	struct Counts
	{
		uint64_t video{}, gaps{}, empty{}, blocked{}, skipped{};
		uint64_t clockSteps{}, maxClockStepUs{};
	};
	using Publish = std::function<std::optional<uint32_t>(std::optional<uint32_t>)>;
	using Failure = std::function<void(const std::string&)>;
	FormatSlotScheduler(const std::atomic_bool& stop, Publish publish, Failure on_failure)
		: m_stop(stop), m_publish(std::move(publish)), m_on_failure(std::move(on_failure)),
		m_thread([this] { Run(); }) {}
	~FormatSlotScheduler() { Finish(); }
	FormatSlotScheduler(const FormatSlotScheduler&) = delete;
	FormatSlotScheduler& operator=(const FormatSlotScheduler&) = delete;

	bool Reserve(bool idr, std::optional<uint32_t> legacy_timestamp, Slot& slot)
	{
		std::unique_lock lock(m_mutex);
		if (m_closing) return false;
		m_pending = true;
		m_idr = idr;
		m_legacy = legacy_timestamp;
		m_changed.wait(lock, [this] { return !m_pending || m_closing; });
		if (m_closing) return false;
		slot = m_slot;
		return true;
	}

	// A live producer can take a fresher sample at the format-only tick.
	// A failed format send must not release it or consume the gap.
	bool WaitForRecoveryGap()
	{
		std::unique_lock lock(m_mutex);
		m_changed.wait(lock, [this] { return !m_gap || m_closing; });
		return !m_closing;
	}

	Counts TakeCounts()
	{
		std::lock_guard lock(m_mutex);
		return std::exchange(m_counts, Counts{});
	}

	bool Finish()
	{
		{
			std::lock_guard lock(m_mutex);
			m_closing = true;
		}
		m_changed.notify_all();
		if (m_thread.joinable()) m_thread.join();
		return !m_failed;
	}

private:
	void Run()
	{
		std::unique_lock lock(m_mutex);
		auto deadline = Clock::now();
		std::optional<std::string> failure;
		while (!m_closing)
		{
			if (m_changed.wait_until(lock, deadline, [this] { return m_closing; })) break;
			if (m_stop.load()) break;
			const bool video = m_pending && !m_gap;
			try
			{
				const auto timestamp = m_publish(video ? m_legacy : std::nullopt);
				if (!timestamp)
					++m_counts.blocked;
				else
				{
					// Compare the media clock to the actual publication interval.
					// A jump is distinct from a late host wakeup. Subtract in
					// unsigned space so a normal 32-bit TSF wrap is harmless.
					const auto published = Clock::now();
					if (!m_legacy && m_previous)
					{
						const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
							published - m_previous->published).count();
						const auto advance = static_cast<int32_t>(*timestamp - m_previous->timestamp);
						const uint64_t step = advance < elapsed ? elapsed - advance : advance - elapsed;
						m_counts.clockSteps += step >= 1000;
						if (step > m_counts.maxClockStepUs) m_counts.maxClockStepUs = step;
					}
					m_previous = m_legacy ? std::nullopt : std::optional{Slot{*timestamp, published}};
					if (m_gap)
					{
						++m_counts.gaps;
						m_changed.notify_all();
					}
					else if (!video)
						++m_counts.empty;
					// Every published IDR needs one successful format-only slot after it.
					m_gap = video && m_idr;
					if (video)
					{
						++m_counts.video;
						m_slot = {*timestamp, published};
						m_pending = false;
						m_changed.notify_all();
					}
				}
			}
			catch (const std::exception& error)
			{
				failure = error.what();
				break;
			}
			catch (...)
			{
				failure = "unknown format publisher error";
				break;
			}
			deadline += Period;
			// Never burst stale formats after a scheduler or transport stall.
			const auto now = Clock::now();
			if (deadline <= now)
			{
				m_counts.skipped += 1 + (now - deadline) / Period;
				deadline = now + Period;
			}
		}
		m_closing = true;
		m_failed = failure.has_value();
		m_changed.notify_all();
		lock.unlock();
		if (failure) m_on_failure(*failure);
	}
	const std::atomic_bool& m_stop;
	Publish m_publish;
	Failure m_on_failure;
	std::mutex m_mutex;
	std::condition_variable m_changed;
	bool m_closing = false, m_failed = false, m_pending = false, m_idr = false, m_gap = false;
	std::optional<uint32_t> m_legacy;
	std::optional<Slot> m_previous;
	Slot m_slot;
	Counts m_counts;
	std::thread m_thread;
};
}
