#pragma once

// Moved to ui/launcher/font5x7.h (the 203 Launcher's drawing code, which the system menu and the screenshot's card share);
// this forward stays for a release. CardenzaHAL::SystemMenu::launcher is CardenzaHAL::UI::launcher.
#include "ui/launcher/font5x7.h"

namespace CardenzaHAL::SystemMenu {
namespace launcher = UI::launcher;
}
