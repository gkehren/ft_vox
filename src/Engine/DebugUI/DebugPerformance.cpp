// Performance panel (issue #179): CPU/GPU profiling without running a
// benchmark. Preserves the previous Profiler functionality (hierarchical
// scopes, frame history, averages/1% low, GPU per-pass timestamps, worker
// jobs, spikes) and adds a flat, sortable scope table with
// current/average/peak columns plus per-scope history graphs. The benchmark
// controls moved to the dedicated Benchmark panel.

#include <Engine/DebugUI/DebugPanels.hpp>
#include <Engine/DebugUI/DebugUiEngine.hpp>
#include <Engine/UiScale.hpp>
#include <Engine/DeveloperUi.hpp>
#include <Engine/DebugUI/DebugPanelUtil.hpp>
#include <Engine/Profiler.hpp>
#include <Engine/GpuProfile.hpp>
#include <Vulkan/VkGpuProfiler.hpp>

#include <imgui/imgui.h>

#include <algorithm>

namespace debugui
{
namespace
{
float historyMax(const MetricHistory &h, float floorMax)
{
	float m = floorMax;
	for (size_t i = 0; i < h.count(); ++i)
		m = std::max(m, h.back(h.count() - 1 - i) * 1.1f);
	return m;
}
} // namespace

void drawPerformance(UiState &s, DeveloperUiFrame &frame)
{
	if (!s.panels.performance)
		return;
	const float scale = ui::effectiveScale(frame.uiScale);
	ImGui::SetNextWindowSize(ImVec2(ui::scaled(520.f, scale), ui::scaled(620.f, scale)), ImGuiCond_FirstUseEver);
	if (s.takeDetailFocus(DetailPanel::Performance))
	{
		ImGui::SetNextWindowCollapsed(false);
		ImGui::SetNextWindowFocus();
	}
	if (!ImGui::Begin(ui::windows::kPerformance, &s.panels.performance))
	{
		ImGui::End();
		return;
	}

	Profiler &prof = GetProfiler();

	bool capturing = prof.enabled();
	if (ImGui::Checkbox("Capture", &capturing))
	{
		prof.setEnabled(capturing);
		syncDebugCpuCapture(s, prof);
	}
	ImGui::SameLine();
	if (ImGui::Button("Clear history"))
	{
		prof.clearHistory();
		const auto epoch = prof.captureEpoch();
		if (frame.gpu)
			frame.gpu->syncCapture(epoch);
		syncDebugCpuCapture(s, prof);
		syncDebugGpuCapture(s, frame.gpu, epoch);
	}
	ImGui::SameLine();
	ImGui::TextDisabled(capturing ? "CPU capture running" : "CPU capture paused");

	if (frame.gameUiStats)
	{
		const auto &[recordedFrame, ui] = *frame.gameUiStats;
		ImGui::SeparatorText("Game UI");
		ImGui::TextDisabled("Recorded frame %llu", static_cast<unsigned long long>(recordedFrame));
		ImGui::Text("%u draws, %u vertices, %u dropped quads", ui.draws, ui.vertices, ui.dropped);
		ImGui::Text("%u sets, %llu KiB instances, %llu KiB font, %llu KiB composition",
			ui.descriptorSets, static_cast<unsigned long long>(ui.instanceBytes / 1024),
			static_cast<unsigned long long>(ui.fontBytes / 1024),
			static_cast<unsigned long long>(ui.compositionBytes / 1024));
	}

	const float frameMs = s.frame.cpuFrameMs;
	const float avgMs = s.frame.avgMs;
	const float fpsEst = avgMs > 0.f ? 1000.f / avgMs : 0.f;
	const float p1 = s.frame.onePercentLowMs;

	ImGui::SeparatorText("CPU frame (visible workspace)");
	if (s.cpuFrameTimes.count() && avgMs > 0.f)
		ImGui::Text("%s%.1f FPS  |  %.2f ms  |  avg %.2f ms", capturing ? "" : "Last capture: ", fpsEst, frameMs, avgMs);
	else
		ImGui::TextDisabled(capturing ? "Waiting for a completed CPU sample." : "No active CPU measurement.");
	if (p1 > 0.f)
		ImGui::Text("1%% low (slow frames): %.2f ms  (~%.0f FPS)", p1, 1000.f / p1);

	{
		std::array<float, kMetricHistorySize> ordered;
		const auto count = s.cpuFrameTimes.count();
		s.cpuFrameTimes.copyOrdered(ordered.data());
		float maxY = 33.3f;
		for (size_t i = 0; i < count; ++i)
			maxY = std::max(maxY, ordered[i] * 1.1f);
		plotHistory("##ft", ordered.data(), static_cast<int>(count), 0.f, maxY, ImVec2(-1.f, ui::scaled(80.f, scale)));
		ImGui::TextDisabled("Graph scale 0–%.0f ms  (16.7 = 60 FPS, 33.3 = 30 FPS)", maxY);
	}

	// --- Flat scope table: current / average / peak, click to plot ---
	ImGui::SeparatorText("CPU scopes (flat, aggregated by name)");
	if (s.scopeStatCount == 0)
	{
		ImGui::TextDisabled("No scope statistics yet — enable Capture and wait a frame");
	}
	else
	{
		ImGui::SetNextItemWidth(-ui::scaled(69.f, scale));
		ImGui::InputTextWithHint("##scope-filter", "Filter scopes by name", s.scopeFilter.data(), s.scopeFilter.size());
		ImGui::SameLine();
		if (ImGui::Button("Clear##filter"))
			s.scopeFilter[0] = '\0';
		std::array<int, kMaxScopeStats> order{};
		size_t orderSize = 0;
		const std::string_view query{s.scopeFilter.data()};
		for (size_t i = 0; i < s.scopeStatCount; ++i)
			if (scopeMatches(s.scopeStats[i].name ? s.scopeStats[i].name : "", query))
				order[orderSize++] = int(i);
		if (!query.empty() && orderSize)
			ImGui::TextDisabled("Showing %zu of %zu scopes", orderSize, s.scopeStatCount);
		if (!orderSize)
			ImGui::TextDisabled("No scopes match the filter.");
		else if (ImGui::BeginTable("scopestats", 5,
							  ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
								  ImGuiTableFlags_Sortable | ImGuiTableFlags_ScrollY,
							  ImVec2(0.f, ui::scaled(200.f, scale))))
		{
			ImGui::TableSetupColumn("Scope", ImGuiTableColumnFlags_WidthStretch, 0.f, 0);
			ImGui::TableSetupColumn("last ms", ImGuiTableColumnFlags_WidthFixed, ui::scaled(60.f, scale), 1);
			ImGui::TableSetupColumn("avg ms", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending, ui::scaled(60.f, scale), 2);
			ImGui::TableSetupColumn("peak ms", ImGuiTableColumnFlags_WidthFixed, ui::scaled(60.f, scale), 3);
			ImGui::TableSetupColumn("frames", ImGuiTableColumnFlags_WidthFixed, ui::scaled(56.f, scale), 4);
			ImGui::TableHeadersRow();

			// Sort a bounded index array per frame (<= kMaxScopeStats rows).
			// Panel-local, not function-static (review §4.8): no process-
			// global state in a UI surface; rebuilding <= 96 indices is
			// negligible next to the sort itself.
			if (ImGuiTableSortSpecs *sortSpecs = ImGui::TableGetSortSpecs())
			{
				if (sortSpecs->SpecsCount > 0)
				{
					const auto col = sortSpecs->Specs[0].ColumnUserID;
					const bool asc = sortSpecs->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
					const auto nameOf = [](const ScopeStats &st) {
						return std::string_view(st.name ? st.name : "");
					};
					std::stable_sort(order.begin(), order.begin() + ptrdiff_t(orderSize),
									 [&](int a, int b) {
										 const ScopeStats &sa = s.scopeStats[size_t(a)];
										 const ScopeStats &sb = s.scopeStats[size_t(b)];
										 // Column 0 is the scope name: sort it
										 // too, honoring the clicked direction
										 // (issue #179 review).
										 if (col == 0)
											 return asc ? nameOf(sa) < nameOf(sb)
														: nameOf(sa) > nameOf(sb);
										 float va = 0.f, vb = 0.f;
										 switch (col)
										 {
										 case 1: va = sa.lastMs; vb = sb.lastMs; break;
										 case 2: va = sa.avgMs; vb = sb.avgMs; break;
										 case 3: va = sa.peakMs; vb = sb.peakMs; break;
										 case 4: va = float(sa.frames); vb = float(sb.frames); break;
										 default: return nameOf(sa) < nameOf(sb);
										 }
										 if (va != vb)
											 return asc ? va < vb : va > vb;
										 return nameOf(sa) < nameOf(sb);
									 });
				}
			}

			for (size_t row = 0; row < orderSize; ++row)
			{
				const int slot = order[row];
				const ScopeStats &st = s.scopeStats[size_t(slot)];
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::PushID(slot);
				if (ImGui::Selectable(st.name ? st.name : "?", s.selectedScopeGraph == slot,
									  ImGuiSelectableFlags_SpanAllColumns))
				{
					s.selectedScopeGraph = (s.selectedScopeGraph == slot) ? -1 : slot;
				}
				ImGui::TableNextColumn();
				const float ms = st.lastMs;
				ImVec4 col = healthColor(false);
				if (ms >= 8.f)
					col = ImVec4(1.f, 0.4f, 0.35f, 1.f);
				else if (ms >= 2.f)
					col = ImVec4(1.f, 0.85f, 0.35f, 1.f);
				ImGui::TextColored(col, "%.2f", ms);
				ImGui::TableNextColumn();
				ImGui::Text("%.2f", st.avgMs);
				ImGui::TableNextColumn();
				ImGui::Text("%.2f", st.peakMs);
				ImGui::TableNextColumn();
				ImGui::Text("%llu", static_cast<unsigned long long>(st.frames));
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
		ImGui::TextDisabled("Click a scope to toggle its history graph.");
		if (s.selectedScopeGraph >= 0 && s.selectedScopeGraph < int(s.scopeStatCount))
		{
			const ScopeStats &st = s.scopeStats[size_t(s.selectedScopeGraph)];
			ImGui::Text("%s — 10 Hz history (ms)", st.name ? st.name : "?");
			plotHistory("##scope_hist", st.history, 0.f, ImVec2(-1.f, ui::scaled(64.f, scale)));
		}

		// Hierarchy (per-frame tree, unchanged)
		if (ImGui::CollapsingHeader("CPU hierarchy (command recording, not GPU execution)"))
		{
			const float denom = frameMs > 1e-4f ? frameMs : 1.f;
			if (ImGui::BeginTable("scopes", 4,
								  ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
								  ImVec2(0.f, ui::scaled(220.f, scale))))
			{
				ImGui::TableSetupColumn("Scope", ImGuiTableColumnFlags_WidthStretch);
				ImGui::TableSetupColumn("ms", ImGuiTableColumnFlags_WidthFixed, ui::scaled(56.f, scale));
				ImGui::TableSetupColumn("%", ImGuiTableColumnFlags_WidthFixed, ui::scaled(48.f, scale));
				ImGui::TableSetupColumn("bar", ImGuiTableColumnFlags_WidthFixed, ui::scaled(100.f, scale));
				ImGui::TableHeadersRow();

				const int count = prof.lastEntryCount();
				const ProfileEntry *entries = prof.lastEntries();
				for (int i = 0; i < count; ++i)
				{
					const ProfileEntry &e = entries[i];
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					if (e.depth > 0)
					{
						ImGui::Dummy(ImVec2(static_cast<float>(e.depth) * ui::scaled(12.f, scale), 0.f));
						ImGui::SameLine(0.f, 0.f);
					}
					ImGui::TextUnformatted(e.name ? e.name : "?");

					ImGui::TableNextColumn();
					const float ms = e.durationMs;
					ImVec4 col(0.55f, 0.9f, 0.55f, 1.f);
					if (ms >= 8.f)
						col = ImVec4(1.f, 0.4f, 0.35f, 1.f);
					else if (ms >= 2.f)
						col = ImVec4(1.f, 0.85f, 0.35f, 1.f);
					ImGui::TextColored(col, "%.2f", ms);

					ImGui::TableNextColumn();
					ImGui::Text("%.0f", 100.f * ms / denom);

					ImGui::TableNextColumn();
					ImGui::ProgressBar(std::clamp(ms / denom, 0.f, 1.f), ImVec2(-1.f, 0.f), "");
				}
				if (count == 0)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextDisabled("No samples yet — wait a frame or enable Capture");
				}
				ImGui::EndTable();
			}
		}
	}

	// --- GPU ---
	ImGui::SeparatorText("GPU frame / passes");
	ImGui::TextDisabled("Global Engine capture. Delayed results can include hidden frames.");
	if (frame.gpu)
	{
		auto &gpu = *frame.gpu;
		bool enabled = gpu.enabled();
		if (ImGui::Checkbox("GPU timestamps", &enabled))
		{
			gpu.setEnabled(enabled);
			syncDebugGpuCapture(s, &gpu, prof.captureEpoch());
		}
		ImGui::TextDisabled("%s", gpu.status());
		const GpuFrameSample &latest = gpu.latest();
		if (s.frame.gpuValid)
		{
			float maxPass = 0.001f;
			for (size_t i = 0; i < kGpuPassCount; ++i)
				if (latest.present[i])
					maxPass = std::max(maxPass, latest.ms[i]);
			for (size_t i = 0; i < kGpuPassCount; ++i)
			{
				if (!latest.present[i])
					continue;
				ImGui::Text("%-12s %8.3f ms", kGpuPassNames[i], latest.ms[i]);
				ImGui::SameLine(220.f);
				ImGui::ProgressBar(latest.ms[i] / maxPass, ImVec2(-1.f, 10.f), "");
			}
			ImGui::TextDisabled("Frame: %.3f ms — pass intervals may overlap; do not sum them.",
								latest.present[size_t(GpuPass::Frame)] ? latest.ms[size_t(GpuPass::Frame)] : 0.f);
		}
		const int n = gpu.historyCount();
		std::array<float, VkGpuProfiler::kHistorySize> ordered;
		const int start = n < VkGpuProfiler::kHistorySize ? 0 : gpu.historyWrite();
		for (int i = 0; i < n; ++i)
			ordered[i] = gpu.history()[(start + i) % VkGpuProfiler::kHistorySize];
		plotHistory("##gpu", ordered.data(), n, 0.f, FLT_MAX, ImVec2(-1.f, ui::scaled(80.f, scale)));
	}

	// --- Worker jobs ---
	ImGui::SeparatorText("Worker CPU (thread pool)");
	ImGui::TextDisabled("Totals can exceed frame time (parallel workers).");
	const int wc = prof.workerSnapshotCount();
	if (wc == 0)
	{
		ImGui::TextDisabled("No worker samples this frame");
	}
	else if (ImGui::BeginTable("workers", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg))
	{
		ImGui::TableSetupColumn("Job");
		ImGui::TableSetupColumn("count");
		ImGui::TableSetupColumn("avg ms");
		ImGui::TableSetupColumn("total ms");
		ImGui::TableHeadersRow();
		const WorkerSnapshot *ws = prof.workerSnapshots();
		for (int i = 0; i < wc; ++i)
		{
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(ws[i].name ? ws[i].name : "?");
			ImGui::TableNextColumn();
			ImGui::Text("%llu", static_cast<unsigned long long>(ws[i].count));
			ImGui::TableNextColumn();
			ImGui::Text("%.2f", ws[i].avgMs);
			ImGui::TableNextColumn();
			ImGui::Text("%.2f", ws[i].totalMs);
		}
		ImGui::EndTable();
	}

	// --- Spikes ---
	const int sc = prof.spikeCount();
	if (sc > 0)
	{
		ImGui::SeparatorText("Spikes (>20 ms)");
		const SpikeRecord *sp = prof.spikes();
		for (int i = sc - 1; i >= 0; --i)
		{
			ImGui::Text("%.1f ms  top: %s (%.1f ms)", sp[i].frameMs,
						sp[i].topScope ? sp[i].topScope : "?", sp[i].topMs);
		}
	}

	// --- Benchmark ---
	ImGui::Separator();
	if (ImGui::Button("Open Benchmark panel"))
		s.panels.benchmark = true;

	ImGui::End();
}

} // namespace debugui
