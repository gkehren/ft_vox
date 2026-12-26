#include <Engine/GameUiCopy.hpp>
#include <Engine/GameUiSample.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <utility>

using namespace gameui;

namespace
{
enum MpControl : ControlId
{
	Back = 100, JoinPage, HostPage, OptionsPage, ProfilesPage, RosterPage, DiagnosticsPage,
	AdminPage, AuditPage, Play, Connect, Reconnect, Disconnect, Solo, Favorite,
	Endpoint, Seed, Recent, Favorites, UseRecent, UseFavorite, CopyEndpoint,
	Profile, ProfileName, SelectProfile, CreateProfile,
	HostWorld, SavedWorld, UseWorld, HostPort, HostLan, HostBind, HostSlots, HostRadius,
	Workers, Streaming, AutoJoin, Start, JoinHost, StopHost, ForceHost,
	AdminPlayers, AdminProfile, Refresh, Kick, Ban, Allow, Role, Delegate, Allowlist, AdminStop, Confirm
};

void setText(TextField &field, std::string_view value)
{
	field = {};
	field.insert(value);
}

int selection(const ListBox &list) { return list.selection.selected; }

std::string_view selected(const ListBox &list)
{
	const auto index = static_cast<size_t>(selection(list));
	return index < list.items.size() ? list.items[index] : std::string_view{};
}

bool active(hosting::State state)
{
	return state == hosting::State::Starting || state == hosting::State::Ready || state == hosting::State::Stopping;
}

std::string playerLabel(sim::PlayerId id)
{
	return "Player #" + std::to_string(id.value);
}

const char *presence(monitoring::SessionState state)
{
	switch (state)
	{
	case monitoring::SessionState::Connected: return "Connected";
	case monitoring::SessionState::Syncing: return "Syncing";
	case monitoring::SessionState::Disconnecting: return "Leaving";
	}
	return "Unavailable";
}

style::Status presenceTone(monitoring::SessionState state)
{
	return state == monitoring::SessionState::Connected ? style::Status::Ok : style::Status::Pending;
}

style::Status connectionTone(ui::MultiplayerState state)
{
	using enum ui::MultiplayerState;
	switch (state)
	{
	case Connected: return style::Status::Ok;
	case Degraded: return style::Status::Warning;
	case Rejected: case TimedOut: return style::Status::Error;
	case Connecting: case SyncingTerrain: case Resyncing: case Leaving: return style::Status::Pending;
	case Disconnected: return style::Status::Info;
	}
	return style::Status::Info;
}

style::Status hostTone(hosting::State state, bool delayed)
{
	using enum hosting::State;
	switch (state)
	{
	case Ready: return style::Status::Ok;
	case Failed: return style::Status::Error;
	case Starting: return style::Status::Pending;
	case Stopping: return delayed ? style::Status::Warning : style::Status::Pending;
	default: return style::Status::Info;
	}
}

std::string_view operationTitle(localcontrol::Operation operation)
{
	using enum localcontrol::Operation;
	switch (operation)
	{
	case Bootstrap: return "Set up owner";
	case Provision: return "Authorize local control";
	case GrantAdmin: return "Grant admin";
	case RevokeAdmin: return "Revoke admin";
	case Transfer: return "Transfer owner";
	case Recover: return "Recover owner";
	case Kick: return "Kick";
	case Ban: return "Ban";
	case Unban: return "Unban";
	case Allow: return "Add to allowlist";
	case Unallow: return "Remove from allowlist";
	case EnableAllowlist: return "Enable allowlist";
	case DisableAllowlist: return "Disable allowlist";
	case Stop: return "Stop and save";
	case List: return "Refresh players and audit";
	}
	return "Server action";
}

std::string_view moderationConsequence(localcontrol::Operation operation)
{
	using localcontrol::Operation;
	switch (operation)
	{
	case Operation::Ban: return "This player cannot join while the ban is active.";
	case Operation::Unban: return "Remove the ban. Other join requirements still apply.";
	case Operation::GrantAdmin: return "Give this player the server Admin role.";
	case Operation::RevokeAdmin: return "Remove this player's server Admin role.";
	case Operation::Allow: return "Add this player to the server's allowlist.";
	case Operation::Unallow: return "Remove this player from the server's allowlist.";
	case Operation::EnableAllowlist: return "The server will enforce the allowlist for future joins.";
	case Operation::DisableAllowlist: return "The server will stop enforcing the allowlist for future joins.";
	case Operation::Stop: return "The server will attempt to save before disconnecting players and stopping.";
	default: return {};
	}
}

std::string pingText(const ui::NetworkStats &stats)
{
	if (!stats.ping)
		return "Your ping: unavailable";
	const auto ms = std::lround(stats.ping->roundTrip.count() * 1000.);
	const auto age = std::lround(stats.ping->sampleAge.count());
	return "Your ping: " + std::to_string(ms) + " ms  |  Sample " + std::to_string(age) + " s ago";
}

bool readInt(const TextField &field, int &value)
{
	const auto &text = field.value();
	const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
	return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

constexpr std::array<std::string_view, 4> workerLabels{"Synchronous", "2 workers", "4 workers", "8 workers"};
constexpr std::array<int, 4> workerCounts{0, 2, 4, 8};
constexpr std::array<std::string_view, 3> presets{"Low", "Balanced", "High"};

// --- Typed request feedback (corrections F03/F08) --------------------------

std::string_view feedbackMessage(MultiplayerOutcome outcome)
{
	switch (outcome)
	{
	case MultiplayerOutcome::StaleSession:
		return "The session changed before the action ran. Review and try again.";
	case MultiplayerOutcome::ServerChanged:
		return "The hosted server changed. Review the action against the current server.";
	case MultiplayerOutcome::Busy:
		return "Another session action is still finishing. Try again in a moment.";
	case MultiplayerOutcome::InvalidState:
		return "The server is not in a state where that action applies right now.";
	case MultiplayerOutcome::PermissionChanged:
		return "Permissions, player state or the server changed. Refresh and review the action again.";
	case MultiplayerOutcome::ActionUnavailable:
		return "That action is not available right now.";
	case MultiplayerOutcome::Submitted: case MultiplayerOutcome::Cancelled: break;
	}
	return {};
}

enum class FeedbackGroup { Join, Host, Admin, Profiles };

/// Refusal message for the notice belonging to this screen's actions, empty
/// when the notice targets another screen or was not a refusal (F03/F08).
std::string_view noticeText(const MultiplayerView &view, FeedbackGroup group)
{
	if (!view.notice || view.notice->outcome == MultiplayerOutcome::Cancelled ||
		view.notice->outcome == MultiplayerOutcome::Submitted)
		return {};
	const auto action = view.notice->action;
	const bool match = group == FeedbackGroup::Join
		? (action == MultiplayerAction::Connect || action == MultiplayerAction::Reconnect ||
			action == MultiplayerAction::Disconnect || action == MultiplayerAction::ReturnToSolo ||
			action == MultiplayerAction::Favorite)
		: group == FeedbackGroup::Host
			? (action == MultiplayerAction::StartHost || action == MultiplayerAction::JoinHost ||
				action == MultiplayerAction::StopHost || action == MultiplayerAction::ForceStop)
			: group == FeedbackGroup::Admin
				? action == MultiplayerAction::Administer
				: (action == MultiplayerAction::SelectProfile || action == MultiplayerAction::CreateProfile);
	return match ? feedbackMessage(view.notice->outcome) : std::string_view{};
}
}

void GameUiSample::setMultiplayerView(MultiplayerView view)
{
	if (view.sessionEpoch != m_multiplayer.sessionEpoch || view.launch != m_multiplayer.launch)
	{
		cancelPointerPress();
		m_buttonHover.reset();
		m_mpError.clear();
		m_mpErrorOnHost = false;
	}
	// The administrative selection belongs to its server launch, its verified
	// world identity and a live authorization (correction F12): the same
	// numeric PlayerId is a different player in another world or launch, and
	// losing the channel never restores a target. The cached reply is
	// invalidated with it, and an armed pointer press from the previous
	// context is cancelled.
	const bool adminAuthorized = view.administration &&
		view.administration->role != localcontrol::Role::Player;
	const uint64_t adminWorld = adminAuthorized ? view.administration->world : 0;
	if (!adminSelectionCompatible(view.launch, adminWorld, adminAuthorized,
			m_mpAdminContextLaunch, m_mpAdminContextWorld, m_mpAdminContextAuthorized))
	{
		if (m_mpAdminTarget.valid() || m_mpAdminDisplayed)
			cancelPointerPress();
		m_mpAdminTarget = {};
		m_mpAdminDisplayed.reset();
		m_mpAdminContextLaunch = view.launch;
		m_mpAdminContextWorld = adminWorld;
		m_mpAdminContextAuthorized = adminAuthorized;
	}
	// Draft lifecycle (corrections F06/F10/F18): `m_joinEndpointAuto` is the
	// last AUTOMATICALLY applied endpoint. A draft whose value no longer
	// matches it was explicitly modified (a keyboard edit or a favorites or
	// recent pick) and is never overwritten. While the field is actively
	// edited — an IME composition or an active selection — the automatic
	// synchronization is DEFERRED, not dropped: it retries once editing ends
	// and the draft is still untouched, so the caret, the selection and the
	// composition survive every frame.
	const std::string endpointAuto = !view.endpoint.empty() ? view.endpoint :
		(view.preferences.recent.empty() ? "127.0.0.1:7777" : client::formatEndpoint(view.preferences.recent.front()));
	const bool editingEndpoint = !m_joinEndpoint.composition().empty() ||
		(m_sdlEditor == &m_joinEndpoint &&
			m_joinEndpoint.selectionStart() != m_joinEndpoint.selectionEnd());
	if (m_joinEndpoint.value() != m_joinEndpointAuto)
		m_joinEndpointExplicit = true;
	if (!m_joinEndpointExplicit && m_joinEndpoint.value() == m_joinEndpointAuto && !editingEndpoint &&
		m_joinEndpoint.value() != endpointAuto)
	{
		setText(m_joinEndpoint, endpointAuto);
		m_joinEndpointAuto = endpointAuto;
	}
	m_multiplayer = std::move(view);
	if (m_mpInitialized)
		return;
	m_mpInitialized = true;
	m_joinEndpointExplicit = false;
	setText(m_joinEndpoint, endpointAuto);
	m_joinEndpointAuto = endpointAuto;
	setText(m_hostPort, "7777");
	setText(m_hostSlots, std::to_string(hosting::Options{}.playerSlots));
	setText(m_hostRadius, std::to_string(hosting::Options{}.interestRadius));
}

std::optional<MultiplayerRequest> GameUiSample::takeMultiplayerRequest()
{
	return std::exchange(m_multiplayerRequest, std::nullopt);
}

void GameUiSample::buildMultiplayerScreen(Screen screen, StackLayout &column)
{
	using localcontrol::Operation;
	using enum LabelStyle;
	using enum style::ButtonVariant;
	const auto &view = m_multiplayer;
	const auto &theme = style::baseline();
	const float s = m_screenScale;
	m_settingsColumnDivider = {};
	m_settingsFooterDivider = {};
	m_settingsSensitivityBar = {};

	const auto textIn = [&](StackLayout &col, std::string value, Label presentation = {Paragraph}) {
		m_mpText.push_back(std::move(value));
		addScreenLabel(col, m_mpText.back(), presentation);
	};
	const auto text = [&](std::string value, Label presentation = {Paragraph}) {
		textIn(column, std::move(value), presentation);
	};
	const auto buttonIn = [&](StackLayout &col, ControlId id, std::string_view label, bool enabled = true,
		style::ButtonVariant variant = Secondary) {
		m_widgets.add({id, col.next(theme.size.buttonHeight * s), label, {}, Button{}, enabled, variant});
	};
	const auto button = [&](ControlId id, std::string_view label, bool enabled = true,
		style::ButtonVariant variant = Secondary) {
		buttonIn(column, id, label, enabled, variant);
	};
	const auto pairIn = [&](StackLayout &col, ControlId left, std::string_view leftLabel, bool leftEnabled,
		ControlId right, std::string_view rightLabel, bool rightEnabled,
		style::ButtonVariant leftVariant = Secondary, style::ButtonVariant rightVariant = Secondary) {
		const auto row = col.next(theme.size.buttonHeight * s);
		const float gap = theme.space.md * s;
		m_widgets.add({left, gridCell(row, 2, 1, 0, 0, gap), leftLabel, {}, Button{}, leftEnabled, leftVariant});
		m_widgets.add({right, gridCell(row, 2, 1, 1, 0, gap), rightLabel, {}, Button{}, rightEnabled, rightVariant});
	};
	const auto pair = [&](ControlId left, std::string_view leftLabel, bool leftEnabled,
		ControlId right, std::string_view rightLabel, bool rightEnabled, style::ButtonVariant rightVariant = Secondary) {
		pairIn(column, left, leftLabel, leftEnabled, right, rightLabel, rightEnabled, Secondary, rightVariant);
	};
	const auto fieldIn = [&](StackLayout &col, ControlId id, std::string_view label, TextField &editor) {
		m_widgets.add({id, col.next(formFieldHeight(theme, s)), label, {}, &editor, !view.pending});
	};
	const auto field = [&](ControlId id, std::string_view label, TextField &editor) {
		fieldIn(column, id, label, editor);
	};
	const auto toggleIn = [&](StackLayout &col, ControlId id, std::string_view label, Toggle &value) {
		m_widgets.add({id, col.next(theme.size.controlHeight * s), label, {}, &value, !view.pending});
	};
	const auto listIn = [&](StackLayout &col, ControlId id, std::string_view label, ListBox &box,
		std::span<const std::string_view> labels, int rows, std::span<const ListBox::Detail> details = {}) {
		box.visibleRows = std::clamp(static_cast<int>(labels.size()), 1, rows);
		box.items = labels;
		box.details = details;
		// Correction F17: reconcile the selection and scroll bounds WITHOUT
		// the per-frame reveal of select() — the offset keeps what the wheel
		// left, the selected index only clamps when the collection changed,
		// and a fresh list keeps its default first-row selection. select()
		// stays reserved for explicit click and keyboard interaction, which
		// reveal the chosen row.
		box.selection.reconcile(static_cast<int>(labels.size()), box.visibleRows);
		const float header = style::lineHeight(style::TextRole::Caption) + theme.space.xxs;
		m_widgets.add({id, col.next((header + theme.size.rowHeight * box.visibleRows) * s), label, {}, &box, !labels.empty()});
	};
	const auto list = [&](ControlId id, std::string_view label, ListBox &box,
		std::span<const std::string_view> labels, int rows, std::span<const ListBox::Detail> details = {}) {
		listIn(column, id, label, box, labels, rows, details);
	};
	const auto refs = [](std::vector<std::string_view> &output, const auto &input) {
		output.clear();
		for (const auto &value : input)
			output.emplace_back(value);
	};
	const auto endpoints = [&](std::vector<std::string> &rows, const auto &addresses) {
		rows.clear();
		for (const auto address : addresses)
			rows.push_back(client::formatEndpoint(address));
	};
	const auto detailIn = [&](StackLayout &col, std::string_view message, style::Status tone = style::Status::Error) {
		if (!message.empty())
		{
			m_mpDetail.assign(message);
			addScreenLabel(col, m_mpDetail, {Notice, tone});
		}
	};
	const auto detail = [&](std::string_view message, style::Status tone = style::Status::Error) {
		detailIn(column, message, tone);
	};
	// Persistent status slot (correction F19): the live connection or
	// supervisor state, painted BESIDE the transient operation feedback so an
	// old error never masks the current state and a transient result never
	// hides the status.
	const auto status = [&](std::string_view message, style::Status tone = style::Status::Info) {
		if (!message.empty())
		{
			m_mpStatus.assign(message);
			addScreenLabel(column, m_mpStatus, {Notice, tone});
		}
	};
	const auto profileIn = [&](StackLayout &col) {
		textIn(col, view.preferences.selectedProfile.empty() ? "Choose or create a profile" :
			"Local profile  /  " + view.preferences.selectedProfile);
		buttonIn(col, ProfilesPage, "Profiles", true, Secondary);
	};
	const auto profile = [&] { profileIn(column); };
	const auto runTwoColumns = [&](auto &&buildLeft, auto &&buildRight) {
		const float totalW = size(column.bounds()).x;
		const float colGap = theme.space.xl * s + theme.space.sm * s;
		const float colTop = column.cursor();
		const float halfW = (totalW - colGap) * 0.5f;
		const float itemGap = column.spacing();
		StackLayout leftCol({{column.bounds().rect.x, colTop,
			column.bounds().rect.x + halfW, std::numeric_limits<float>::infinity()}}, true, itemGap);
		StackLayout rightCol({{column.bounds().rect.x + halfW + colGap, colTop,
			column.bounds().rect.z, std::numeric_limits<float>::infinity()}}, true, itemGap);
		buildLeft(leftCol);
		buildRight(rightCol);
		const float leftBottom = std::max(colTop, leftCol.cursor() - itemGap);
		const float rightBottom = std::max(colTop, rightCol.cursor() - itemGap);
		const float gridBottom = std::max(leftBottom, rightBottom);
		column.next(std::max(0.f, gridBottom - colTop));
		const float divW = std::max(1.f, theme.size.borderWidth * s);
		const float divX = column.bounds().rect.x + halfW + (colGap - divW) * 0.5f;
		m_settingsColumnDivider = {{divX, colTop + 2.f * s, divX + divW, gridBottom - 2.f * s}};
		m_settingsFooterDivider = column.next(divW);
	};
	const bool twoColumn = size(column.bounds()).x >= 600.f * s;
	const auto connectionStatus = view.connection ? connectionTone(view.connection->state) : style::Status::Info;
	const auto connection = [&] {
		text(view.connection ? view.connection->label : "Disconnected", {Notice, connectionStatus});
		if (!view.endpoint.empty())
			text(view.endpoint + (view.sessionProfile.empty() ? "" : "  /  " + view.sessionProfile));
		text(pingText(view.network));
	};
	const auto *admin = view.administration.get();
	const bool authorized = admin && admin->role != localcontrol::Role::Player;
	const bool available = !view.pending;
	const bool canJoin = available && !view.preferences.selectedProfile.empty() && !joinTransitionInProgress(view.connection);
	m_mpDetail.clear();
	m_mpStatus.clear();
	m_mpText.clear();
	if (m_mpListRevision != m_screens.revision())
	{
		m_mpList.selection = {};
		m_mpSecondList.selection = {};
		m_mpThirdList.selection = {};
		m_mpListRevision = m_screens.revision();
	}
	// Operation-specific errors never outlive their screen family (correction
	// F06): the Start validation message is dropped once the player leaves the
	// host screens entirely.
	if (m_mpErrorOnHost && screen != Screen::HostServer && screen != Screen::HostOptions)
	{
		m_mpError.clear();
		m_mpErrorOnHost = false;
	}
	// Transient clipboard feedback belongs to the Join screen (correction
	// F15): leaving it clears the note so it cannot mask later feedback.
	if (screen != Screen::JoinServer)
		m_mpClipboard.reset();
	switch (screen)
	{
	case Screen::Multiplayer:
		text("Multiplayer", {PageTitle});
		connection();
		status(view.pending ? "Finishing the previous session..." :
			(view.connection && view.connection->detail ? view.connection->detail : ""),
			view.pending ? style::Status::Pending : connectionStatus);
		if (view.playable)
			button(Play, "Play", available, Primary);
		pair(JoinPage, "Join server", true, HostPage, "Host server", true);
		pair(RosterPage, "Players", true, DiagnosticsPage, "Connection details", true);
		if (!view.playable)
			button(Play, "Play", false, Secondary);
		m_settingsFooterDivider = column.next(std::max(1.f, theme.size.borderWidth * s));
		break;
	case Screen::JoinServer:
	{
		text("Join server", {PageTitle});
		connection();
		// Persistent status (correction F19): the live connection state stays
		// visible; the transient feedback below cannot mask it.
		std::string state;
		if (view.pending)
			state = "Finishing the previous session...";
		else if (view.connection && view.connection->detail)
			state = view.connection->detail;
		else
			state = view.preferencesError;
		status(state, view.pending ? style::Status::Pending :
			view.connection && view.connection->detail ? connectionStatus :
			view.preferencesError.empty() ? style::Status::Info : style::Status::Warning);
		// Transient operation feedback: a typed refusal, the newer clipboard
		// result, then an older join error (corrections F03/F15/F19).
		if (const auto refusal = noticeText(view, FeedbackGroup::Join); !refusal.empty())
			detail(refusal);
		else if (m_mpClipboard)
			detail(m_mpClipboard->message, m_mpClipboard->status);
		else
			detail(view.joinError);
		if (view.playable || view.disconnect)
		{
			if (view.disconnect)
				pairIn(column, Play, copy(CopyId::MultiplayerPlay), view.playable && available,
					Disconnect, view.playable ? copy(CopyId::MultiplayerDisconnect) : copy(CopyId::MultiplayerCancelConnection), available,
					view.playable ? Primary : Secondary, view.playable ? DangerOutline : Secondary);
			else
				button(Play, copy(CopyId::MultiplayerPlay), view.playable && available, view.playable ? Primary : Secondary);
		}
		else
			button(Play, copy(CopyId::MultiplayerPlay), false, Secondary);
		if (view.reconnect && view.returnToSolo)
			pair(Reconnect, copy(CopyId::MultiplayerReconnect), available, Solo, copy(CopyId::MultiplayerReturnToSolo), available, Quiet);
		else if (view.reconnect)
			button(Reconnect, copy(CopyId::MultiplayerReconnect), available);
		else if (view.returnToSolo)
			button(Solo, copy(CopyId::MultiplayerReturnToSolo), available);

		endpoints(m_mpRows, view.preferences.favorites);
		endpoints(m_mpSecondRows, view.preferences.recent);
		refs(m_mpLabels, m_mpRows);
		refs(m_mpSecondLabels, m_mpSecondRows);

		const auto buildJoinSetup = [&](StackLayout &col) {
			textIn(col, std::string(copy(CopyId::MultiplayerConnectionSetup)), {Section});
			textIn(col, std::string(copy(CopyId::MultiplayerLanHint)));
			fieldIn(col, Endpoint, copy(CopyId::MultiplayerEndpointLabel), m_joinEndpoint);
			fieldIn(col, Seed, copy(CopyId::MultiplayerSeedLabel), m_joinSeed);
			profileIn(col);
			buttonIn(col, Connect, view.disconnect ? copy(CopyId::MultiplayerSwitchServer) : copy(CopyId::MultiplayerConnect),
				canJoin, style::ButtonVariant::Primary);
			pairIn(col, Favorite, copy(CopyId::MultiplayerToggleFavorite), available,
				CopyEndpoint, copy(CopyId::MultiplayerCopyEndpoint), !view.endpoint.empty());
		};
		const auto buildJoinSaved = [&](StackLayout &col, int maxRows) {
			textIn(col, "Saved endpoints", {Section});
			if (!m_mpRows.empty())
			{
				listIn(col, Favorites, copy(CopyId::MultiplayerFavorites), m_mpList, m_mpLabels, maxRows);
				buttonIn(col, UseFavorite, copy(CopyId::MultiplayerUseFavorite));
			}
			else if (twoColumn)
				textIn(col, "No favorites saved. Use Toggle favorite to pin an endpoint.");
			if (!m_mpSecondRows.empty())
			{
				listIn(col, Recent, copy(CopyId::MultiplayerRecentEndpoints), m_mpSecondList, m_mpSecondLabels, maxRows);
				buttonIn(col, UseRecent, copy(CopyId::MultiplayerUseRecent));
			}
			else if (twoColumn)
				textIn(col, "Recent servers will appear here after you connect.");
		};
		if (twoColumn)
			runTwoColumns(buildJoinSetup, [&](StackLayout &r) { buildJoinSaved(r, 4); });
		else
		{
			buildJoinSetup(column);
			if (!m_mpRows.empty() || !m_mpSecondRows.empty())
				buildJoinSaved(column, 2);
		}
		break;
	}
	case Screen::MultiplayerProfiles:
		text(std::string(copy(CopyId::MultiplayerLocalProfiles)), {PageTitle});
		status(view.preferencesError, style::Status::Warning);
		detail(!noticeText(view, FeedbackGroup::Profiles).empty() ? std::string(noticeText(view, FeedbackGroup::Profiles)) :
			view.joinError);
		text(view.preferences.selectedProfile.empty() ? "No profile selected" :
			"Active profile  /  " + view.preferences.selectedProfile);
		m_mpRows = view.profiles;
		refs(m_mpLabels, m_mpRows);
		if (m_mpLabels.empty())
			text("No saved profiles. Create a profile to connect.");
		else
			list(Profile, "Saved profiles", m_mpList, m_mpLabels, 5);
		button(SelectProfile, "Use selected profile", available && !view.profiles.empty());
		field(ProfileName, "New profile name", m_profileName);
		button(CreateProfile, "Create profile", available && !m_profileName.value().empty(), Primary);
		break;
	case Screen::HostServer:
		text("Host server", {PageTitle});
		// The supervisor state is always visible (correction F19); hosting
		// operation errors render in their own slot below it.
		status(view.hostMessage, hostTone(view.hostState, view.delayed));
		detail(!noticeText(view, FeedbackGroup::Host).empty() ? std::string(noticeText(view, FeedbackGroup::Host)) :
			(!m_mpError.empty() ? m_mpError : view.hostError));
		if (active(view.hostState))
		{
			text("World  /  " + view.hostWorld);
			if (!view.hostEndpoint.empty())
				text(view.hostEndpoint);
		}
		if (view.checkpoint)
			text("Checkpoint " + std::to_string(view.checkpoint));
		if (view.hostState == hosting::State::Ready)
		{
			if (view.connection)
				connection();
			profile();
			pairIn(column, JoinHost, "Join hosted server", canJoin, Play, "Play", view.playable && available,
				view.playable ? Secondary : Primary, view.playable ? Primary : Secondary);
			pair(RosterPage, "Players", true, AdminPage, "Administration", true);
		}
		if (view.hostState == hosting::State::Starting || view.hostState == hosting::State::Ready)
			button(StopHost, "Stop and save server...", available, DangerOutline);
		if (view.hostState == hosting::State::Stopping && view.delayed)
			button(ForceHost, "Force stop...", available, style::ButtonVariant::Danger);
		if (!active(view.hostState))
		{
			m_mpRows = view.worlds;
			refs(m_mpLabels, m_mpRows);
			const auto buildHostConfig = [&](StackLayout &col) {
				textIn(col, "Hosted world", {Section});
				fieldIn(col, HostWorld, "New or existing server world", m_hostWorld);
				fieldIn(col, HostPort, "Port (0 assigns a free port)", m_hostPort);
				profileIn(col);
				toggleIn(col, AutoJoin, "Join automatically when ready", m_autoJoin);
				buttonIn(col, OptionsPage, "Private network and streaming options");
				buttonIn(col, Start, "Start server", available && !view.preferences.selectedProfile.empty(),
					style::ButtonVariant::Primary);
			};
			const auto buildHostWorlds = [&](StackLayout &col, int maxRows) {
				textIn(col, "Saved hosted worlds", {Section});
				if (!view.worlds.empty())
				{
					listIn(col, SavedWorld, "Saved hosted worlds", m_mpList, m_mpLabels, maxRows);
					buttonIn(col, UseWorld, "Use selected world");
				}
				else
					textIn(col, "No saved server worlds yet. Enter a name on the left to start a new world.");
			};
			if (twoColumn)
				runTwoColumns(buildHostConfig, [&](StackLayout &r) { buildHostWorlds(r, 6); });
			else
			{
				text("Hosted world", {Section});
				field(HostWorld, "New or existing server world", m_hostWorld);
				if (!view.worlds.empty())
				{
					list(SavedWorld, "Saved hosted worlds", m_mpList, m_mpLabels, 3);
					button(UseWorld, "Use selected world");
				}
				field(HostPort, "Port (0 assigns a free port)", m_hostPort);
				profile();
				toggleIn(column, AutoJoin, "Join automatically when ready", m_autoJoin);
				button(OptionsPage, "Private network and streaming options");
				button(Start, "Start server", available && !view.preferences.selectedProfile.empty(), style::ButtonVariant::Primary);
			}
		}
		break;
	case Screen::HostOptions:
	{
		text("Hosting options", {PageTitle});
		m_mpSecondList.selection.selected = m_mpWorkerChoice;
		m_mpThirdList.selection.selected = m_mpStreamingChoice;
		const auto buildNetLimits = [&](StackLayout &col) {
			textIn(col, "Network and capacity", {Section});
			toggleIn(col, HostLan, "Allow trusted LAN / VPN connections", m_hostLan);
			if (m_hostLan.value)
			{
				detailIn(col, "Anyone who can reach this address can connect. Use a trusted private LAN or VPN and an IPv4 address assigned to this machine.", style::Status::Warning);
				fieldIn(col, HostBind, "Private bind IPv4 address", m_hostBind);
			}
			else
				textIn(col, "Loopback only (127.0.0.1)");
			fieldIn(col, HostSlots, "Maximum player slots (1-255)", m_hostSlots);
			fieldIn(col, HostRadius, "Interest radius (0-8 chunks)", m_hostRadius);
		};
		const auto buildStreaming = [&](StackLayout &col) {
			textIn(col, "Terrain streaming", {Section});
			listIn(col, Workers, "Terrain workers", m_mpSecondList, workerLabels, 4);
			listIn(col, Streaming, "Streaming budget", m_mpThirdList, presets, 3);
		};
		if (twoColumn)
			runTwoColumns(buildNetLimits, buildStreaming);
		else
		{
			buildNetLimits(column);
			buildStreaming(column);
		}
		break;
	}
	case Screen::MultiplayerRoster:
		text("Players", {PageTitle});
		// The roster rows rebuild only when the supervisor published a new
		// monitor sample or the verified roles changed (correction F07); the
		// headers and nearby players stay live.
		if (view.monitor != m_mpMonitorDisplayed || view.administration != m_mpRosterAdminDisplayed)
		{
			m_mpMonitorDisplayed = view.monitor;
			m_mpRosterAdminDisplayed = view.administration;
			m_mpRosterRows.clear();
			m_mpRosterDetails.clear();
			if (view.monitor)
				for (const auto &row : view.monitor->transport.roster())
				{
					std::string label = presence(row.state);
					if (admin)
					{
						const auto role = std::ranges::lower_bound(admin->players, row.id.value, {},
							[](const auto &p) { return p.id.value; });
						if (role != admin->players.end() && role->id == row.id)
							label += "  /  " + std::string(localcontrol::label(role->role));
					}
					m_mpRosterRows.push_back(playerLabel(row.id));
					m_mpRosterDetails.push_back({std::move(label), presenceTone(row.state)});
				}
			refs(m_mpRosterLabels, m_mpRosterRows);
		}
		if (view.monitor)
		{
			text("Hosted sessions  /  " + std::to_string(view.monitor->transport.count) + " / " +
				std::to_string(view.monitor->transport.capacity));
			text("Offline profiles  /  " + std::to_string(view.monitor->offlineProfiles));
			if (m_mpRosterRows.empty())
				text("No admitted sessions");
			else
				list(AdminPlayers, "Live hosted roster", m_mpList, m_mpRosterLabels, 4, m_mpRosterDetails);
		}
		else if (view.hostState == hosting::State::Ready)
			status("Waiting for a fresh hosted roster.", style::Status::Pending);
		else
			text("Full roster and roles are available on the local host.");
		m_mpSecondRows.clear();
		m_mpNearbyDetails.clear();
		for (const auto id : view.nearby)
		{
			m_mpSecondRows.push_back(playerLabel(id));
			m_mpNearbyDetails.push_back({id == view.self ? "You" : "", std::nullopt});
		}
		refs(m_mpSecondLabels, m_mpSecondRows);
		if (m_mpSecondRows.empty())
			text("Nearby player snapshots unavailable");
		else
			list(Recent, "Nearby players in this client", m_mpSecondList, m_mpSecondLabels, 4, m_mpNearbyDetails);
		text(pingText(view.network));
		break;
	case Screen::MultiplayerDiagnostics:
		text("Connection details", {PageTitle});
		connection();
		status(view.connection && view.connection->detail ? view.connection->detail : "", connectionStatus);
		text("Synchronization", {Section});
		if (view.network.snapshot)
		{
			const auto &sample = *view.network.snapshot;
			text("Player snapshot age  /  " + std::to_string(std::lround(sample.age.count() * 1000.)) + " ms");
			if (sample.missingFraction)
				text("Missing player snapshots  /  " + std::to_string(std::lround(*sample.missingFraction * 100.)) + "% estimated");
		}
		else
			text("Player snapshot unavailable");
		if (view.monitor)
			text("Hosted monitor age  /  " + std::to_string(monitoring::monotonicMs() -
				std::min(monitoring::monotonicMs(), view.monitor->sampledMs)) + " ms");
		else
			text("Fresh hosted monitor unavailable");
		break;
	case Screen::MultiplayerAdmin:
	{
		text("Local administration", {PageTitle});
		if (!authorized)
		{
			// The channel state stays visible; the refusal produced before the
			// authorization disappeared renders beside it (correction F19).
			status(view.adminChannelFailed ? "Local administration channel unavailable." :
				"Waiting for verified local permissions. Remote roles do not grant local control.",
				view.adminChannelFailed ? style::Status::Error : style::Status::Pending);
			detail(noticeText(view, FeedbackGroup::Admin));
			break;
		}
		text("Local permission  /  " + std::string(localcontrol::label(admin->role)), {Notice, style::Status::Ok});
		text(admin->allowlist ? "Allowlist enabled" : "Allowlist disabled");
		if (view.adminPending)
			status("Waiting for " + std::string(operationTitle(view.adminOperation)), style::Status::Pending);
		else if (view.adminResult)
			status(std::string(operationTitle(view.adminOperation)) + "  /  " + std::string(localcontrol::label(*view.adminResult)),
				*view.adminResult == localcontrol::Result::Applied ? style::Status::Ok :
				*view.adminResult == localcontrol::Result::Ready || *view.adminResult == localcontrol::Result::NoChange
					? style::Status::Info : style::Status::Error);
		detail(!noticeText(view, FeedbackGroup::Admin).empty() ? std::string(noticeText(view, FeedbackGroup::Admin)) :
			(!m_mpError.empty() ? m_mpError : view.hostError));
		const bool canAct = available && !view.adminPending;
		pair(Refresh, "Refresh players and audit", canAct, AuditPage, "Recent audit history", true);
		if (m_mpAdminDisplayed != view.administration)
		{
			// A roster refresh never retargets an action (correction F01):
			// the rows rebuild, an armed press against the old rows is
			// cancelled, and the explicit target identity is re-resolved below.
			cancelPointerPress();
			m_mpAdminDisplayed = view.administration;
			m_mpAdminRows.clear();
			m_mpAdminDetails.clear();
			for (const auto &row : admin->players)
			{
				m_mpAdminRows.push_back(playerLabel(row.id));
				m_mpAdminDetails.push_back({std::string(localcontrol::label(row.role)) +
					(row.banned ? "  /  Banned" : "") + (row.localAdmin ? "  /  Local control" : ""),
					row.banned ? style::Status::Error : row.localAdmin ? style::Status::Ok : style::Status::Info});
			}
			refs(m_mpAdminLabels, m_mpAdminRows);
		}
		// The target is a stable identity, never a row index (corrections
		// F01/F11): reorderings keep it and a disappearing target clears the
		// selection. Clicks and keyboard steps already drove
		// ListSelection::select themselves (with reveal); the build only
		// RECONCILES the row index of the identity and clamps the scroll
		// offset when the roster size changed — the scroll window is never
		// reset while the view is unchanged.
		const auto target = std::ranges::find(admin->players, m_mpAdminTarget, &localcontrol::Player::id);
		const int targetRow = target == admin->players.end() ? -1
			: static_cast<int>(target - admin->players.begin());
		if (targetRow < 0)
		{
			if (m_mpAdminTarget.valid())
				cancelPointerPress();
			m_mpAdminTarget = {};
		}
		m_mpList.selection.selected = targetRow;
		const auto buildAdminRoster = [&](StackLayout &col, int maxRows) {
			if (m_mpAdminLabels.empty())
				textIn(col, "No registered players.");
			else
				listIn(col, AdminPlayers, "Registered players", m_mpList, m_mpAdminLabels, maxRows, m_mpAdminDetails);
			if (admin->role == localcontrol::Role::Owner)
			{
				textIn(col, "Server access", {Section});
				buttonIn(col, Allowlist, admin->allowlist ? "Disable allowlist..." : "Enable allowlist...", canAct);
				buttonIn(col, AdminStop, "Stop and save server...", canAct, DangerOutline);
			}
		};
		const auto buildAdminModeration = [&](StackLayout &col) {
			if (target != admin->players.end())
			{
				const auto &row = *target;
				textIn(col, "Selected player", {Section});
				textIn(col, playerLabel(row.id) + "  /  " + m_mpAdminDetails[size_t(targetRow)].text);
				const bool online = view.monitor && std::ranges::any_of(view.monitor->transport.roster(), [&](const auto &p) {
					return p.id == row.id && p.state == monitoring::SessionState::Connected;
				});
				buttonIn(col, Kick, "Kick for 60 seconds...", canAct && online && localcontrol::permitted(admin->role, Operation::Kick, row.role),
					DangerOutline);
				buttonIn(col, Ban, row.banned ? "Unban..." : "Ban...", canAct && localcontrol::permitted(admin->role, localcontrol::Operation::Ban, row.role),
					row.banned ? Secondary : DangerOutline);
				buttonIn(col, Allow, row.allowed ? "Remove from allowlist..." : "Add to allowlist...",
					canAct && localcontrol::permitted(admin->role, localcontrol::Operation::Allow, row.role));
				if (localcontrol::permitted(admin->role, Operation::GrantAdmin, row.role))
				{
					buttonIn(col, Role, row.role == localcontrol::Role::Admin ? "Revoke admin..." : "Grant admin role...", canAct);
					m_mpSecondRows = view.profiles;
					refs(m_mpSecondLabels, m_mpSecondRows);
					listIn(col, AdminProfile, "Local control profile", m_mpSecondList, m_mpSecondLabels, 3);
					buttonIn(col, Delegate, "Authorize local control...", canAct && !view.profiles.empty());
				}
			}
			else if (!m_mpAdminLabels.empty())
			{
				textIn(col, "Selected player", {Section});
				textIn(col, "Select a player to moderate.");
			}
		};
		if (twoColumn)
			runTwoColumns([&](StackLayout &l) { buildAdminRoster(l, 6); }, buildAdminModeration);
		else
		{
			if (m_mpAdminLabels.empty())
				text("No registered players.");
			else
				list(AdminPlayers, "Registered players", m_mpList, m_mpAdminLabels, 4, m_mpAdminDetails);
			buildAdminModeration(column);
			if (admin->role == localcontrol::Role::Owner)
			{
				text("Server access", {Section});
				button(Allowlist, admin->allowlist ? "Disable allowlist..." : "Enable allowlist...", canAct);
				button(AdminStop, "Stop and save server...", canAct, DangerOutline);
			}
		}
		break;
	}
	case Screen::MultiplayerAudit:
		text("Recent audit history", {PageTitle});
		m_mpRows.clear();
		if (authorized)
			for (auto it = admin->audit.rbegin(); it != admin->audit.rend(); ++it)
				m_mpRows.push_back(std::to_string(it->revision) + "  |  " + std::string(operationTitle(it->operation)) +
					"  |  " + (it->actor.valid() ? playerLabel(it->actor) : "Local setup") +
					(it->target.valid() ? " -> " + playerLabel(it->target) : ""));
		refs(m_mpLabels, m_mpRows);
		if (m_mpLabels.empty())
			text(authorized ? "No committed actions to show." : "Audit history requires verified local permissions.");
		else
			list(Recent, "Committed actions", m_mpList, m_mpLabels, 8);
		break;
	case Screen::MultiplayerConfirm:
		text("Confirm server action", {PageTitle});
		if (m_multiplayerConfirm)
		{
			const auto &intent = *m_multiplayerConfirm;
			bool eligible = available && intent.launch == view.launch && intent.sessionEpoch == view.sessionEpoch;
			std::string_view consequence;
			if (intent.administration)
			{
				const auto &action = *intent.administration;
				text(std::string(action.profile.empty() ? operationTitle(action.operation) : operationTitle(Operation::Provision)), {Section});
				if (action.subject)
					text(playerLabel(action.subject->id) + "  /  " + std::string(localcontrol::label(action.subject->role)));
				if (!action.profile.empty())
				{
					text("Authorize profile " + action.profile);
					consequence = "This profile will be allowed to use local server administration.";
				}
				else
					consequence = moderationConsequence(action.operation);
				if (action.operation == Operation::Kick)
					text("Rejoin blocked for " + std::to_string(localcontrol::kKickSeconds) + " seconds.");
				eligible &= admin && !view.adminPending && eligibleAdministration(action, view.launch, *admin, view.monitor.get());
			}
			else if (intent.action == MultiplayerAction::ForceStop)
			{
				text("Force stop", {Section});
				consequence = "Recent server changes may be lost.";
				eligible &= view.hostState == hosting::State::Stopping && view.delayed;
			}
			else
			{
				text("Stop and save", {Section});
				consequence = moderationConsequence(Operation::Stop);
				eligible &= view.hostState == hosting::State::Starting || view.hostState == hosting::State::Ready;
			}
			if (!view.hostWorld.empty())
				text("World  /  " + view.hostWorld);
			if (!eligible)
				detail("The server, player or permissions changed. Go back and review the action.");
			else if (!consequence.empty())
				detail(consequence, style::Status::Warning);
			pair(Back, "Cancel", true, Confirm, "Confirm", eligible, Danger);
			return;
		}
		break;
	default: break;
	}
	button(Back, "Back", true, Quiet);
}

void GameUiSample::changeMultiplayerControl(ControlId id)
{
	if (m_screens.top() == Screen::HostOptions)
	{
		if (id == Workers)
			m_mpWorkerChoice = selection(m_mpSecondList);
		if (id == Streaming)
			m_mpStreamingChoice = selection(m_mpThirdList);
		return;
	}
	// The administrative target follows the row selection as an identity
	// (correction F01). A press armed against the previous target belongs to
	// it: it is cancelled so a late release can never act on the new target.
	if (id == AdminPlayers && m_screens.top() == Screen::MultiplayerAdmin && m_mpAdminDisplayed)
	{
		const auto index = static_cast<size_t>(selection(m_mpList));
		const auto next = index < m_mpAdminDisplayed->players.size()
			? m_mpAdminDisplayed->players[index].id : sim::PlayerId{};
		if (next != m_mpAdminTarget)
		{
			m_mpAdminTarget = next;
			cancelPointerPress();
		}
	}
}

void GameUiSample::recordEndpointCopy(bool copied)
{
	m_mpClipboard = ClipboardFeedback{
		copied ? "Endpoint copied to the clipboard." : "Could not copy the endpoint.",
		copied ? style::Status::Ok : style::Status::Error};
}

bool GameUiSample::activateMultiplayerControl(ControlId id)
{
	using A = MultiplayerAction;
	using Op = localcontrol::Operation;
	if (!multiplayerScreen(m_screens.top()))
		return false;
	const auto &view = m_multiplayer;
	const auto base = [&](A action) {
		MultiplayerRequest request;
		request.action = action;
		request.launch = view.launch;
		request.sessionEpoch = view.sessionEpoch;
		return request;
	};
	const auto enqueue = [&](MultiplayerRequest request) {
		if (!m_multiplayerRequest)
			m_multiplayerRequest = std::move(request);
	};
	const auto chooseProfile = [&](A action, std::string value) {
		auto request = base(action);
		request.profile = std::move(value);
		enqueue(std::move(request));
	};
	const auto confirm = [&](MultiplayerRequest request) {
		m_multiplayerConfirm = std::move(request);
		openScreen(Screen::MultiplayerConfirm);
	};
	switch (id)
	{
	case Back: back(); return true;
	case JoinPage: openScreen(Screen::JoinServer); return true;
	case HostPage: openScreen(Screen::HostServer); return true;
	case OptionsPage: openScreen(Screen::HostOptions); return true;
	case ProfilesPage: openScreen(Screen::MultiplayerProfiles); return true;
	case RosterPage: openScreen(Screen::MultiplayerRoster); return true;
	case DiagnosticsPage: openScreen(Screen::MultiplayerDiagnostics); return true;
	case AdminPage: openScreen(Screen::MultiplayerAdmin); return true;
	case AuditPage: openScreen(Screen::MultiplayerAudit); return true;
	case Play: if (view.playable && !view.pending) resetScreens(); return true;
	case Reconnect: m_mpClipboard.reset(); enqueue(base(A::Reconnect)); return true;
	case Disconnect: enqueue(base(A::Disconnect)); return true;
	case Solo: enqueue(base(A::ReturnToSolo)); return true;
	case CopyEndpoint:
		// The clipboard result is real feedback (correction F08): a failed
		// copy must not look like a silent no-op.
		recordEndpointCopy(SDL_SetClipboardText(view.endpoint.c_str()));
		return true;
	case UseFavorite:
		m_mpClipboard.reset();
		setText(m_joinEndpoint, selected(m_mpList));
		m_joinEndpointExplicit = true;
		return true;
	case UseRecent:
		m_mpClipboard.reset();
		setText(m_joinEndpoint, selected(m_mpSecondList));
		m_joinEndpointExplicit = true;
		return true;
	case UseWorld: setText(m_hostWorld, selected(m_mpList)); return true;
	case SelectProfile: chooseProfile(A::SelectProfile, std::string(selected(m_mpList))); return true;
	case CreateProfile: chooseProfile(A::CreateProfile, m_profileName.value()); return true;
	case JoinHost: chooseProfile(A::JoinHost, view.preferences.selectedProfile); return true;
	case StopHost: confirm(base(A::StopHost)); return true;
	case ForceHost: confirm(base(A::ForceStop)); return true;
	case Confirm:
		if (m_multiplayerConfirm)
			enqueue(std::move(*m_multiplayerConfirm));
		back();
		return true;
	case Connect: case Favorite:
	{
		m_mpClipboard.reset();
		auto request = base(id == Connect ? A::Connect : A::Favorite);
		request.join = {m_joinEndpoint.value(), view.preferences.selectedProfile, m_joinSeed.value()};
		enqueue(std::move(request));
		return true;
	}
	case Start:
	{
		auto request = base(A::StartHost);
		auto &options = request.options;
		m_mpError.clear();
		m_mpErrorOnHost = false;
		if (!readInt(m_hostPort, options.port) || !readInt(m_hostSlots, options.playerSlots) ||
			!readInt(m_hostRadius, options.interestRadius))
		{
			m_mpError = "Use whole numbers for port, player slots and interest radius.";
			m_mpErrorOnHost = true;
			return true;
		}
		options.world = m_hostWorld.value();
		options.lan = m_hostLan.value;
		options.address = m_hostBind.value();
		options.workers = workerCounts[static_cast<size_t>(m_mpWorkerChoice)];
		options.streaming = static_cast<hosting::StreamingPreset>(m_mpStreamingChoice);
		request.autoJoin = m_autoJoin.value;
		request.profile = view.preferences.selectedProfile;
		enqueue(std::move(request));
		return true;
	}
	case Refresh: case Kick: case Ban: case Allow: case Role: case Delegate: case Allowlist: case AdminStop:
		break;
	default: return false;
	}

	if (!view.administration || !m_mpAdminDisplayed || view.pending || view.adminPending)
		return true;
	const auto &displayed = *m_mpAdminDisplayed;
	auto request = base(A::Administer);
	AdministrationIntent action;
	action.launch = view.launch;
	action.world = displayed.world;
	action.epoch = displayed.epoch;
	action.role = displayed.role;
	action.allowlist = displayed.allowlist;
	// Targeted actions address the EXPLICIT identity selection (correction
	// F01): with no target chosen nothing is addressed and no request is
	// built — the buttons are disabled; this is the defensive guard.
	const auto target = std::ranges::find(displayed.players, m_mpAdminTarget, &localcontrol::Player::id);
	if (id == Refresh)
		action.operation = Op::List;
	else if (id == Allowlist)
		action.operation = action.allowlist ? Op::DisableAllowlist : Op::EnableAllowlist;
	else if (id == AdminStop)
		action.operation = Op::Stop;
	else
	{
		if (target == displayed.players.end())
			return true;
		action.subject = *target;
		switch (id)
		{
		case Kick: action.operation = Op::Kick; break;
		case Ban: action.operation = action.subject->banned ? Op::Unban : Op::Ban; break;
		case Allow: action.operation = action.subject->allowed ? Op::Unallow : Op::Allow; break;
		case Role: action.operation = action.subject->role == localcontrol::Role::Admin ? Op::RevokeAdmin : Op::GrantAdmin; break;
		case Delegate: action.operation = Op::GrantAdmin; action.profile = selected(m_mpSecondList); break;
		default: return true;
		}
	}
	if (!eligibleAdministration(action, view.launch, *view.administration, view.monitor.get()))
	{
		m_mpError = "The server or selected player changed. Refresh and review the action.";
		return true;
	}
	request.administration = std::move(action);
	if (id == Refresh)
		enqueue(std::move(request));
	else
		confirm(std::move(request));
	return true;
}
