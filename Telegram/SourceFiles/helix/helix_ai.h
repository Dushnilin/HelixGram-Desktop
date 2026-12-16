// HelixGram Desktop — AI Suite (Chat Summary with [#id] jump links, AI Compose, API setup).
#pragma once

#include "data/data_msg_id.h"
#include <QtCore/QString>
#include <vector>

class PeerData;

namespace Window {
class SessionController;
} // namespace Window

namespace Helix {

void CompleteAiAsync(
	const QString &systemPrompt,
	const QString &userPrompt,
	Fn<void(QString result, QString error)> callback);

void ShowAiSettingsBox(not_null<Window::SessionController*> controller);

void ShowAiSummaryBox(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer,
	std::vector<FullMsgId> selectedIds = {});

void ShowAiComposeBox(
	not_null<Window::SessionController*> controller,
	const QString &initialText,
	Fn<void(const QString &)> applyText);

} // namespace Helix
