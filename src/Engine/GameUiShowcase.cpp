#include <Engine/GameUiSample.hpp>
#include <Renderer/MinecraftTextures.hpp>

#include <cassert>
#include <charconv>
#include <initializer_list>
#include <limits>
#include <utility>

using namespace gameui;

namespace
{
enum ScreenControl : ControlId
{
	Resume = 1, Showcase, Quit, Return, Confirm, Name, Option, Amount, Choices,
	SecondaryName, EnableSecond, SecondaryAmount, SecondaryChoices, Disabled, Gallery, HudMock, ToggleHud, Worlds, NewWorld, OpenWorld, CreateWorld, WorldList, WorldName, WorldSeed, RandomizeSeed,
	Save, Leave, ConfirmLeave, Multiplayer, Settings, Retry, CancelFailure, ForceStop, ConfirmForceStop, FailedQuit, Refresh, ControlsReference
};
constexpr std::array<std::string_view, 8> kBiomes{
	"Grassland", "Forest", "Desert", "Tundra", "Swamp", "Savanna", "Taiga", "Ocean"};
constexpr std::array<std::string_view, 6> kMaterials{
	"Stone", "Sand", "Dirt", "Snow", "Gravel", "Clay"};
constexpr int kDiagnosticLines = 3;

NavKey navKey(SDL_Keycode code)
{
	switch (code)
	{
	case SDLK_TAB: return NavKey::Tab;
	case SDLK_RETURN:
	case SDLK_KP_ENTER: return NavKey::Enter;
	case SDLK_SPACE: return NavKey::Space;
	case SDLK_LEFT: return NavKey::Left;
	case SDLK_RIGHT: return NavKey::Right;
	case SDLK_UP: return NavKey::Up;
	case SDLK_DOWN: return NavKey::Down;
	case SDLK_HOME: return NavKey::Home;
	case SDLK_END: return NavKey::End;
	case SDLK_BACKSPACE: return NavKey::Backspace;
	case SDLK_DELETE: return NavKey::Delete;
	case SDLK_A: return NavKey::A;
	case SDLK_C: return NavKey::C;
	case SDLK_V: return NavKey::V;
	case SDLK_X: return NavKey::X;
	default: return NavKey::Other;
	}
}
} // namespace

void GameUiSample::invalidateLayout()
{
	if (m_galleryPreviousScale && m_screens.top() != Screen::Gallery)
	{
		m_scale.setPolicy(*m_galleryPreviousScale);
		m_galleryPreviousScale.reset();
	}
	// Geometry only (issue #302 F16): a scale or resolution change rebuilds the
	// layout but keeps focus, selection, notifications, field values and the
	// scroll offset. Screen entry is detected separately by m_screenRevision and
	// is the only place that resets presentation state or cancels composition.
	cancelPointerPress();
	m_buttonHover.reset();
	m_layoutRevision = UINT64_MAX;
}

void GameUiSample::resetScreens(Screen root)
{
	setInventoryView({});
	resetInventoryFeedback();
	cancelInventoryGesture();
	m_screens.reset(root);
	invalidateLayout();
	m_sessionRequest.reset();
	m_settingsRequest.reset();
	m_displayChoice = {};
	m_multiplayerRequest.reset();
	m_multiplayerConfirm.reset();
	m_mpError.clear();
	m_mpErrorOnHost = false;
	// The explicit administration target and the clipboard note belong to the
	// multiplayer visit being left (corrections F01/F08).
	m_mpAdminTarget = {};
	m_mpClipboard.reset();
	m_sessionStatus.clear();
	m_worldName = {};
	m_worldSeed = {};
	m_worldList.selection = {};
	m_revealWorldSelection = false;
	m_field = {};
	m_secondaryField = {};
	m_list.selection = {};
	m_secondaryList.selection = {};
}

void GameUiSample::openPause()
{
	if (m_screens.top() == Screen::Hud && m_screens.push(Screen::Pause))
		invalidateLayout();
}

void GameUiSample::back()
{
	if (holdingForSession())
		return;
	if (m_screens.top() == Screen::Settings && m_settingsView.display)
	{
		m_settingsRequest = SettingsAction::Revert;
		return;
	}
	if (m_screens.top() == Screen::Settings)
		m_displayChoice = {};
	if (m_screens.top() == Screen::SessionError)
	{
		m_sessionRequest = SessionRequest{SessionAction::Cancel, {}, {}};
		return;
	}
	if (m_screens.top() == Screen::MultiplayerConfirm)
		m_multiplayerConfirm.reset();
	if (m_screens.top() == Screen::Inventory)
	{
		setInventoryView({});
		resetInventoryFeedback();
		cancelInventoryGesture();
	}
	if (m_screens.back())
		invalidateLayout();
}

void GameUiSample::closePause()
{
	while (m_screens.contains(Screen::Pause) && m_screens.back())
		invalidateLayout();
}

void GameUiSample::setInventoryOpen(bool open)
{
	if (open && m_screens.top() == Screen::Hud)
	{
		m_screens.push(Screen::Inventory);
		invalidateLayout();
	}
	else if (!open && m_screens.top() == Screen::Inventory)
		back();
}

void GameUiSample::buildScreen(Clip scene, float scale)
{
	const bool entered = m_screenRevision != m_screens.revision();
	const bool rebuilt = m_layoutRevision != m_screens.revision();
	const float offset = entered ? 0.f : m_widgets.viewport().offset;
	if (entered)
	{
		m_screenRevision = m_screens.revision();
		m_widgets.cancelEditing();
		m_buttonHover.reset();
	}
	else if (rebuilt)
		m_widgets.cancelPress();
	const auto screen = m_screens.top();
	m_screenScale = scale;
	const auto previousPanel = m_panel;
	const auto pressed = m_widgets.pressedBounds();
	auto focus = m_screens.focus();
	const auto previousFocus = m_widgets.controlBounds(focus);
	m_sessionPage = {};
	if (!buildSessionScreen(screen, scene, offset))
		buildAuxiliaryScreen(screen, scene, offset);
	const bool moved = previousPanel != m_panel;
	const bool pressMoved = moved || pressed != m_widgets.pressedBounds();
	const auto focused = m_widgets.controlBounds(focus);
	// Compare the same control on either side of layout. Wheel scrolling has
	// already updated the old viewport, so a steady layout does not snap back.
	const bool displaced = focused != previousFocus &&
		focused.intersect(m_widgets.viewport().clip) != focused;
	m_widgets.focus(focus, focus, entered || rebuilt || moved || displaced);
	if (entered && !focus)
		if (const auto *initial = m_widgets.step(0, false))
			m_widgets.focus(focus, initial->id, true);
	if (pressMoved || pressed != m_widgets.pressedBounds())
		m_widgets.cancelPress();
	m_screens.focus(focus);
	m_layoutRevision = m_screens.revision();
}

void GameUiSample::buildAuxiliaryScreen(Screen screen, Clip scene, float offset)
{
	const float scale = m_screenScale;
	const bool settings = screen == Screen::Settings || screen == Screen::Controls;
	const bool multiplayer = multiplayerScreen(screen);
	if (settings || multiplayer)
	{
		const auto &theme = style::baseline();
		const Clip bounds = inset(scene, theme.space.md);
		const bool compact = size(bounds).y < 300.f * scale;
		const float padding = (compact ? theme.space.lg : theme.space.xl) * scale;
		const float gap = (compact ? theme.space.xs : theme.space.sm) * scale;
		const bool dialog = screen == Screen::MultiplayerConfirm || (settings && m_settingsView.display);
		const bool wideAux = !dialog && !compact && size(bounds).x >= 680.f * scale &&
			(screen == Screen::Settings || screen == Screen::JoinServer ||
			screen == Screen::HostServer || screen == Screen::HostOptions ||
			screen == Screen::MultiplayerAdmin);
		const float width = std::min(size(bounds).x, (dialog ? 460.f : (wideAux ? 760.f : 552.f)) * scale);
		const Clip body = inset(anchor(bounds, {width, size(bounds).y}, {0.5f, 0.5f}), padding);
		constexpr float unmeasured = std::numeric_limits<float>::infinity();
		m_widgets.reset(body, unmeasured, offset);
		StackLayout column(rectangle(glm::vec2(body.rect), {size(body).x, unmeasured}), true, gap);
		if (settings)
			buildSettingsScreen(screen, column);
		else
			buildMultiplayerScreen(screen, column);
		const auto widgets = m_widgets.widgets();
		float height = 0.f;
		for (const auto &widget : widgets)
			height = std::max(height, widget.bounds.rect.w - body.rect.y);
		m_panel = anchor(bounds, {width, height + 2.f * padding}, {0.5f, 0.5f});
		const Clip nextClip = inset(m_panel, padding);
		const glm::vec2 shift = glm::vec2(nextClip.rect) - glm::vec2(body.rect);
		for (Clip *aux : {&m_displayCountdownBar, &m_settingsColumnDivider,
			&m_settingsFooterDivider, &m_settingsSensitivityBar})
			if (!aux->empty())
				aux->rect += glm::vec4(shift, shift);
		m_widgets.placeViewport(nextClip, height);
		return;
	}
	constexpr float height = 364.f;
	m_panel = anchor(inset(scene, 8.f), {640.f * scale, height * scale}, {0.5f, 0.5f});
	const auto body = inset(m_panel, 14.f * scale);
	const float contentHeight = (height - 28.f) * scale;
	m_widgets.reset(body, contentHeight, offset);
	StackLayout column(rectangle(glm::vec2(body.rect), {size(body).x, contentHeight}), true, 6.f * scale);
	const auto add = [&](ControlId id, Control control, float h, std::string_view title) {
		m_widgets.add({id, column.next(h * scale), title, {}, control});
	};
	if (screen == Screen::Showcase)
	{
		m_list.items = kBiomes;
		m_secondaryList.items = kMaterials;
		add(0, Label{}, 22.f, "Widget showcase");
		const auto controls = column.next(210.f * scale);
		StackLayout left(gridCell(controls, 2, 1, 0, 0, 8.f * scale), true, 6.f * scale);
		StackLayout right(gridCell(controls, 2, 1, 1, 0, 8.f * scale), true, 6.f * scale);
		m_widgets.add({Name, left.next(36.f * scale), "Name", "Use Tab to advance or Ctrl+C / V for the clipboard.", &m_field});
		m_widgets.add({Option, left.next(28.f * scale), "Preview option", {}, &m_feature});
		m_widgets.add({Amount, left.next(32.f * scale), "Preview level", {}, &m_slider});
		m_widgets.add({Choices, left.next(96.f * scale), "Biome preview", "Scroll or use the Up and Down keys.", &m_list});
		m_widgets.add({SecondaryName, right.next(36.f * scale), "Secondary name", {}, &m_secondaryField, m_enableSecond.value});
		m_widgets.add({EnableSecond, right.next(28.f * scale), "Enable secondary name", {}, &m_enableSecond});
		m_widgets.add({SecondaryAmount, right.next(32.f * scale), "Secondary level", {}, &m_secondarySlider});
		m_widgets.add({SecondaryChoices, right.next(96.f * scale), "Material preview", {}, &m_secondaryList});
		const auto row = column.next(30.f * scale);
		m_widgets.add({Return, gridCell(row, 2, 1, 0, 0, 6.f * scale), "Back", {}, Button{}});
		m_widgets.add({Disabled, gridCell(row, 2, 1, 1, 0, 6.f * scale),
			"Unavailable", "Example of a disabled control.", Button{}, false});
	}
}

void GameUiSample::addScreenLabel(StackLayout &column, std::string_view text, Label label)
{
	if (text.empty())
		return;
	const auto paint = surface(m_widgets.viewport().clip);
	const auto &theme = paint.theme();
	using enum LabelStyle;
	float height;
	if (label.presentation == Paragraph || label.presentation == Notice)
	{
		const float pitch = paint.wrappedLineHeight(style::TextRole::Body);
		const float colWidth = size(column.bounds()).x > 0.f ? size(column.bounds()).x : size(paint.clip()).x;
		auto measure = rectangle({}, {colWidth, pitch * float(kMaxWrappedLines)});
		if (label.presentation == Notice)
			measure = paint.noticeTextBounds(measure);
		const auto block = paint.layoutTextBlock(measure, text, style::TextRole::Body, kMaxWrappedLines, true);
		height = paint.px(style::lineHeight(style::TextRole::Body)) + float(std::max(0, block.page.count - 1)) * pitch;
	}
	else
	{
		const auto role = label.presentation == PageTitle ? style::TextRole::Title : style::TextRole::Heading;
		height = paint.px(style::lineHeight(role) + theme.space.xs + theme.size.borderWidth);
	}
	m_widgets.add({0, column.next(height), text, {}, label});
}

void GameUiSample::paintScreen(PointerPresentation pointer)
{
	if (!windowInteractive())
		pointer.position = {-1.f, -1.f};
	const auto &theme = style::baseline();
	auto paint = surface(m_draws.bounds());
	const auto topScreen = m_screens.top();
	if (topScreen == Screen::MainMenu)
		paint.backdrop(m_draws.bounds(), style::withAlpha(theme.palette.scrim, 0.34f));
	else if (m_screens.suppressDeveloper())
		paint.backdrop(m_draws.bounds(), theme.palette.scrim);
	else
		paint.backdrop(m_draws.bounds(), style::withAlpha(theme.palette.scrim, 0.44f));
	if (!m_sessionPage.confirmation)
		paint.card(m_panel);
	if (!m_sessionPage.title.text.empty())
		paintSessionScreen();
	const auto screen = topScreen;
	const auto &viewport = m_widgets.viewport();
	if (screen == Screen::Settings && m_settingsView.display &&
		m_settingsView.display->phase == DisplayPhase::Confirming && !m_displayCountdownBar.empty())
	{
		const float frac = std::clamp(float(m_settingsView.display->seconds) / 15.f, 0.f, 1.f);
		surface(viewport.clip).progress(viewport.place(m_displayCountdownBar), frac, false, 0.f);
	}
	if ((screen == Screen::Settings && !m_settingsView.display) || multiplayerScreen(screen))
	{
		auto bodyPaint = surface(viewport.clip);
		const auto &p = theme.palette;
		if (!m_settingsColumnDivider.empty())
			bodyPaint.fill(viewport.place(m_settingsColumnDivider), style::withAlpha(p.divider, 0.78f), 0.f);
		if (!m_settingsFooterDivider.empty())
			bodyPaint.fill(viewport.place(m_settingsFooterDivider), style::withAlpha(p.divider, 0.85f), 0.f);
		if (screen == Screen::Settings && !m_settingsSensitivityBar.empty())
		{
			const Clip bar = viewport.place(m_settingsSensitivityBar);
			const auto it = std::ranges::lower_bound(kSensitivitySteps, m_settingsView.sensitivity);
			float targetFrac = 0.f;
			if (kSensitivitySteps.size() > 1)
			{
				const size_t idx = static_cast<size_t>(std::distance(kSensitivitySteps.begin(), it));
				if (it != kSensitivitySteps.end() && *it == m_settingsView.sensitivity)
					targetFrac = float(idx) / float(kSensitivitySteps.size() - 1);
				else
					targetFrac = std::clamp(float(m_settingsView.sensitivity - kSensitivitySteps.front()) /
						float(kSensitivitySteps.back() - kSensitivitySteps.front()), 0.f, 1.f);
			}
			if (m_sensitivityVisualFrac < 0.f || m_motion == style::Motion::Instant)
				m_sensitivityVisualFrac = targetFrac;
			else
			{
				const float alpha = 1.f - std::exp(-m_presentationStep * 20.f);
				m_sensitivityVisualFrac += (targetFrac - m_sensitivityVisualFrac) * alpha;
				if (std::abs(targetFrac - m_sensitivityVisualFrac) < 0.003f)
					m_sensitivityVisualFrac = targetFrac;
			}
			const float r = std::min(bodyPaint.px(theme.size.radiusSmall), size(bar).y * 0.5f);
			bodyPaint.box(bar, p.surfaceSunken, p.surfaceSunken, p.divider,
				bodyPaint.px(theme.size.borderWidth), r, -0.55f);
			const Clip fill = progressFill(bar, std::max(0.04f, m_sensitivityVisualFrac));
			if (!fill.empty())
				bodyPaint.box(fill, p.accent, p.accent, {}, 0.f, r, 0.35f);
		}
	}
	const float visibleHeight = size(viewport.clip).y;
	if ((screen == Screen::Settings || screen == Screen::Controls || multiplayerScreen(screen) ||
		!m_sessionPage.title.text.empty()) && !m_sessionPage.confirmation &&
		visibleHeight > 0.f && viewport.contentHeight > visibleHeight + 0.01f)
	{
		const float width = std::max(3.f, paint.px(3.f));
		const float x = viewport.clip.rect.z + paint.px(theme.space.xs);
		const float travel = viewport.contentHeight - visibleHeight;
		const float thumb = std::min(visibleHeight, std::max(paint.px(theme.space.lg),
			visibleHeight * visibleHeight / viewport.contentHeight));
		const float top = viewport.clip.rect.y + (visibleHeight - thumb) * viewport.offset / travel;
		paint.fill(rectangle({x, viewport.clip.rect.y}, {width, visibleHeight}),
			style::withAlpha(theme.palette.divider, 0.65f), width * 0.5f);
		paint.fill(rectangle({x, top}, {width, thumb}), theme.palette.border, width * 0.5f);
	}
	const float feedback = m_buttonHover.advance(m_widgets.hoveredButton(pointer), m_presentationStep, m_motion);
	m_widgets.paint(m_draws, font(), m_screenScale, m_screens.focus(), pointer, theme, m_atlasLayers,
		m_fontScale, feedback);
}

GameUiSample::InputResult GameUiSample::applyWidgetEvent(WidgetEvent event)
{
	if (m_sdlEditor && m_sdlEditor == m_widgets.editor(event.id) && event.id == m_screens.focus())
	{
		switch (event.action)
		{
		case WidgetAction::Copy:
		case WidgetAction::Cut:
		{
			const bool cut = event.action == WidgetAction::Cut;
			const auto selected = m_sdlEditor->selection();
			event = !selected.empty() && SDL_SetClipboardText(std::string(selected).c_str()) && cut
				? m_widgets.completeCut(event.id) : WidgetEvent{};
			break;
		}
		case WidgetAction::Paste:
		{
			const auto target = event.id;
			event = {};
			if (char *clipboard = SDL_GetClipboardText())
			{
				event = m_widgets.commitText(target, clipboard);
				SDL_free(clipboard);
			}
			break;
		}
		default: break;
		}
	}
	if (event.action == WidgetAction::Activate)
	{
		if (m_screens.top() == Screen::Gallery)
			return applyGalleryActivate(event.id);
		if (activateSettingsControl(event.id) || activateMultiplayerControl(event.id) || activateSessionControl(event.id))
			return InputResult::Consumed;
		switch (event.id)
		{
		case Resume:
		case Return: back(); break;
		case Showcase: m_screens.push(Screen::Showcase); invalidateLayout(); break;
		case Gallery: m_screens.push(Screen::Gallery); invalidateLayout(); break;
		case HudMock: m_screens.push(Screen::HudMock); invalidateLayout(); break;
		case ToggleHud: m_hudVisible = !m_hudVisible; break;
		case Quit: m_screens.push(Screen::ConfirmExit); invalidateLayout(); break;
		case Confirm: return InputResult::Exit;
		default: break;
		}
	}
	if (event.action == WidgetAction::Change)
		changeMultiplayerControl(event.id);
	if (event.action == WidgetAction::Change && event.id == EnableSecond)
	{
		auto focus = m_screens.focus();
		m_widgets.setEnabled(SecondaryName, m_enableSecond.value, focus);
		m_screens.focus(focus);
	}
	return InputResult::Consumed;
}

void GameUiSample::updateTextInput(SDL_Window *window, bool interactive)
{
	auto *field = interactive && m_screens.nativeScreen() && m_screens.top() != Screen::Inventory &&
		m_screenRevision == m_screens.revision()
		? m_widgets.editor(m_screens.focus()) : nullptr;
	// Keep the existing IME session across resize and display/DPI changes.
	// The next layout publishes a fresh anchor in window coordinates.
	if (field && m_layoutRevision != m_screens.revision())
	{
		if (field == m_sdlEditor)
			return;
		field = nullptr;
	}
	const auto geometry = field
		? m_widgets.editorGeometry(m_screens.focus(), font(), m_screenScale, m_fontScale)
		: TextGeometry{};
	if (geometry.clip.empty())
		field = nullptr;
	if (m_sdlEditor && m_sdlEditor != field)
	{
		m_sdlEditor->cancelComposition();
		SDL_ClearComposition(window);
		SDL_StopTextInput(window);
		m_sdlEditor = nullptr;
	}
	if (!field)
		return;
	const auto &clip = geometry.clip.rect;
	const int left = int(std::floor(clip.x));
	const int top = int(std::floor(std::clamp(geometry.origin.y, clip.y, clip.w)));
	// The input area is the editor's own content rect and line: no hardcoded
	// line height can drift away from the painted caret (issue #302 F01).
	const SDL_Rect area{left, top, std::max(1, int(std::ceil(clip.z)) - left),
		std::max(1, int(std::ceil(std::min(clip.w, geometry.origin.y + geometry.lineHeight))) - top)};
	SDL_SetTextInputArea(window, &area, int(std::lround(geometry.caretX)) - left);
	if (SDL_TextInputActive(window) || SDL_StartTextInput(window))
		m_sdlEditor = field;
}

bool GameUiSample::yieldTextInput(SDL_Window *window)
{
	if (!m_sdlEditor)
		return false;
	auto focus = m_screens.focus();
	m_widgets.focus(focus, 0, false);
	m_screens.focus(focus);
	updateTextInput(window, false);
	return true;
}

bool GameUiSample::canFocusWidget(float x, float y) const
{
	if (m_screens.top() == Screen::Inventory)
		return m_layoutRevision == m_screens.revision() && inventoryControlAt({x, y}) != 0;
	return m_layoutRevision == m_screens.revision() && m_widgets.focusableAt({x, y});
}

GameUiSample::InputResult GameUiSample::handleScreenEvent(SDL_Window *window, const SDL_Event &event)
{
	const bool textEvent = event.type == SDL_EVENT_TEXT_INPUT || event.type == SDL_EVENT_TEXT_EDITING;
	if (m_layoutRevision != m_screens.revision() && (!textEvent || m_screenRevision != m_screens.revision()))
		return InputResult::Consumed;
	auto focus = m_screens.focus();
	WidgetEvent result;
	switch (event.type)
	{
	case SDL_EVENT_TEXT_INPUT:
		if (m_sdlEditor && m_sdlEditor == m_widgets.editor(focus) && event.text.text)
			result = m_widgets.commitText(focus, event.text.text);
		break;
	case SDL_EVENT_TEXT_EDITING:
		if (m_sdlEditor && m_sdlEditor == m_widgets.editor(focus))
			m_sdlEditor->preedit(event.edit.text ? event.edit.text : "", event.edit.start, event.edit.length);
		break;
	case SDL_EVENT_MOUSE_BUTTON_DOWN:
		if (event.button.button == SDL_BUTTON_LEFT)
		{
			const glm::vec2 point{event.button.x, event.button.y};
			const auto *target = m_widgets.at(point);
			if (target && target->id == focus && m_sdlEditor && m_sdlEditor == m_widgets.editor(focus))
				SDL_ClearComposition(window);
			result = m_widgets.press(point, focus, font(), m_screenScale,
				(SDL_GetModState() & SDL_KMOD_SHIFT) != 0, m_fontScale, style::baseline());
		}
		break;
	case SDL_EVENT_MOUSE_MOTION:
		result = m_widgets.drag({event.motion.x, event.motion.y}, m_screenScale,
			style::baseline());
		break;
	case SDL_EVENT_MOUSE_BUTTON_UP:
		if (event.button.button == SDL_BUTTON_LEFT)
		{
			const glm::vec2 point{event.button.x, event.button.y};
			const int prevSelected = m_worldList.selection.selected;
			const bool onWorldList = m_screens.top() == Screen::Worlds &&
				m_widgets.at(point) == m_widgets.find(WorldList);
			result = m_widgets.release(point, m_screenScale, style::baseline());
			if (onWorldList && result.action == WidgetAction::None &&
				m_worldList.selection.selected >= 0 && m_worldList.selection.selected == prevSelected)
			{
				const auto now = std::chrono::steady_clock::now();
				if (m_lastWorldClickIndex == prevSelected && m_lastWorldClickTime &&
					std::chrono::duration<float>(now - *m_lastWorldClickTime).count() <= 0.40f)
				{
					m_lastWorldClickIndex = -1;
					m_lastWorldClickTime.reset();
					if (const auto selected = selectedWorldName(); !selected.empty())
						result = {OpenWorld, WidgetAction::Activate};
				}
				else
				{
					m_lastWorldClickIndex = prevSelected;
					m_lastWorldClickTime = now;
				}
			}
			else if (onWorldList && result.id == WorldList && result.action == WidgetAction::Change)
			{
				m_lastWorldClickIndex = m_worldList.selection.selected;
				m_lastWorldClickTime = std::chrono::steady_clock::now();
			}
		}
		break;
	case SDL_EVENT_MOUSE_WHEEL:
	{
		const int first = m_worldList.selection.first;
		m_widgets.scroll({event.wheel.mouse_x, event.wheel.mouse_y},
			event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -event.wheel.y : event.wheel.y, m_screenScale, focus);
		if (m_screens.top() == Screen::Worlds && m_worldList.selection.first != first)
			m_revealWorldSelection = false;
		break;
	}
	case SDL_EVENT_KEY_DOWN:
	{
		const auto key = navKey(event.key.key);
		const bool shortcut = (event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
		// OS-managed preedit may be active with no local composition string.
		if (cancelsComposition(key, shortcut) && m_sdlEditor && m_sdlEditor == m_widgets.editor(focus))
			SDL_ClearComposition(window);
		if (!shortcut && (key == NavKey::Left || key == NavKey::Right) &&
			stepSettingsControl(focus, key == NavKey::Left ? -1 : 1))
			return InputResult::Consumed;
		result = m_widgets.key(focus, key, (event.key.mod & SDL_KMOD_SHIFT) != 0, shortcut, event.key.repeat);
		break;
	}
	default: break;
	}
	m_screens.focus(focus);
	if (m_screens.top() == Screen::Worlds && result.id == WorldList && result.action == WidgetAction::Change)
	{
		m_revealWorldSelection = true;
		m_widgets.cancelPress();
	}
	return applyWidgetEvent(result);
}

void GameUiSample::setWorldCatalog(WorldCatalog catalog)
{
	m_worldCatalog = std::move(catalog);
	m_worldNames.clear();
	m_worldDetails.clear();
	if (m_worldCatalog.state == WorldCatalog::State::Ready)
	{
		for (size_t i = 0; i < m_worldCatalog.names.size(); ++i)
		{
			m_worldNames.emplace_back(m_worldCatalog.names[i]);
			if (i < m_worldCatalog.details.size() && m_worldCatalog.details[i].hasSeed)
				m_worldDetails.push_back({"Seed " + std::to_string(m_worldCatalog.details[i].seed), std::nullopt});
			else
				m_worldDetails.push_back({});
		}
	}
	m_worldList.items = m_worldNames;
	m_worldList.details = m_worldDetails;
	m_worldList.selection = {};
	m_worldSummary = {};
	m_revealWorldSelection = false;
	invalidateLayout();
}

std::string_view GameUiSample::selectedWorldName() const
{
	const auto index = size_t(m_worldList.selection.selected);
	return m_worldCatalog.state == WorldCatalog::State::Ready && index < m_worldNames.size()
		? m_worldNames[index] : std::string_view{};
}

void GameUiSample::setSessionStatus(std::string message, bool retry, bool force, bool failedQuit,
	std::optional<SessionAction> failure)
{
	if (m_sessionStatus == message && m_retrySession == retry && m_forceStop == force &&
		m_failedQuit == failedQuit && m_failedSessionAction == failure)
		return;
	m_sessionStatus = std::move(message);
	m_retrySession = retry;
	m_forceStop = force;
	m_failedQuit = failedQuit;
	m_failedSessionAction = failure;
	invalidateLayout();
}

void GameUiSample::setSessionContext(bool remote, bool persistent, bool hosted)
{
	if (remote != m_remoteSession || persistent != m_persistentSession || hosted != m_hostedSession)
		invalidateLayout();
	m_remoteSession = remote;
	m_persistentSession = persistent;
	m_hostedSession = hosted;
}

std::optional<SessionRequest> GameUiSample::takeSessionRequest()
{
	return std::exchange(m_sessionRequest, std::nullopt);
}

bool GameUiSample::holdingForSession() const
{
	return m_screens.top() == Screen::Loading;
}

bool GameUiSample::buildSessionScreen(Screen screen, Clip scene, float offset)
{
	using enum style::ButtonVariant;
	using enum style::TextRole;
	const float scale = m_screenScale;
	const auto &theme = style::baseline();
	const auto bounds = inset(scene, theme.space.md);
	const auto paint = surface(bounds);
	const auto px = [&](float value) { return paint.px(value); };
	const bool compact = size(bounds).y < px(300.f);
	const float padding = px(compact ? theme.space.lg : theme.space.xl);
	const float gap = px(compact ? theme.space.xs : theme.space.md);
	const float buttonHeight = px(theme.size.buttonHeight);
	const float dividerHeight = px(theme.size.borderWidth);

	float preferredWidth;
	switch (screen)
	{
	case Screen::MainMenu: preferredWidth = compact ? 376.f : 348.f; break;
	case Screen::CreateWorld: preferredWidth = 464.f; break;
	case Screen::Pause: preferredWidth = 460.f; break;
	case Screen::Worlds: preferredWidth = 520.f; break;
	case Screen::SessionError: preferredWidth = 480.f; break;
	case Screen::Loading: case Screen::ConfirmLeave: case Screen::ConfirmExit:
	case Screen::ConfirmForceStop: preferredWidth = 448.f; break;
	default: return false;
	}
	const float width = std::min(size(bounds).x, px(preferredWidth));
	const float bodyWidth = std::max(0.f, width - 2.f * padding);
	const bool stackPairs = bodyWidth < px(318.f);
	const auto textHeight = [&](std::string_view text, style::TextRole role, int maxLines) {
		const float advance = paint.wrappedLineHeight(role);
		const Clip measure = rectangle({}, {bodyWidth, advance * float(maxLines)});
		const int lines = paint.layoutTextBlock(measure, text, role, maxLines, true).page.count;
		return lines ? px(style::lineHeight(role)) + float(lines - 1) * advance : 0.f;
	};

	const auto confirmation = [&](std::string_view title, std::string_view detail, ControlId id,
		std::string_view cancel, std::string_view confirm) {
		// Match the shared confirmation's card padding and reserve up to three
		// body lines so the consequence stays above the two real buttons.
		const float modalWidth = std::max(0.f, width - 2.f * px(theme.space.xl));
		const auto measure = rectangle({}, {modalWidth, 3.f * paint.wrappedLineHeight(Body)});
		const int lines = paint.layoutTextBlock(measure, detail, Body, 3, true).page.count;
		const float detailHeight = px(style::lineHeight(Body)) +
			float(std::max(0, lines - 1)) * paint.wrappedLineHeight(Body);
		const float height = px(2.f * theme.space.xl + style::lineHeight(Heading) + 2.f * theme.space.md) +
			detailHeight + buttonHeight;
		const auto layout = confirmationLayout(bounds, {width, height}, true, theme, scale);
		m_sessionPage.confirmation = layout;
		m_sessionPage.title.text = title;
		m_sessionPage.detail.text = detail;
		m_panel = layout.panel;
		const auto content = paint.cardContent(m_panel);
		m_widgets.reset(content, size(content).y, 0.f);
		// Cancel first preserves the safe initial focus and Tab order.
		m_widgets.add({Return, layout.cancel, cancel, {}, Button{}});
		m_widgets.add({id, layout.confirm, confirm, {}, Button{}, true, Danger});
	};
	if (screen == Screen::ConfirmExit)
	{
		confirmation("Exit to desktop?", m_hostedSession
			? (m_persistentSession ? "Your world will be saved and the hosted server will save and stop."
				: "The hosted server will save and stop before the game closes.")
			: (m_remoteSession ? "You will disconnect from the server and close the game."
				: (m_persistentSession ? "Your world will be saved before the game closes." : (m_screens.contains(Screen::Pause) ? "This temporary world will be discarded when you exit."
					: "The game window will close."))),
			Confirm, "Cancel", "Exit");
		return true;
	}
	if (screen == Screen::ConfirmLeave)
	{
		confirmation(m_remoteSession ? "Leave this server?" : "Return to the main menu?",
			m_remoteSession ? (m_hostedSession ? "You will disconnect. The hosted server will keep running."
				: "You will disconnect. The server will keep running.")
				: (m_persistentSession ? "Your world will be saved before you return to the main menu."
					: "This temporary world will be discarded."),
			ConfirmLeave, "Cancel", m_persistentSession ? "Save and leave" : "Leave");
		return true;
	}
	if (screen == Screen::ConfirmForceStop)
	{
		confirmation("Force stop the hosted server?", "Recent server changes may be lost.",
			ConfirmForceStop, "Keep waiting", "Force stop");
		return true;
	}

	// Compose in panel-local coordinates, then center the measured content.
	// The existing WidgetSet viewport handles overflow on smaller windows.
	StackLayout column(rectangle({}, {bodyWidth, std::numeric_limits<float>::infinity()}), true, gap);
	float contentHeight = 0.f;
	const auto row = [&](float height) {
		const auto rect = column.next(height);
		contentHeight = rect.rect.w;
		return rect;
	};
	std::array<Widget, WidgetSet::kMaxWidgets> widgets;
	size_t count = 0;
	const auto add = [&](Widget widget) {
		assert(count < widgets.size());
		if (count < widgets.size())
			widgets[count++] = widget;
	};
	struct PageButton
	{
		ControlId id;
		std::string_view text;
		style::ButtonVariant variant{Secondary};
		bool enabled{true};
	};
	const auto actions = [&](std::initializer_list<PageButton> items) {
		const auto band = row(buttonHeight);
		unsigned index = 0;
		for (const auto &item : items)
			add({item.id, gridCell(band, unsigned(items.size()), 1, index++, 0, gap),
				item.text, {}, Button{}, item.enabled, item.variant});
	};
	const auto pair = [&](PageButton left, PageButton right) {
		if (stackPairs)
		{
			actions({left});
			actions({right});
		}
		else
			actions({left, right});
	};
	const auto header = [&](std::string_view title, std::string_view description = {}) {
		m_sessionPage.title = {row(px(style::lineHeight(Title) + theme.space.xs) + dividerHeight), title};
		if (!description.empty())
			m_sessionPage.description = {row(textHeight(description, Body, 3)), description};
	};
	const auto status = [&](style::Status kind, std::string_view text) {
		m_sessionPage.status = {row(px(style::lineHeight(Body))), text};
		m_sessionPage.statusKind = kind;
	};
	const auto detail = [&](std::string_view text, int maxLines) {
		if (!text.empty())
			m_sessionPage.detail = {row(textHeight(text, Body, maxLines)), text};
	};

	switch (screen)
	{
	case Screen::MainMenu:
	{
		const float heroTitleH = compact
			? px(style::lineHeight(Title) + theme.space.xs) + dividerHeight
			: px(style::lineHeight(Title) * 1.42f + theme.space.sm) + dividerHeight;
		m_sessionPage.title = {row(heroTitleH), "ft_vox"};
		m_sessionPage.description = {row(textHeight("Play a local world or connect to a server.", Body, 2)),
			"Play a local world or connect to a server."};
		const float heroBtnH = compact ? buttonHeight : px(36.f);
		const float navBtnH = compact ? buttonHeight : px(30.f);
		add({Worlds, row(heroBtnH), "Local worlds", {}, Button{}, true, Primary});
		add({Multiplayer, row(navBtnH), "Multiplayer", {}, Button{}, true, Secondary});
		add({Settings, row(navBtnH), "Settings", {}, Button{}, true, Secondary});
		m_sessionPage.divider = row(dividerHeight);
		actions({{Quit, "Exit to desktop", Quiet}});
		break;
	}
	case Screen::Pause:
		header(m_remoteSession ? "Game menu" : "Paused",
			m_remoteSession ? "The server keeps running while this menu is open." : "Press Esc to return to your world.");
		if (m_persistentSession)
			pair({Resume, "Resume", Primary}, {Save, "Save world"});
		else
			actions({{Resume, "Resume", Primary}});
		pair({Settings, "Settings"}, {ControlsReference, "Controls"});
		pair({Multiplayer, "Multiplayer"}, {ToggleHud, m_hudVisible ? "Hide HUD" : "Show HUD"});
		pair({Leave, m_remoteSession ? "Leave server" :
			(m_persistentSession ? "Save and return to menu" : "Return to menu"), Secondary},
			{Quit, "Exit to desktop", DangerOutline});
		m_sessionPage.divider = row(dividerHeight);
		pair({Showcase, "Widget showcase", Quiet}, {Gallery, "Design system", Quiet});
		if (m_previewStrip)
			actions({{HudMock, "HUD mock", Quiet}});
		break;
	case Screen::Worlds:
	{
		const bool populated = m_worldCatalog.state == WorldCatalog::State::Ready && !m_worldNames.empty();
		const bool groupedSecondary = bodyWidth >= px(340.f);
		const bool compactFooter = compact && bodyWidth >= px(420.f);
		const int footerRows = compactFooter ? 1 : groupedSecondary ? 2 : 3 + int(stackPairs);
		header("Local worlds", "Open a save on this device or create a world.");
		switch (m_worldCatalog.state)
		{
		case WorldCatalog::State::Loading:
			status(style::Status::Pending, m_worldCatalog.notice);
			break;
		case WorldCatalog::State::Error:
			status(style::Status::Error, "Saved worlds unavailable");
			detail(m_worldCatalog.notice, 3);
			break;
		case WorldCatalog::State::Ready:
			if (!populated)
				status(style::Status::Info, "No saved worlds");
			detail(m_worldCatalog.notice, 2);
			break;
		}
		if (populated)
		{
			const float summaryPadX = px(compact ? 4.f : 8.f);
			const float summaryPadY = px(compact ? 1.f : 4.f);
			const float iconReserve = !compact && bodyWidth >= px(240.f) ? px(30.f) : 0.f;
			if (m_worldSummary.width != bodyWidth || m_worldSummary.scale != scale)
			{
				m_worldSummary = {bodyWidth, scale, 0.f};
				const float innerW = std::max(1.f, bodyWidth - 2.f * summaryPadX - iconReserve);
				const float advance = paint.wrappedLineHeight(Body);
				const Clip measure = rectangle({}, {innerW, advance * float(kMaxWrappedLines)});
				for (const auto name : m_worldNames)
				{
					const int lines = paint.layoutTextBlock(measure, name, Body, kMaxWrappedLines, true).page.count;
					const float h = lines ? px(style::lineHeight(Body)) + float(lines - 1) * advance : 0.f;
					m_worldSummary.height = std::max(m_worldSummary.height,
						std::max(h + 2.f * summaryPadY, iconReserve > 0.f ? px(32.f) : 0.f));
				}
			}
			const float summaryCaption = px(style::lineHeight(Caption));
			const float captionHeight = px(style::lineHeight(Caption) + theme.space.xxs);
			const float rowHeight = px(theme.size.rowHeight);
			const float footer = float(footerRows) * (buttonHeight + gap);
			const float available = size(bounds).y - 2.f * padding - contentHeight - gap - footer -
				captionHeight - summaryCaption - m_worldSummary.height - 2.f * gap;
			const int maxRows = std::clamp(int(std::floor(available / rowHeight)), 1, 4);
			m_worldList.visibleRows = std::min(maxRows, int(m_worldNames.size()));
			m_worldList.selection.reconcile(int(m_worldNames.size()), m_worldList.visibleRows);
			// Only a click or keyboard selection requests reveal. A wheel
			// browse or ordinary layout rebuild retains the scroll window.
			if (std::exchange(m_revealWorldSelection, false) && m_worldList.selection.any())
				m_worldList.selection.select(m_worldList.selection.selected, int(m_worldNames.size()),
					m_worldList.visibleRows);
			m_worldList.labelSelection = true;
			add({WorldList, row(captionHeight + rowHeight * float(m_worldList.visibleRows)),
				"Saved worlds", {}, &m_worldList});
			m_sessionPage.selectedCaption = row(summaryCaption);
			m_sessionPage.selectedName = {row(m_worldSummary.height), selectedWorldName()};
		}
		const bool canOpen = !selectedWorldName().empty();
		const PageButton open{OpenWorld, "Open world", canOpen ? Primary : Secondary, canOpen};
		const PageButton create{NewWorld, "Create world", populated ? Secondary : Primary};
		if (m_worldCatalog.state == WorldCatalog::State::Ready && !populated)
		{
			// A fresh installation has nothing to open. Make its first useful
			// action full-width and first in keyboard order, even at 200%.
			actions({create});
			pair({Refresh, "Refresh"}, {Return, "Back", Quiet});
		}
		else if (compactFooter)
			actions({open, create, {Refresh, "Refresh"}, {Return, "Back", Quiet}});
		else
		{
			actions({open});
			if (groupedSecondary)
				actions({create, {Refresh, "Refresh"}, {Return, "Back", Quiet}});
			else
			{
				actions({create});
				pair({Refresh, "Refresh"}, {Return, "Back", Quiet});
			}
		}
		break;
	}
	case Screen::CreateWorld:
	{
		header("Create local world", "Use 1-32 letters, digits, dashes or underscores for the name.");
		const auto validNameChar = [](char c) {
			return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
				(c >= '0' && c <= '9') || c == '_' || c == '-';
		};
		const auto &nameText = m_worldName.value();
		const bool badName = !nameText.empty() && (nameText.size() > 32 ||
			!std::ranges::all_of(nameText, validNameChar));
		const auto &seedText = m_worldSeed.value();
		bool badSeed = false;
		if (!seedText.empty())
		{
			int parsed = 0;
			const auto res = std::from_chars(seedText.data(), seedText.data() + seedText.size(), parsed);
			badSeed = res.ec != std::errc{} || res.ptr != seedText.data() + seedText.size() || parsed < 1;
		}
		add({WorldName, row(formFieldHeight(theme, scale)), "World name", {}, &m_worldName, true,
			Secondary, badName ? style::Validation::Error : style::Validation::None});
		{
			const float fieldH = formFieldHeight(theme, scale);
			const Clip seedBand = row(fieldH);
			const float randW = px(82.f);
			if (size(seedBand).x >= px(240.f))
			{
				const Clip fieldRect{{seedBand.rect.x, seedBand.rect.y,
					seedBand.rect.z - randW - gap, seedBand.rect.w}};
				const Clip randRect{{seedBand.rect.z - randW, seedBand.rect.w - buttonHeight,
					seedBand.rect.z, seedBand.rect.w}};
				add({WorldSeed, fieldRect, "Seed (optional)", {}, &m_worldSeed, true,
					Secondary, badSeed ? style::Validation::Error : style::Validation::None});
				add({RandomizeSeed, randRect, "Random", "Roll a random world seed.", Button{}, true, Secondary});
			}
			else
				add({WorldSeed, seedBand, "Seed (optional)", {}, &m_worldSeed, true,
					Secondary, badSeed ? style::Validation::Error : style::Validation::None});
		}
		detail(badName ? "World name must be 1-32 letters, digits, dashes or underscores."
			: (badSeed ? "Seed must be a whole number from 1 to 2147483647."
				: "Enter a whole number from 1 to 2147483647, or roll / leave blank for a random seed."), 3);
		pair({CreateWorld, "Create and play", Primary}, {Return, "Back", Quiet});
		break;
	}
	case Screen::Loading:
		header("Session in progress", m_sessionStatus);
		m_sessionPage.progress = row(px(theme.space.md));
		if (m_forceStop)
			actions({{ForceStop, "Force stop...", DangerOutline}});
		break;
	case Screen::SessionError:
	{
		const bool retrySave = m_retrySession && m_failedSessionAction != SessionAction::Create &&
			m_failedSessionAction != SessionAction::Open;
		std::string_view title = "Session action failed";
		if (m_failedQuit)
			title = "Hosted server shutdown failed";
		else if (m_failedSessionAction == SessionAction::Create)
			title = "Could not create world";
		else if (m_failedSessionAction == SessionAction::Open)
			title = "Could not open world";
		else if (m_failedSessionAction == SessionAction::Save || retrySave)
			title = "World save incomplete";
		header(title);
		if (retrySave && m_persistentSession)
			status(style::Status::Error, "Your world is still open");
		else if (m_failedQuit)
			status(style::Status::Error, "Server checkpoint unconfirmed");
		if (m_failedQuit)
			detail("You can stay in game or exit without confirmation that the server saved.", 3);
		else if (retrySave)
			detail(m_persistentSession ? "The world could not be saved. Retry saving or return to the game."
				: "The world could not be saved. Retry saving or go back.", 3);
		else if (m_failedSessionAction == SessionAction::Create)
			detail(m_retrySession ? "Retry creating the world or go back to change its name or seed."
				: "Go back to review the name and seed before creating the world again.", 3);
		else if (m_failedSessionAction == SessionAction::Open)
			detail(m_retrySession ? "Retry opening the save or go back to Local worlds."
				: "Go back to Local worlds and refresh the list before opening the save again.", 3);
		else
			detail("Go back to the previous screen to continue.", 3);
		if (!m_sessionStatus.empty())
		{
			m_sessionPage.diagnosticCaption = row(px(style::lineHeight(Caption)));
			const float diagPadX = px(6.f);
			const float diagPadY = px(3.f);
			const float diagAdvance = paint.wrappedLineHeight(Caption);
			const Clip diagMeasure = rectangle({}, {std::max(1.f, bodyWidth - 2.f * diagPadX),
				diagAdvance * float(kDiagnosticLines)});
			const int diagLines = paint.layoutTextBlock(diagMeasure, m_sessionStatus, Caption, kDiagnosticLines, true).page.count;
			const float diagTextH = diagLines ? px(style::lineHeight(Caption)) + float(diagLines - 1) * diagAdvance : px(style::lineHeight(Caption));
			m_sessionPage.diagnostic = {row(diagTextH + 2.f * diagPadY), m_sessionStatus};
		}
		if (m_failedQuit)
			pair({CancelFailure, "Stay in game"}, {FailedQuit, "Exit after server failure", Danger});
		else if (m_retrySession)
			pair({CancelFailure, "Back"}, {Retry, "Retry", Primary});
		else
			actions({{CancelFailure, "Back"}});
		break;
	}
	default: break;
	}

	// Anchor the Main Menu to the left third on wide viewports so the live voxel sky
	// breathes across the screen (Hytale / Valheim title composition).
	const bool editorialMain = screen == Screen::MainMenu && size(bounds).x >= px(640.f) && !compact;
	const glm::vec2 panelAlign = editorialMain ? glm::vec2{0.08f, 0.50f} : glm::vec2{0.5f, 0.5f};
	m_panel = anchor(bounds, {width, contentHeight + 2.f * padding}, panelAlign);
	const Clip viewport = inset(m_panel, padding);
	const glm::vec2 origin(viewport.rect);
	const auto translate = [&](Clip &rect) { rect.rect += glm::vec4(origin, origin); };
	m_widgets.reset(viewport, contentHeight, offset);
	for (auto &widget : std::span(widgets).first(count))
	{
		translate(widget.bounds);
		m_widgets.add(widget);
	}
	for (auto *copy : {&m_sessionPage.title, &m_sessionPage.description, &m_sessionPage.status,
		&m_sessionPage.detail, &m_sessionPage.selectedName, &m_sessionPage.diagnostic})
		translate(copy->bounds);
	translate(m_sessionPage.divider);
	translate(m_sessionPage.progress);
	translate(m_sessionPage.selectedCaption);
	translate(m_sessionPage.diagnosticCaption);
	return true;
}

void GameUiSample::paintSessionScreen()
{
	const auto &page = m_sessionPage;
	if (page.confirmation)
	{
		surface(m_draws.bounds()).confirmation(*page.confirmation, page.title.text, page.detail.text, 3);
		return;
	}
	const auto &viewport = m_widgets.viewport();
	const auto paint = surface(viewport.clip);
	const auto &palette = paint.theme().palette;
	const auto title = viewport.place(page.title.bounds);
	if (m_screens.top() == Screen::MainMenu)
	{
		const bool largeHero = size(title).y >= paint.px(style::lineHeight(style::TextRole::Title) * 1.3f);
		const float heroScale = largeHero ? 1.42f : 1.f;
		const auto titleFont = paint.font().forRole(style::TextRole::Title);
		const float glyphS = paint.glyphScale(style::TextRole::Title) * heroScale;
		const float lineH = style::lineHeight(style::TextRole::Title) * paint.scale() * heroScale;
		const float textY = title.rect.y + std::max(0.f, (size(title).y - paint.px(paint.theme().space.xs) - lineH) * 0.5f);
		const float titleWidth = titleFont.measure(page.title.text, glyphS);
		const float shadowOff = std::max(1.5f, paint.px(1.5f));
		titleFont.paint(m_draws, {title.rect.x, textY + shadowOff}, page.title.text,
			style::shadowColor(0.75f), glyphS, viewport.clip, title);
		titleFont.paint(m_draws, {title.rect.x, textY}, page.title.text,
			palette.ink, glyphS, viewport.clip, title);
		const float ruleY = title.rect.w - paint.px(paint.theme().size.borderWidth);
		paint.fill({{title.rect.x, ruleY, title.rect.z, title.rect.w}},
			style::withAlpha(palette.divider, 0.85f), 0.f);

		// Three miniature 3D isometric voxel cubes give the title a clean voxel emblem.
		const float cube = paint.px(largeHero ? 22.f : 17.f);
		const float clusterW = cube * 2.15f;
		const float left = title.rect.z - clusterW;
		if (left >= title.rect.x + titleWidth + paint.px(paint.theme().space.md))
		{
			if (m_atlasLayers >= static_cast<uint32_t>(TextureType::COUNT))
			{
				const float baseY = title.rect.y + std::max(0.f, (size(title).y - cube * 1.35f) * 0.45f);
				const auto drawCube = [&](float x, float y, TextureType type) {
					const auto topFace = blockTopFace(type);
					const float flags = topFace == GRASS_TOP ? 1.f : 0.f;
					m_draws.blockIcon({x, y, x + cube, y + cube},
						{m_draws.atlasGeneration(), static_cast<uint32_t>(type)},
						static_cast<uint32_t>(topFace), flags, glm::vec4(1.f), viewport.clip);
				};
				drawCube(left, baseY + cube * 0.28f, STONE_BRICKS);
				drawCube(left + cube * 1.10f, baseY + cube * 0.28f, OAK_LOG);
				drawCube(left + cube * 0.55f, baseY - cube * 0.06f, GRASS_SIDE);
			}
			else
			{
				constexpr std::array<int, 9> heights{1, 2, 2, 3, 5, 4, 2, 3, 1};
				const float unit = paint.px(3.f);
				const float rLeft = title.rect.z - float(heights.size()) * unit;
				for (size_t i = 0; i < heights.size(); ++i)
				{
					const float bottom = title.rect.w - paint.px(paint.theme().space.xs);
					const float height = unit * float(heights[i]);
					paint.fill(rectangle({rLeft + float(i) * unit, bottom - height}, {unit, height}),
						palette.borderStrong, 0.f);
				}
			}
		}
	}
	else
		paint.sectionHeader(title, page.title.text, style::TextRole::Title);
	if (!page.description.text.empty())
		paint.wrappedLabel(viewport.place(page.description.bounds), page.description.text,
			style::TextRole::Body, palette.inkMuted, 3);
	if (!page.status.text.empty())
		paint.statusIndicator(viewport.place(page.status.bounds), page.statusKind, page.status.text);
	if (!page.detail.text.empty())
		paint.wrappedLabel(viewport.place(page.detail.bounds), page.detail.text,
			style::TextRole::Body, palette.ink, kMaxWrappedLines);
	if (!page.selectedCaption.empty())
		paint.fittedLabel(viewport.place(page.selectedCaption),
			page.selectedName.text.empty() ? "No world selected" : "Selected world",
			style::TextRole::Caption, palette.inkMuted, 0.f);
	if (!page.selectedName.text.empty())
	{
		const auto nameBox = viewport.place(page.selectedName.bounds);
		const bool compactCard = size(inset(m_draws.bounds(), paint.theme().space.md)).y < paint.px(300.f);
		const float padX = paint.px(compactCard ? 4.f : 8.f);
		const float padY = paint.px(compactCard ? 1.f : 4.f);
		const float r = paint.px(paint.theme().size.radiusSmall);
		paint.box(nameBox, palette.surfaceSunken, palette.surfaceSunken,
			style::withAlpha(palette.divider, 0.75f), paint.px(paint.theme().size.borderWidth), r, -0.45f);
		const bool showIcon = !compactCard && size(nameBox).x >= paint.px(240.f);
		const float iconReserve = showIcon ? paint.px(30.f) : 0.f;
		if (showIcon && m_atlasLayers >= static_cast<uint32_t>(TextureType::COUNT))
		{
			// Deterministic iconic 3D biome block derived from the selected world's seed (or name hash).
			constexpr std::array<TextureType, 8> kWorldBlocks{
				GRASS_SIDE, STONE_BRICKS, OAK_LOG, SAND, SNOW, COBBLESTONE, BIRCH_LOG, SPRUCE_LOG};
			uint64_t hash = 14695981039346656037ull;
			const auto idx = size_t(m_worldList.selection.selected);
			if (idx < m_worldCatalog.details.size() && m_worldCatalog.details[idx].hasSeed)
				hash = static_cast<uint64_t>(m_worldCatalog.details[idx].seed);
			else
				for (unsigned char c : page.selectedName.text)
					hash = (hash ^ c) * 1099511628211ull;
			const TextureType block = kWorldBlocks[hash % kWorldBlocks.size()];
			const TextureType topFace = blockTopFace(block);
			const float tintFlags = topFace == GRASS_TOP ? 1.f : 0.f;
			const float cube = std::min(paint.px(22.f), size(nameBox).y - paint.px(6.f));
			if (cube >= 8.f)
			{
				const float ix = nameBox.rect.x + paint.px(7.f);
				const float iy = nameBox.rect.y + (size(nameBox).y - cube) * 0.5f;
				m_draws.blockIcon({ix, iy, ix + cube, iy + cube},
					{m_draws.atlasGeneration(), static_cast<uint32_t>(block)},
					static_cast<uint32_t>(topFace), tintFlags, glm::vec4(1.f), viewport.clip);
			}
		}
		const Clip nameInner{{nameBox.rect.x + padX + iconReserve, nameBox.rect.y + padY,
			nameBox.rect.z - padX, nameBox.rect.w - padY}};
		const auto block = paint.layoutTextBlock(nameInner, page.selectedName.text,
			style::TextRole::Body, kMaxWrappedLines, true);
		const float lineH = paint.px(style::lineHeight(style::TextRole::Body));
		const float textH = block.page.count > 0
			? lineH + float(block.page.count - 1) * paint.wrappedLineHeight(style::TextRole::Body) : lineH;
		const float centerOff = std::max(0.f, (size(nameInner).y - textH) * 0.5f);
		const Clip centeredInner{{nameInner.rect.x, nameInner.rect.y + centerOff,
			nameInner.rect.z, nameInner.rect.w}};
		paint.paintTextBlock(centeredInner, page.selectedName.text, style::TextRole::Body, palette.ink, block);
	}
	if (!page.diagnosticCaption.empty())
	{
		paint.fittedLabel(viewport.place(page.diagnosticCaption), "Details", style::TextRole::Caption,
			palette.inkMuted, 0.f);
		const auto diagBox = viewport.place(page.diagnostic.bounds);
		paint.well(diagBox, paint.px(paint.theme().size.radiusSmall));
		const Clip diagInner{{diagBox.rect.x + paint.px(6.f), diagBox.rect.y + paint.px(3.f),
			diagBox.rect.z - paint.px(6.f), diagBox.rect.w - paint.px(3.f)}};
		paint.wrappedLabel(diagInner, page.diagnostic.text, style::TextRole::Caption, palette.inkMuted, kDiagnosticLines);
	}
	paint.divider(viewport.place(page.divider));
	if (!page.progress.empty())
		paint.progress(viewport.place(page.progress), 0.f, true, m_uiPhase);
}


bool GameUiSample::activateSessionControl(ControlId id)
{
	const auto request = [&](SessionAction action, std::string name = {}, std::string seed = {}) {
		if (!m_sessionRequest)
			m_sessionRequest = SessionRequest{action, std::move(name), std::move(seed)};
	};
	switch (id)
	{
	case ControlsReference: openScreen(Screen::Controls); break;
	case Worlds: openScreen(Screen::Worlds); request(SessionAction::List); break;
	case Refresh: request(SessionAction::List); break;
	case NewWorld: m_worldName = {}; m_worldSeed = {}; openScreen(Screen::CreateWorld); break;
	case RandomizeSeed:
	{
		const auto ticks = static_cast<uint64_t>(
			std::chrono::steady_clock::now().time_since_epoch().count());
		const uint32_t mixed = static_cast<uint32_t>((ticks ^ (uint64_t(++m_seedRollCounter) * 2654435761ull)) & 0x7FFFFFFFu);
		const uint32_t seed = std::max<uint32_t>(1u, mixed % 999999999u);
		m_worldSeed = {};
		m_worldSeed.insert(std::to_string(seed));
		break;
	}
	case OpenWorld:
		if (const auto selected = selectedWorldName(); !selected.empty())
			request(SessionAction::Open, std::string(selected));
		break;
	case CreateWorld: request(SessionAction::Create, m_worldName.value(), m_worldSeed.value()); break;
	case Save: request(SessionAction::Save); break;
	case Leave: openScreen(Screen::ConfirmLeave); break;
	case ConfirmLeave: request(SessionAction::Leave); break;
	case Multiplayer: openScreen(Screen::Multiplayer); break;
	case Settings: openScreen(Screen::Settings); break;
	case Retry: request(SessionAction::Retry); break;
	case CancelFailure: request(SessionAction::Cancel); break;
	case ForceStop: openScreen(Screen::ConfirmForceStop); break;
	case ConfirmForceStop: request(SessionAction::ForceStop); back(); break;
	case FailedQuit: request(SessionAction::ConfirmFailedQuit); break;
	default: return false;
	}
	return true;
}

void GameUiSample::finishSessionScreen()
{
	while (m_screens.top() == Screen::Loading || m_screens.top() == Screen::SessionError ||
		m_screens.top() == Screen::ConfirmForceStop)
		m_screens.back();
	invalidateLayout();
}
