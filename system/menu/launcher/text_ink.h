#pragma once

// Moved to ui/launcher/text_ink.h (the 203 Launcher's drawing code, which the system menu and the screenshot's card share);
// this forward stays for a release. CardenzaHAL::SystemMenu::launcher is CardenzaHAL::UI::launcher.
#include "ui/launcher/text_ink.h"

namespace CardenzaHAL::SystemMenu {
namespace launcher = UI::launcher;
}
