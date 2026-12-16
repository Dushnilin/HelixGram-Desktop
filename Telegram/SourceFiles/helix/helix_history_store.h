// HelixGram Desktop — local deleted & edited message history store + global feed UI.
#pragma once

#include "data/data_msg_id.h"

#include <QtCore/QMutex>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <vector>

class HistoryItem;

namespace Window {
class SessionController;
} // namespace Window

namespace Helix {

struct HistoryEvent {
	enum class Kind {
		Deleted = 0,
		Edited = 1,
	};
	Kind kind = Kind::Deleted;
	quint64 peerId = 0;
	qint64 msgId = 0;
	QString peerTitle;
	QString senderName;
	qint64 messageDate = 0;
	qint64 eventDate = 0;
	QString text;
};

class HistoryStore final {
public:
	static HistoryStore &Instance();

	void recordDeleted(not_null<HistoryItem*> item);
	void recordEdited(
		not_null<HistoryItem*> item,
		const QString &previousText,
		TimeId editDate);

	[[nodiscard]] bool isMarkedDeleted(FullMsgId id) const;
	[[nodiscard]] std::vector<HistoryEvent> query(
		int filterKind, // -1 = all, 0 = deleted, 1 = edited
		const QString &searchQuery,
		quint64 filterPeerId = 0,
		int limit = 250) const;
	[[nodiscard]] std::vector<HistoryEvent> forPeer(quint64 peerId) const;
	void clearAll();

private:
	HistoryStore() = default;
	void ensureLoadedLocked();
	void appendToDiskLocked(const HistoryEvent &ev) const;
	[[nodiscard]] static QString StorePath();

	mutable QMutex _mutex;
	std::vector<HistoryEvent> _events;
	QSet<QPair<quint64, qint64>> _deletedSet;
	bool _loaded = false;
};

void ShowDeletedFeedBox(not_null<Window::SessionController*> controller);

} // namespace Helix
