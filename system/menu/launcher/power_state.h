#pragma once

// Moved to ui/launcher/power_state.h (the 203 Launcher's drawing code, which the system menu and the screenshot's card share);
// this forward stays for a release. CardenzaHAL::SystemMenu::launcher is CardenzaHAL::UI::launcher.
#include "ui/launcher/power_state.h"

namespace CardenzaHAL::SystemMenu {
namespace launcher = UI::launcher;
}
