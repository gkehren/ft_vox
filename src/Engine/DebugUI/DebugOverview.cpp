// Overview dashboard (issue #179): a compact "is the engine healthy?" view.
// Answers in a few seconds what limits the frame, what is backlogged, where
// memory sits, and which sustained warning conditions are active. Renders
// exclusively from debugui::UiState snapshots; heavy sampling behind it is
// throttled to 10 Hz in updateDebugUiState and skipped when closed.

#include <Engine/DebugUI/DebugPanels.hpp>
#include <Engine/UiScale.hpp>
#include <Engine/DeveloperUi.hpp>
#include <Engine/DebugUI/DebugPanelUtil.hpp>

#include <imgui/imgui.h>

namespace debugui
{

void drawOverview(UiState &s, DeveloperUiFrame &frame)
{
	if (!s.panels.overview)
		return;
	const float scale = ui::effectiveScale(frame.uiScale);
	ImGui::SetNextWindowSize(ImVec2(ui::scaled(440.f, scale), ui::scaled(560.f, scale)), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin(ui::windows::kOverview, &s.panels.overview))
	{
		ImGui::End();
		return;
	}

	// --- Health (sustained conditions only) ---
	ImGui::SeparatorText("Health");
	struct HealthRow
	{
		bool active;
		const char *label;
		const char *hint;
	};
	const HealthRow rows[] = {
		{s.health.poolRejects.active(), "Chunk pool rejects (back-pressure)",
		 "Load had to refuse chunks: pool too small for this view distance."},
		{s.health.stagingFailures.active(), "Staging allocation failures",
		 "Upload copies did not fit the frame's staging slice; they retry next frame."},
		{s.health.meshBacklog.active(), "Persistent mesh backlog",
		 "Mesh queue stayed deep: workers cannot keep up or budget too low."},
		{s.health.lightBacklog.active(), "Persistent light-cache backlog",
		 "Entity light-cache queue stayed deep."},
		{s.health.uploadBacklog.active(), "Persistent upload backlog",
		 "Chunks keep staged meshes awaiting GPU copies."},
		{s.health.retiredBacklog.active(), "Large retired-resource backlog",
		 "GPU resources awaiting deferred destruction keep piling up."},
		{s.health.gpuMemoryGrowth.active(), "GPU mesh memory growing",
		 "Live GPU mesh bytes rose steadily: possible arena churn or leak."},
		{s.health.slowFrames.active(), "Sustained slow frames",
		 "1% low frame time above 33 ms (240-frame window)."},
	};
	const bool allSourcesAvailable =
		s.frame.cpuCaptureEnabled && s.cpuFrameTimes.count() > 0 &&
		s.memory.telemetryEnabled && s.streamingAvailable;
	bool anyBad = false;
	for (const HealthRow &r : rows)
		anyBad = anyBad || r.active;
	if (!anyBad)
	{
		if (allSourcesAvailable)
			ImGui::TextUnformatted("No sustained warnings reported.");
		else
			ImGui::TextDisabled("Health checks incomplete (some telemetry sources are unavailable).");
	}
	for (const HealthRow &r : rows)
	{
		if (!r.active)
			continue;
		ImGui::TextColored(healthColor(true), "Warning: %s", r.label);
		ImGui::TextWrapped("%s", r.hint);
	}
	if (!s.frame.cpuCaptureEnabled || !s.cpuFrameTimes.count())
		ImGui::TextDisabled("CPU timing: not sampled.");
	if (!s.memory.telemetryEnabled)
		ImGui::TextDisabled("Memory telemetry: off.");
	if (!s.streamingAvailable)
		ImGui::TextDisabled("Streaming source: unavailable.");

	// Follow an alert without toggling a tile closed, changing capture or resetting the layout.
	if (ImGui::SmallButton("Performance"))
		s.inspect(DetailPanel::Performance);
	ImGui::SameLine();
	if (ImGui::SmallButton("Streaming"))
		s.inspect(DetailPanel::Streaming);
	ImGui::SameLine();
	if (ImGui::SmallButton("Memory"))
		s.inspect(DetailPanel::Memory);

	// --- Frame ---
	ImGui::SeparatorText("Frame");
	const bool hasCpuTiming = s.frame.cpuCaptureEnabled && s.cpuFrameTimes.count() && s.frame.avgMs > 0.f;
	if (s.frame.fps > 0.f)
		ImGui::Text("Presentation: %.1f FPS", s.frame.fps);
	else
		ImGui::TextDisabled("Presentation rate: waiting for frames");
	if (hasCpuTiming)
		ImGui::Text("CPU frame %.2f ms  |  avg %.2f ms  |  1%% low %.2f ms",
			s.frame.cpuFrameMs, s.frame.avgMs, s.frame.onePercentLowMs);
	else
		ImGui::TextDisabled("CPU frame: unavailable");
	// These timings are sampled separately and can straddle the old 0.5 ms
	// threshold repeatedly. Keep the simulation row at a fixed position.
	ImGui::TextDisabled("Simulation delta %.2f ms", s.frame.simulationDtMs);
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Paced delta fed to simulation. It can differ from the measured CPU frame time.");
	if (s.frame.gpuValid)
		ImGui::Text("GPU frame: %.2f ms (delayed Engine capture)", s.frame.gpuFrameMs);
	else
		ImGui::TextDisabled("GPU frame: no timestamps");
	if (s.frame.presentMode && *s.frame.presentMode)
		ImGui::Text("VSync %s (%s)", s.frame.vsync ? "on" : "off", s.frame.presentMode);
	else
		ImGui::Text("VSync %s", s.frame.vsync ? "on" : "off");
	// World identity readouts that lost their old HUD home (issue #184).
	ImGui::TextDisabled("Seed %d   |   viewport %d × %d",
						frame.seed, frame.windowW, frame.windowH);
	ImGui::TextDisabled(s.frame.cpuCaptureEnabled ? "CPU frame history (up to 10 Hz)" : "CPU capture paused");
	plotHistory("##ov_cpu", s.cpuMs, 0.f, ImVec2(-1.f, ui::scaled(56.f, scale)));
	ImGui::TextDisabled("GPU history (up to 10 Hz)");
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Delayed GPU timings can include frames captured while Overview was hidden.");
	plotHistory("##ov_gpu", s.gpuMs, 0.f, ImVec2(-1.f, ui::scaled(56.f, scale)));

	// --- Streaming ---
	ImGui::SeparatorText("Streaming");
	ImGui::Text("Chunks %zu   |   draw list %zu   |   view %d m (near %d m)",
				s.streaming.loadedChunks, s.streaming.drawCount,
				s.streaming.viewDistance, s.streaming.nearRange);
	ImGui::Text("Queues load/gen/mesh/light: %zu / %zu / %zu / %zu",
				s.streaming.pendingLoad, s.streaming.pendingGen,
				s.streaming.pendingMesh, s.streaming.pendingLight);
	ImGui::Text("Upload backlog: %zu chunks   |   deferred releases: %zu",
				s.streaming.uploadBacklog, s.streaming.deferredReleases);
	ImGui::Text("Mobs: %zu active / %zu visible", frame.mobCount, frame.mobVisible);
	ImGui::TextDisabled("Mesh queue depth (10 Hz)");
	plotHistory("##ov_mesh", s.pendingMesh, 0.f, ImVec2(-1.f, ui::scaled(48.f, scale)));

	// --- Memory / resources ---
	ImGui::SeparatorText("Memory");
	if (!s.memory.telemetryEnabled)
	{
		ImGui::TextDisabled("Telemetry disabled (FT_VOX_TELEMETRY=0)");
	}
	else
	{
		const auto &g = s.memory.live.current;
		const uint64_t cpuVoxel = g[telemetry::VoxelBytes] + g[telemetry::ShellBytes];
		const uint64_t cpuMeshPayload = g[telemetry::OpaqueVertexBytes] + g[telemetry::OpaqueIndexBytes] +
										g[telemetry::WaterVertexBytes] + g[telemetry::WaterIndexBytes];
		ImGui::Text("CPU voxel+shell %s   |   mesh payload %s",
					formatBytes(cpuVoxel).c_str(), formatBytes(cpuMeshPayload).c_str());
		ImGui::Text("GPU mesh live %s   |   retired %s (%s bufs)",
					formatBytes(g[telemetry::GpuLiveBytes]).c_str(),
					formatBytes(g[telemetry::RetiredBytes]).c_str(),
					formatCount(g[telemetry::RetiredBuffers]).c_str());
		const uint64_t arenaTotal = s.memory.arenaLiveBytes + s.memory.arenaFreeBytes;
		if (arenaTotal > 0)
		{
			ImGui::ProgressBar(float(s.memory.arenaLiveBytes) / float(arenaTotal),
							   ImVec2(-1.f, 0.f),
							   formatBytes(s.memory.arenaLiveBytes).c_str());
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Mesh arena: %s live of %s reserved (high-water %s)",
								  formatBytes(s.memory.arenaLiveBytes).c_str(),
								  formatBytes(arenaTotal).c_str(),
								  formatBytes(s.memory.arenaHighWaterBytes).c_str());
		}
		if (s.memory.stagingCapacityBytes > 0)
		{
			ImGui::ProgressBar(float(s.memory.stagingUsedBytes) / float(s.memory.stagingCapacityBytes),
							   ImVec2(-1.f, 0.f),
							   formatBytes(s.memory.stagingUsedBytes).c_str());
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Staging ring slice: %s of %s (last completed frame)",
								  formatBytes(s.memory.stagingUsedBytes).c_str(),
								  formatBytes(s.memory.stagingCapacityBytes).c_str());
		}
	}


	ImGui::End();
}

} // namespace debugui
