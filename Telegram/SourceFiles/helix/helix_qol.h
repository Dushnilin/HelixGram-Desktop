// HelixGram Desktop — Word-by-Word Edit Diff, Quick Reply Snippets & Local Message Bookmarks.
#pragma once

#include "data/data_msg_id.h"
#include "ui/text/text_entity.h"

#include <QtCore/QString>
#include <vector>

class HistoryItem;
class PeerData;
class UserData;

namespace Window {
class SessionController;
} // namespace Window

namespace Helix {

// --- Word-by-Word LCS Edit Diff ---
[[nodiscard]] TextWithEntities BuildWordDiff(
	const QString &oldText,
	const QString &newText);

void ShowMessageEditDiffBox(
	not_null<Window::SessionController*> controller,
	not_null<HistoryItem*> item);

// --- Quick Reply Snippets (/cmd without Premium/Business) ---
[[nodiscard]] QString ExpandQuickReplyTemplate(
	const QString &tpl,
	PeerData *peer,
	UserData *self);

[[nodiscard]] QString ResolveQuickReplyCommand(
	const QString &commandWithSlash,
	PeerData *peer,
	UserData *self);

void ShowQuickRepliesBox(not_null<Window::SessionController*> controller);

// --- Local Message Bookmarks with #tags ---
void ShowAddBookmarkBox(
	not_null<Window::SessionController*> controller,
	not_null<HistoryItem*> item);

void ShowBookmarksBox(not_null<Window::SessionController*> controller);

// --- Unread Navigator & Quick Jump for Folders ---
void JumpToNextUnreadInFolder(
	not_null<Window::SessionController*> controller,
	int filterId);

void ShowUnreadNavigatorBox(
	not_null<Window::SessionController*> controller,
	int filterId,
	const QString &folderTitle = {});

} // namespace Helix
