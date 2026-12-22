#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace gameui
{

enum class LocaleMode : uint8_t
{
	Default,
	Pseudo,
};

/// Centralized player-facing copy catalog (issue #512).
/// CPU-only and render-independent so headless layout and pseudo-localization
/// tests can validate expanded strings without SDL, Vulkan, or ImGui.
enum class CopyId : uint16_t
{
	HudEmptySlot,
	HudSyncStatus,
	HudSyncActivity,
	HudSyncRecovery,
	HudSessionEnded,
	SettingsControlsTitle,
	SettingsBackToSettings,
	SettingsBackToMenu,
	SettingsKeyboardMouse,
	SettingsControlsHint,
	SettingsDisplayPreview,
	MultiplayerPlay,
	MultiplayerDisconnect,
	MultiplayerCancelConnection,
	MultiplayerReconnect,
	MultiplayerReturnToSolo,
	MultiplayerConnectionSetup,
	MultiplayerLanHint,
	MultiplayerEndpointLabel,
	MultiplayerSeedLabel,
	MultiplayerSwitchServer,
	MultiplayerConnect,
	MultiplayerToggleFavorite,
	MultiplayerCopyEndpoint,
	MultiplayerFavorites,
	MultiplayerUseFavorite,
	MultiplayerRecentEndpoints,
	MultiplayerUseRecent,
	MultiplayerLocalProfiles,
};

inline constexpr std::string_view defaultCopy(CopyId id) noexcept
{
	using enum CopyId;
	switch (id)
	{
	case HudEmptySlot: return "Empty slot";
	case HudSyncStatus: return "Synchronizing session";
	case HudSyncActivity: return "Waiting for the authoritative player, inventory and terrain.";
	case HudSyncRecovery: return "The hotbar returns when the session is ready.";
	case HudSessionEnded: return "The session ended.";
	case SettingsControlsTitle: return "Controls";
	case SettingsBackToSettings: return "Back to settings";
	case SettingsBackToMenu: return "Back to game menu";
	case SettingsKeyboardMouse: return "Keyboard and mouse";
	case SettingsControlsHint: return "Use Up and Down to browse controls.";
	case SettingsDisplayPreview: return "Display preview";
	case MultiplayerPlay: return "Play";
	case MultiplayerDisconnect: return "Disconnect";
	case MultiplayerCancelConnection: return "Cancel connection";
	case MultiplayerReconnect: return "Reconnect";
	case MultiplayerReturnToSolo: return "Return to solo / menu";
	case MultiplayerConnectionSetup: return "Connection setup";
	case MultiplayerLanHint: return "Connect to an IPv4 server over a trusted private LAN or VPN.";
	case MultiplayerEndpointLabel: return "Private IPv4 address and port";
	case MultiplayerSeedLabel: return "Expected world seed (optional)";
	case MultiplayerSwitchServer: return "Switch server or profile";
	case MultiplayerConnect: return "Connect";
	case MultiplayerToggleFavorite: return "Toggle favorite";
	case MultiplayerCopyEndpoint: return "Copy connected endpoint";
	case MultiplayerFavorites: return "Favorites";
	case MultiplayerUseFavorite: return "Use favorite";
	case MultiplayerRecentEndpoints: return "Recent endpoints";
	case MultiplayerUseRecent: return "Use recent endpoint";
	case MultiplayerLocalProfiles: return "Local profiles";
	}
	return {};
}

/// Zero-allocation lookup for the active default locale.
inline constexpr std::string_view copy(CopyId id) noexcept
{
	return defaultCopy(id);
}

/// Deterministic Latin-1 pseudo-localizer for layout and glyph-coverage tests.
/// Converts selected ASCII letters to accented UTF-8 Latin-1 equivalents and
/// appends expansion markers inside brackets (~30% wider than English).
inline std::string pseudoLocalize(std::string_view source)
{
	std::string out;
	out.reserve(source.size() * 2 + 8);
	out.push_back('[');
	for (const char ch : source)
	{
		switch (ch)
		{
		case 'a': out += "\xC3\xA1"; break; // á
		case 'e': out += "\xC3\xA9"; break; // é
		case 'i': out += "\xC3\xAF"; break; // ï
		case 'o': out += "\xC3\xB6"; break; // ö
		case 'u': out += "\xC3\xBC"; break; // ü
		case 'c': out += "\xC3\xA7"; break; // ç
		case 'n': out += "\xC3\xB1"; break; // ñ
		case 'A': out += "\xC3\x81"; break; // Á
		case 'E': out += "\xC3\x89"; break; // É
		default: out.push_back(ch); break;
		}
	}
	const size_t pad = std::max<size_t>(2, source.size() / 4);
	out.push_back(' ');
	out.append(pad, '~');
	out.push_back(']');
	return out;
}

inline std::string localizedCopy(CopyId id, LocaleMode mode = LocaleMode::Default)
{
	const std::string_view base = defaultCopy(id);
	return mode == LocaleMode::Pseudo ? pseudoLocalize(base) : std::string(base);
}

} // namespace gameui
