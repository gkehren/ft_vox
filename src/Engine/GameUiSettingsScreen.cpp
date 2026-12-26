#include <Engine/GameUiCopy.hpp>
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

ScalePolicy prevScale(ScalePolicy current)
{
	if (current.mode == ScaleMode::Auto)
		return {ScaleMode::Fixed, kUserScales[std::size(kUserScales) - 1]};
	for (auto it = std::rbegin(kUserScales); it != std::rend(kUserScales); ++it)
		if (*it < current.value)
			return {ScaleMode::Fixed, *it};
	return {};
}

WindowSize nextSize(WindowSize current)
{
	for (const auto size : kWindowSizes)
		if (size.width > current.width || (size.width == current.width && size.height > current.height))
			return size;
	return kWindowSizes.front();
}

WindowSize prevSize(WindowSize current)
{
	for (auto it = kWindowSizes.rbegin(); it != kWindowSizes.rend(); ++it)
		if (it->width < current.width || (it->width == current.width && it->height < current.height))
			return *it;
	return kWindowSizes.back();
}

int nextSensitivity(int current)
{
	const auto next = std::ranges::upper_bound(kSensitivitySteps, current);
	return next != kSensitivitySteps.end() ? *next : kSensitivitySteps.front();
}

int prevSensitivity(int current)
{
	const auto it = std::ranges::lower_bound(kSensitivitySteps, current);
	return it != kSensitivitySteps.begin() ? *std::prev(it) : kSensitivitySteps.back();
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
	const auto textIn = [&](StackLayout &target, std::string_view label, Label presentation) {
		addScreenLabel(target, label, presentation);
	};
	const auto paragraphIn = [&](StackLayout &target, std::string value) {
		m_settingsLabels.push_back(std::move(value));
		textIn(target, m_settingsLabels.back(), {Paragraph});
	};
	const auto noticeIn = [&](StackLayout &target, std::string_view label, style::Status status) {
		textIn(target, label, {Notice, status});
	};
	const auto addButton = [&](Clip rect, ControlId id, std::string_view label, bool enabled,
		style::ButtonVariant variant, std::string value = {}, std::string_view tooltip = {},
		float toggleVisual = -1.f) {
		std::string_view valueText;
		if (!value.empty())
		{
			m_settingsLabels.push_back(std::move(value));
			valueText = m_settingsLabels.back();
		}
		m_widgets.add({id, rect, label, tooltip, Button{valueText, toggleVisual}, enabled, variant});
	};
	const auto buttonIn = [&](StackLayout &target, ControlId id, std::string_view label, bool enabled = true,
		style::ButtonVariant variant = Secondary, std::string value = {}, std::string_view tooltip = {},
		float toggleVisual = -1.f) {
		addButton(target.next(theme.size.buttonHeight * scale), id, label, enabled, variant,
			std::move(value), tooltip, toggleVisual);
	};

	m_settingsLabels.clear();
	m_displayCountdownBar = {};
	m_settingsColumnDivider = {};
	m_settingsFooterDivider = {};
	m_settingsSensitivityBar = {};
	if (screen == Screen::Controls)
	{
		textIn(column, copy(CopyId::SettingsControlsTitle), {PageTitle});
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
			copy(CopyId::SettingsKeyboardMouse), copy(CopyId::SettingsControlsHint), &m_controlsList});
		buttonIn(column, Back, m_screens.contains(Screen::Settings) ? copy(CopyId::SettingsBackToSettings) : copy(CopyId::SettingsBackToMenu), true, Secondary);
		return;
	}

	const auto &view = m_settingsView;
	const auto effectiveScale = std::to_string(static_cast<int>(playerUiScale() * 100.f)) + "%";
	if (view.display)
	{
		const auto &preview = *view.display;
		textIn(column, copy(CopyId::SettingsDisplayPreview), {PageTitle});
		if (preview.phase == DisplayPhase::Confirming)
		{
			m_settingsLabels.push_back(std::string(preview.canKeep ? "Keep these changes? Reverting in " :
				"Checking display. Reverting in ") + std::to_string(preview.seconds) + " s.");
			noticeIn(column, m_settingsLabels.back(), preview.canKeep ? style::Status::Warning : style::Status::Pending);
			m_displayCountdownBar = column.next(theme.space.md * scale);
		}
		else
			noticeIn(column, preview.phase == DisplayPhase::Applying ? "Applying display preview..." : "Restoring display...",
				style::Status::Pending);
		if (preview.window)
			paragraphIn(column, "Window size  |  Requested " + sizeLabel(*preview.window) + "  |  Current " + sizeLabel(view.window));
		if (preview.scale)
			paragraphIn(column, "UI scale  |  Requested " + scaleLabel(*preview.scale) + "  |  Current " + effectiveScale);

		if (preview.phase == DisplayPhase::Confirming)
		{
			const auto row = column.next(theme.size.buttonHeight * scale);
			const float gap = theme.space.md * scale;
			addButton(gridCell(row, 2, 1, 0, 0, gap), Revert, "Revert changes", true, Secondary);
			addButton(gridCell(row, 2, 1, 1, 0, gap), Keep, "Keep changes", preview.canKeep, Primary);
		}
		else if (preview.phase != DisplayPhase::Restoring)
			buttonIn(column, Revert, "Revert changes");
		return;
	}

	textIn(column, "Settings", {PageTitle});
	if (!view.notice.empty())
		noticeIn(column, view.notice, view.saveFailed ? style::Status::Error :
			view.sessionOnly ? style::Status::Warning : style::Status::Info);
	if (view.saveFailed)
		buttonIn(column, RetrySave, "Retry saving preferences");

	const auto buildDisplay = [&](StackLayout &col) {
		textIn(col, "Display", {Section});
		const bool windowChangePending = m_displayChoice.window && *m_displayChoice.window != view.window;
		buttonIn(col, Resize, "Window size", view.canResize, Secondary,
			windowChangePending ? "Requested " + sizeLabel(*m_displayChoice.window) : sizeLabel(view.window),
			"Click or use Left/Right arrows to step window size.");
		if (windowChangePending)
			paragraphIn(col, "Current window size " + sizeLabel(view.window));
		buttonIn(col, Scale, "UI scale", true, Secondary, scaleLabel(m_displayChoice.scale.value_or(view.scale)),
			"Click or use Left/Right arrows to cycle Auto and fixed scales.");
		if (!view.canResize)
			noticeIn(col, "Restore the window to apply a new size.", style::Status::Info);
		paragraphIn(col, "Current UI scale " + effectiveScale);
		buttonIn(col, Preview, "Preview display changes",
			(view.canResize && windowChangePending) ||
			(m_displayChoice.scale && *m_displayChoice.scale != view.scale), Primary);
	};

	const auto buildGraphicsAndInput = [&](StackLayout &col, bool addGroupGap) {
		textIn(col, "Graphics", {Section});
		buttonIn(col, VSync, "VSync", !view.vsyncOverridden && !view.pendingVSync, Secondary, onOff(view.vsync),
			"Synchronize presentation to the display. Off requires immediate presentation.", m_vsyncVisual);
		buttonIn(col, Fxaa, "Anti-aliasing (FXAA)", !view.fxaaOverridden, Secondary, onOff(view.fxaa),
			"Smooth jagged edges in the rendered scene.", m_fxaaVisual);
		if (view.pendingVSync)
		{
			m_settingsLabels.push_back("Applying VSync " + onOff(*view.pendingVSync) + "...");
			noticeIn(col, m_settingsLabels.back(), style::Status::Pending);
		}
		if (view.vsyncOverridden || view.fxaaOverridden)
			noticeIn(col, view.vsyncOverridden && view.fxaaOverridden ? "VSync and FXAA are set by command-line overrides." :
				view.vsyncOverridden ? "VSync is set by a command-line override." : "FXAA is set by a command-line override.",
				style::Status::Info);
		if (addGroupGap)
			col.next(theme.space.xs * scale);

		textIn(col, "Input", {Section});
		const Clip sensBtn = col.next(theme.size.buttonHeight * scale);
		addButton(sensBtn, Sensitivity, "Mouse sensitivity", true, Secondary, std::to_string(view.sensitivity) + "%",
			"Click or use Left/Right arrows to step mouse sensitivity.");
		// Law of proximity: hug the sensitivity gauge tightly under Mouse sensitivity, then add breathing room before Invert Y.
		const float gaugeSlotH = 7.f * scale;
		const Clip gaugeBand = col.next(gaugeSlotH);
		const float gaugeTop = sensBtn.rect.w + 2.f * scale;
		m_settingsSensitivityBar = {{gaugeBand.rect.x, gaugeTop, gaugeBand.rect.z, gaugeTop + 5.f * scale}};
		buttonIn(col, Invert, "Invert vertical mouse look", true, Secondary, onOff(view.invertY), {}, m_invertYVisual);
	};

	// Non-scrolling two-column studio layout on wide viewports; graceful 1-column fallback on narrow/compact views.
	const float totalW = size(column.bounds()).x;
	const bool twoColumn = totalW >= 580.f * scale;
	if (twoColumn)
	{
		const float colGap = theme.space.xl * scale + theme.space.sm * scale;
		const float colTop = column.cursor();
		const float halfW = (totalW - colGap) * 0.5f;
		const float itemGap = column.spacing();
		StackLayout leftCol({{column.bounds().rect.x, colTop,
			column.bounds().rect.x + halfW, std::numeric_limits<float>::infinity()}}, true, itemGap);
		StackLayout rightCol({{column.bounds().rect.x + halfW + colGap, colTop,
			column.bounds().rect.z, std::numeric_limits<float>::infinity()}}, true, itemGap);
		buildDisplay(leftCol);
		buildGraphicsAndInput(rightCol, true);
		const float leftBottom = std::max(colTop, leftCol.cursor() - itemGap);
		const float rightBottom = std::max(colTop, rightCol.cursor() - itemGap);
		const float gridBottom = std::max(leftBottom, rightBottom);
		column.next(std::max(0.f, gridBottom - colTop));
		const float divW = std::max(1.f, theme.size.borderWidth * scale);
		const float divX = column.bounds().rect.x + halfW + (colGap - divW) * 0.5f;
		m_settingsColumnDivider = {{divX, colTop + 2.f * scale, divX + divW, gridBottom - 2.f * scale}};
		m_settingsFooterDivider = column.next(divW);
		const auto footerRow = column.next(theme.size.buttonHeight * scale);
		const float gap = theme.space.md * scale;
		addButton(gridCell(footerRow, 3, 1, 0, 0, gap), Controls, "Controls reference", true, Secondary);
		addButton(gridCell(footerRow, 3, 1, 1, 0, gap), RestoreDefaults, "Reset to defaults", !view.pendingVSync, DangerOutline);
		addButton(gridCell(footerRow, 3, 1, 2, 0, gap), Back, "Back", true, Quiet);
	}
	else
	{
		buildDisplay(column);
		buildGraphicsAndInput(column, false);
		m_settingsFooterDivider = column.next(std::max(1.f, theme.size.borderWidth * scale));
		const auto row = column.next(theme.size.buttonHeight * scale);
		const float gap = theme.space.md * scale;
		addButton(gridCell(row, 2, 1, 0, 0, gap), Controls, "Controls reference", true, Secondary);
		addButton(gridCell(row, 2, 1, 1, 0, gap), RestoreDefaults, "Reset to defaults", !view.pendingVSync, DangerOutline);
		buttonIn(column, Back, "Back", true, Quiet);
	}
}

bool GameUiSample::stepSettingsControl(ControlId id, int dir)
{
	if (m_screens.top() != Screen::Settings || m_settingsView.display || m_settingsRequest || dir == 0)
		return false;
	const bool forward = dir > 0;
	switch (id)
	{
	case Resize:
		if (!m_settingsView.canResize)
			return false;
		m_displayChoice.window = forward
			? nextSize(m_displayChoice.window.value_or(m_settingsView.window))
			: prevSize(m_displayChoice.window.value_or(m_settingsView.window));
		return true;
	case Scale:
		m_displayChoice.scale = forward
			? nextScale(m_displayChoice.scale.value_or(m_settingsView.scale))
			: prevScale(m_displayChoice.scale.value_or(m_settingsView.scale));
		return true;
	case Sensitivity:
		m_settingsRequest = SetSensitivity{forward
			? nextSensitivity(m_settingsView.sensitivity)
			: prevSensitivity(m_settingsView.sensitivity)};
		return true;
	default: return false;
	}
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
