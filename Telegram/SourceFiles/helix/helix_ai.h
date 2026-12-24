// HelixGram Desktop — AI Suite (Chat Summary, Folder Digest, AI Compose, Live Translate).
#pragma once

#include "data/data_msg_id.h"
#include "lang/translate_provider.h"

#include <QtCore/QString>
#include <memory>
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

void ShowFolderDigestBox(
	not_null<Window::SessionController*> controller,
	int filterId,
	const QString &folderTitle);

void ShowAiComposeBox(
	not_null<Window::SessionController*> controller,
	const QString &initialText,
	Fn<void(const QString &)> applyText);

[[nodiscard]] std::unique_ptr<Ui::TranslateProvider> CreateAiTranslateProvider();
void ClearTranslateCache();

} // namespace Helix
