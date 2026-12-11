#pragma once

// Moved to ui/launcher/ui_layout.h (the 203 Launcher's drawing code, which the system menu and the screenshot's card share);
// this forward stays for a release. CardenzaHAL::SystemMenu::launcher is CardenzaHAL::UI::launcher.
#include "ui/launcher/ui_layout.h"

namespace CardenzaHAL::SystemMenu {
namespace launcher = UI::launcher;
}
