#include "drh/encoder/format_slot_scheduler.h"
#include "drh/encoder/video_packet_schedule.h"
#include <atomic>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

int main()
{
	using namespace std::chrono;
	using Scheduler = barista::drh::FormatSlotScheduler;
	static_assert(Scheduler::Period == nanoseconds(16683333));
	// Multiple raw requests can collapse into a single producer event. Keep
	// window boundaries intact when an interval ends during recovery.
	barista::drh::VideoResyncPhases phases;
	phases.StartFrame(true, false, 0);
	phases.StartFrame(false, true, 2);
	const auto first = phases.TakeCounts();
	if (first.settling != 2 || first.resumed || first.other) return 1;
	phases.StartFrame(false, false, 5);
	phases.StartFrame(true, false, 6);
	const auto second = phases.TakeCounts();
	if (second.settling || second.resumed != 3 || second.other != 1) return 1;
	std::atomic_bool stop{false};
	const auto report_failure = [](const std::string& error) { std::cerr << error << '\n'; };
	std::atomic_uint published{0};
	std::vector<Scheduler::Clock::time_point> times;
	Scheduler scheduler(stop, [&](std::optional<uint32_t> legacy) {
		times.push_back(Scheduler::Clock::now());
		const auto stamp = ++published;
		return legacy.value_or(stamp);
	}, report_failure);
	Scheduler::Slot idr, predicted, ordinary;
	if (!scheduler.Reserve(true, {}, idr) || !scheduler.WaitForRecoveryGap()) return 1;
	// The source advances on each format. Sample the latest revision after
	// the mandatory gap and still use the very next slot for the resumed P.
	const auto sampled = published.load();
	if (!scheduler.Reserve(false, {}, predicted)) return 1;
	if (sampled != idr.timestamp + 1 || predicted.timestamp != sampled + 1) return 1;
	if (!scheduler.Reserve(false, {}, ordinary) || ordinary.timestamp != predicted.timestamp + 1) return 1;
	const auto elapsed = ordinary.published - idr.published;
	if (elapsed < Scheduler::Period * 2 || elapsed > Scheduler::Period * 4) return 1;
	// Simulate slow encoding without reserving video: the format clock continues.
	const auto before = published.load();
	std::this_thread::sleep_for(milliseconds(85));
	if (published.load() < before + 4) return 1;
	Scheduler::Slot legacy;
	if (!scheduler.Reserve(true, 12345, legacy) || legacy.timestamp != 12345) return 1;
	// Rollback and file producers reserve immediately. The scheduler must
	// still keep the intervening format free of video.
	const auto legacy_slot = published.load();
	if (!scheduler.Reserve(false, {}, ordinary) || ordinary.timestamp != legacy_slot + 2) return 1;
	if (!scheduler.Finish() || scheduler.Reserve(false, {}, ordinary)) return 1;
	const auto counts = scheduler.TakeCounts();
	// The fake timestamp advances just 1 us on a 16.7 ms clock. It must
	// be flagged, without comparing the injected legacy stamp to the AP.
	if (!counts.clockSteps || counts.maxClockStepUs < 8000 ||
		counts.video != 5 || counts.gaps != 2 || counts.empty < 4 || counts.blocked ||
		counts.video + counts.gaps + counts.empty != times.size() || scheduler.TakeCounts().video)
		return 1;
	for (size_t i = 1; i < times.size(); ++i)
		if (times[i] - times[i - 1] < milliseconds(8)) return 1;
	// An IDR and its required format-only gap must each survive backpressure.
	constexpr uint32_t idr_stamp = 1234, predicted_stamp = 5678;
	unsigned idr_attempts = 0, gap_attempts = 0;
	bool idr_published = false, gap_published = false, predicted_before_gap = false;
	std::vector<Scheduler::Clock::time_point> retry_times;
	Scheduler retries(stop, [&](std::optional<uint32_t> legacy) -> std::optional<uint32_t> {
		if (legacy == idr_stamp)
		{
			retry_times.push_back(Scheduler::Clock::now());
			if (++idr_attempts < 3) return std::nullopt;
			idr_published = true;
			return legacy;
		}
		if (idr_published && !gap_published && !legacy)
		{
			retry_times.push_back(Scheduler::Clock::now());
			if (++gap_attempts < 3) return std::nullopt;
			gap_published = true;
		}
		if (legacy == predicted_stamp) predicted_before_gap = !gap_published;
		return legacy.value_or(1);
	}, report_failure);
	if (!retries.Reserve(true, idr_stamp, idr) || idr.timestamp != idr_stamp) return 1;
	if (!retries.WaitForRecoveryGap() || !gap_published) return 1;
	if (!retries.Reserve(false, predicted_stamp, predicted) || predicted.timestamp != predicted_stamp) return 1;
	if (!retries.Finish() || idr_attempts != 3 || gap_attempts != 3 || predicted_before_gap)
	{
		std::cerr << "IDR or format-only slot advanced before successful publication\n";
		return 1;
	}
	const auto retried = retries.TakeCounts();
	if (retried.video != 2 || retried.gaps != 1 || retried.blocked != 4) return 1;
	if (retry_times[2] - retry_times[0] < milliseconds(8) ||
		retry_times[5] - retry_times[3] < milliseconds(8))
	{
		std::cerr << "Format backpressure triggered an immediate retry loop\n";
		return 1;
	}

	// A blocked publisher must not cause a catch-up burst of stale formats.
	std::vector<Scheduler::Clock::time_point> stalled_times;
	Scheduler::Clock::time_point stalled_return;
	Scheduler stalled(stop, [&](std::optional<uint32_t>) -> std::optional<uint32_t> {
		stalled_times.push_back(Scheduler::Clock::now());
		if (stalled_times.size() == 1)
		{
			std::this_thread::sleep_for(milliseconds(45));
			stalled_return = Scheduler::Clock::now();
			return std::nullopt;
		}
		return uint32_t(stalled_times.size());
	}, report_failure);
	std::this_thread::sleep_for(milliseconds(110));
	if (!stalled.Finish() || stalled_times.size() < 3) return 1;
	const auto delayed = stalled.TakeCounts();
	if (delayed.skipped < 2 || delayed.blocked != 1 || delayed.empty + 1 != stalled_times.size()) return 1;
	if (stalled_times[1] - stalled_return < milliseconds(8)) return 1;
	for (size_t i = 1; i < stalled_times.size(); ++i)
		if (stalled_times[i] - stalled_times[i - 1] < milliseconds(8)) return 1;
	const std::string error = "sendto(format): Network is unreachable (errno=101)";
	std::vector<std::string> failures;
	Scheduler failed(stop, [&](std::optional<uint32_t>) -> std::optional<uint32_t> {
		throw std::runtime_error(error);
	}, [&](const std::string& detail) { failures.push_back(detail); });
	if (failed.Reserve(false, {}, ordinary) || failed.WaitForRecoveryGap() || failed.Finish()) return 1;
	if (failures.size() != 1 || failures.front().find(error) == std::string::npos) return 1;
	std::cout << "Independent format clock, backpressure retries, IDR gap, legacy stamp, stall and fatal detail passed\n";
}
