// HelixGram Desktop — Hidden Chats Vault (PIN-unlocked via main search bar).
#pragma once

#include <QtCore/QString>

namespace Window {
class SessionController;
} // namespace Window

namespace Helix {

// Returns true if query matches the configured Vault PIN and opens the Vault dialog.
[[nodiscard]] bool TryHandleSearchVaultPin(
	not_null<Window::SessionController*> controller,
	const QString &query);

void ShowVaultBox(not_null<Window::SessionController*> controller);
void ShowVaultPinBox(not_null<Window::SessionController*> controller);

} // namespace Helix
