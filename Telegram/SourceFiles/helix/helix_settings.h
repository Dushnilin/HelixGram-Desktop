// HelixGram Desktop — native Settings sections for HelixGram+ Hub & 6 subsections.
#pragma once

#include "settings/settings_type.h"

namespace Window {
class SessionController;
} // namespace Window

namespace Settings {

[[nodiscard]] Type HelixMainId();
[[nodiscard]] Type HelixGhostPrivacyId();
[[nodiscard]] Type HelixFiltersGuardsId();
[[nodiscard]] Type HelixVoiceMediaId();
[[nodiscard]] Type HelixAiId();
[[nodiscard]] Type HelixMcpId();
[[nodiscard]] Type HelixToolsId();
[[nodiscard]] Type HelixBackupUpdatesId();

} // namespace Settings

namespace Helix {

void ShowSettingsBox(not_null<Window::SessionController*> controller);

} // namespace Helix
