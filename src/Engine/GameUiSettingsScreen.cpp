#include <Engine/GameUiSample.hpp>
#include <Engine/UiShortcuts.hpp>

#include <utility>

using namespace gameui;

namespace
{
enum SettingsControl : ControlId
{
	Resize = 200, Scale, Preview, VSync, Fxaa, Sensitivity, Invert, Controls, RestoreDefaults,
	Keep, Revert, RetrySave, Back, Bindings
};

std::string sizeLabel(WindowSize size)
{
	if (size.width <= 0 || size.height <= 0)
		return "Unavailable";
	return std::to_string(size.width) + " x " + std::to_string(size.height);
}

std::string scaleLabel(ScalePolicy policy)
{
	return policy.mode == ScaleMode::Auto ? "Auto" :
		std::to_string(static_cast<int>(policy.value * 100.f)) + "%";
}

ScalePolicy nextScale(ScalePolicy current)
{
	if (current.mode == ScaleMode::Auto)
		return {ScaleMode::Fixed, kUserScales[0]};
	for (float scale : kUserScales)
		if (scale > current.value)
			return {ScaleMode::Fixed, scale};
	return {};
}

WindowSize nextSize(WindowSize current)
{
	for (const auto size : kWindowSizes)
		if (size.width > current.width || (size.width == current.width && size.height > current.height))
			return size;
	return kWindowSizes.front();
}

int nextSensitivity(int current)
{
	const auto next = std::ranges::upper_bound(kSensitivitySteps, current);
	return next != kSensitivitySteps.end() ? *next : kSensitivitySteps.front();
}

std::string onOff(bool enabled)
{
	return enabled ? "On" : "Off";
}
} // namespace

void GameUiSample::setSettingsView(SettingsView view)
{
	const auto phase = [](const SettingsView &v) -> std::optional<DisplayPhase> {
		return v.display ? std::optional{v.display->phase} : std::nullopt;
	};
	if (m_screens.top() == Screen::Settings && phase(m_settingsView) != phase(view))
	{
		// Put the safe choice in view after a shrink or a scale increase.
		m_screens.focus(view.display ? ControlId{Revert} : ControlId{Scale});
		if (!view.display)
			m_displayChoice = {};
		invalidateLayout();
	}
	m_settingsView = std::move(view);
}

std::optional<SettingsRequest> GameUiSample::takeSettingsRequest()
{
	return std::exchange(m_settingsRequest, std::nullopt);
}

void GameUiSample::buildSettingsScreen(Screen screen, StackLayout &column)
{
	using enum LabelStyle;
	using enum style::ButtonVariant;
	const auto &theme = style::baseline();
	const float scale = m_screenScale;
	const auto text = [&](std::string_view label, Label presentation) {
		addScreenLabel(column, label, presentation);
	};
	const auto paragraph = [&](std::string value) {
		m_settingsLabels.push_back(std::move(value));
		text(m_settingsLabels.back(), {Paragraph});
	};
	const auto notice = [&](std::string_view label, style::Status status) {
		text(label, {Notice, status});
	};
	const auto addButton = [&](Clip rect, ControlId id, std::string_view label, bool enabled,
		style::ButtonVariant variant, std::string value = {}, std::string_view tooltip = {}) {
		std::string_view valueText;
		if (!value.empty())
		{
			m_settingsLabels.push_back(std::move(value));
			valueText = m_settingsLabels.back();
		}
		m_widgets.add({id, rect, label, tooltip, Button{valueText}, enabled, variant});
	};
	const auto button = [&](ControlId id, std::string_view label, bool enabled = true,
		style::ButtonVariant variant = Secondary, std::string value = {}, std::string_view tooltip = {}) {
		addButton(column.next(theme.size.buttonHeight * scale), id, label, enabled, variant, std::move(value), tooltip);
	};

	m_settingsLabels.clear();
	m_displayCountdownBar = {};
	if (screen == Screen::Controls)
	{
		text("Controls", {PageTitle});
		m_controlsRows.clear();
		m_controlsDetails.clear();
		const auto addBinding = [&](std::string_view keyText, std::string_view actionText) {
			m_controlsRows.push_back(actionText);
			m_controlsDetails.push_back({std::string(keyText), std::nullopt});
		};
		addBinding("WASD", "Move");
		addBinding("Mouse", "Look around");
		addBinding("Space", "Jump or swim up");
		addBinding("Shift", "Sprint or swim down");
		addBinding("LMB / RMB", "Break / place block");
		addBinding("Wheel", "Cycle hotbar slot");
		for (const auto key : {SDLK_1, SDLK_Q, SDLK_E, SDLK_C, SDLK_F1, SDLK_F6, SDLK_F10})
			if (const auto *ref = ui::findShortcut(key))
				addBinding(ref->key, ref->action);
		addBinding("Esc", "Pause or go back");
		addBinding("Tab", "Move UI focus (Shift reverses)");
		addBinding("Enter / Space", "Activate focused control");
		addBinding("F5", "Developer Help");
		addBinding("V", "Debug flight (solo)");
		const float listHeader = style::lineHeight(style::TextRole::Caption) + theme.space.xxs;
		const float available = size(m_widgets.viewport().clip).y / scale - 86.f - listHeader;
		m_controlsList.visibleRows = std::clamp(static_cast<int>(available / theme.size.rowHeight), 1, 13);
		m_controlsList.items = m_controlsRows;
		m_controlsList.details = m_controlsDetails;
		m_controlsList.keycapDetails = true;
		m_controlsList.selection.reconcile(static_cast<int>(m_controlsRows.size()), m_controlsList.visibleRows);
		m_widgets.add({Bindings, column.next(scale * (listHeader + theme.size.rowHeight * m_controlsList.visibleRows)),
			"Keyboard and mouse", "Use Up and Down to browse controls.", &m_controlsList});
		button(Back, m_screens.contains(Screen::Settings) ? "Back to settings" : "Back to game menu", true, Secondary);
		return;
	}

	const auto &view = m_settingsView;
	const auto effectiveScale = std::to_string(static_cast<int>(playerUiScale() * 100.f)) + "%";
	if (view.display)
	{
		const auto &preview = *view.display;
		text("Display preview", {PageTitle});
		if (preview.phase == DisplayPhase::Confirming)
		{
			m_settingsLabels.push_back(std::string(preview.canKeep ? "Keep these changes? Reverting in " :
				"Checking display. Reverting in ") + std::to_string(preview.seconds) + " s.");
			notice(m_settingsLabels.back(), preview.canKeep ? style::Status::Warning : style::Status::Pending);
			m_displayCountdownBar = column.next(theme.space.md * scale);
		}
		else
			notice(preview.phase == DisplayPhase::Applying ? "Applying display preview..." : "Restoring display...",
				style::Status::Pending);
		if (preview.window)
			paragraph("Window size  |  Requested " + sizeLabel(*preview.window) + "  |  Current " + sizeLabel(view.window));
		if (preview.scale)
			paragraph("UI scale  |  Requested " + scaleLabel(*preview.scale) + "  |  Current " + effectiveScale);

		if (preview.phase == DisplayPhase::Confirming)
		{
			const auto row = column.next(theme.size.buttonHeight * scale);
			const float gap = theme.space.md * scale;
			addButton(gridCell(row, 2, 1, 0, 0, gap), Revert, "Revert changes", true, Secondary);
			addButton(gridCell(row, 2, 1, 1, 0, gap), Keep, "Keep changes", preview.canKeep, Primary);
		}
		else if (preview.phase != DisplayPhase::Restoring)
			button(Revert, "Revert changes");
		return;
	}

	text("Settings", {PageTitle});
	if (!view.notice.empty())
		notice(view.notice, view.saveFailed ? style::Status::Error :
			view.sessionOnly ? style::Status::Warning : style::Status::Info);
	if (view.saveFailed)
		button(RetrySave, "Retry saving preferences");

	text("Display", {Section});
	const bool windowChangePending = m_displayChoice.window && *m_displayChoice.window != view.window;
	button(Resize, "Window size", view.canResize, Secondary,
		windowChangePending ? "Requested " + sizeLabel(*m_displayChoice.window) : sizeLabel(view.window));
	if (windowChangePending)
		paragraph("Current window size " + sizeLabel(view.window));
	button(Scale, "UI scale", true, Secondary, scaleLabel(m_displayChoice.scale.value_or(view.scale)),
		"Cycle between Auto and the available fixed scales.");
	if (!view.canResize)
		notice("Restore the window to apply a new size.", style::Status::Info);
	paragraph("Current UI scale " + effectiveScale);
	button(Preview, "Preview display changes",
		(view.canResize && windowChangePending) ||
		(m_displayChoice.scale && *m_displayChoice.scale != view.scale), Primary);

	text("Graphics", {Section});
	button(VSync, "VSync", !view.vsyncOverridden && !view.pendingVSync, Secondary, onOff(view.vsync),
		"Synchronize presentation to the display. Off requires immediate presentation.");
	button(Fxaa, "Anti-aliasing (FXAA)", !view.fxaaOverridden, Secondary, onOff(view.fxaa),
		"Smooth jagged edges in the rendered scene.");
	if (view.pendingVSync)
	{
		m_settingsLabels.push_back("Applying VSync " + onOff(*view.pendingVSync) + "...");
		notice(m_settingsLabels.back(), style::Status::Pending);
	}
	if (view.vsyncOverridden || view.fxaaOverridden)
		notice(view.vsyncOverridden && view.fxaaOverridden ? "VSync and FXAA are set by command-line overrides." :
			view.vsyncOverridden ? "VSync is set by a command-line override." : "FXAA is set by a command-line override.",
			style::Status::Info);

	text("Input", {Section});
	button(Sensitivity, "Mouse sensitivity", true, Secondary, std::to_string(view.sensitivity) + "%",
		"Click to step mouse sensitivity.");
	button(Invert, "Invert vertical mouse look", true, Secondary, onOff(view.invertY));
	const auto row = column.next(theme.size.buttonHeight * scale);
	const float gap = theme.space.md * scale;
	addButton(gridCell(row, 2, 1, 0, 0, gap), Controls, "Controls reference", true, Secondary);
	addButton(gridCell(row, 2, 1, 1, 0, gap), RestoreDefaults, "Reset to defaults", !view.pendingVSync, DangerOutline);
	button(Back, "Back", true, Quiet);
}


bool GameUiSample::activateSettingsControl(ControlId id)
{
	if (m_screens.top() == Screen::Settings && m_settingsRequest)
		return true;
	switch (id)
	{
	case Resize: m_displayChoice.window = nextSize(m_displayChoice.window.value_or(m_settingsView.window)); break;
	case Scale: m_displayChoice.scale = nextScale(m_displayChoice.scale.value_or(m_settingsView.scale)); break;
	case Preview:
	{
		auto request = m_displayChoice;
		if (!m_settingsView.canResize || request.window == m_settingsView.window)
			request.window.reset();
		if (request.scale == m_settingsView.scale)
			request.scale.reset();
		m_settingsRequest = request;
		break;
	}
	case VSync: m_settingsRequest = SetVSync{!m_settingsView.vsync}; break;
	case Fxaa: m_settingsRequest = SetFxaa{!m_settingsView.fxaa}; break;
	case Sensitivity: m_settingsRequest = SetSensitivity{nextSensitivity(m_settingsView.sensitivity)}; break;
	case Invert: m_settingsRequest = SetInvertY{!m_settingsView.invertY}; break;
	case Controls: openScreen(Screen::Controls); break;
	case RestoreDefaults: m_settingsRequest = SettingsAction::Reset; break;
	case Keep: m_settingsRequest = SettingsAction::Keep; break;
	case Revert: m_settingsRequest = SettingsAction::Revert; break;
	case RetrySave: m_settingsRequest = SettingsAction::RetrySave; break;
	case Back: back(); break;
	default: return false;
	}
	return true;
}
