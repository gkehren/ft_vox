#pragma once

#include <string>
#include <vector>

namespace gameui
{
// Native screens submit these intents. Engine validates them against live ownership.
enum class SessionAction
{
	List, Create, Open, Save, Leave, Quit, Retry, Cancel,
	ForceStop, ConfirmFailedQuit
};

struct SessionRequest
{
	SessionAction action{};
	std::string name, seed;
};

struct WorldSummary
{
	int seed{};
	bool hasSeed{};
};

struct WorldCatalog
{
	enum class State { Ready, Loading, Error };
	// Loading and Error publish no names. A bounded but successful scan is
	// Ready, with its limit explained in notice. `details` is parallel to `names`
	// when populated by the scanner (optional for tests constructing catalogs).
	std::vector<std::string> names;
	std::string notice;
	State state{State::Ready};
	std::vector<WorldSummary> details;
};
} // namespace gameui
