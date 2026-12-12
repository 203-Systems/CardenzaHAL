#pragma once

// Moved to ui/launcher/i18n.h (the 203 Launcher's drawing code, which the system menu and the screenshot's card share);
// this forward stays for a release. CardenzaHAL::SystemMenu::launcher is CardenzaHAL::UI::launcher.
#include "ui/launcher/i18n.h"

namespace CardenzaHAL::SystemMenu {
namespace launcher = UI::launcher;
}
