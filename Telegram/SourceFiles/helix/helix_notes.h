// HelixGram Desktop — local contact/chat notes & local profile change history.
#pragma once

#include <QtCore/QMutex>
#include <QtCore/QString>
#include <vector>

class PeerData;

namespace Window {
class SessionController;
} // namespace Window

namespace Helix {

struct ProfileChangeRecord {
	quint64 peerId = 0;
	QString field; // "name", "username", "bio", "photo"
	QString oldValue;
	QString newValue;
	qint64 timestamp = 0;
};

class ProfileHistoryStore final {
public:
	static ProfileHistoryStore &Instance();

	void recordChange(
		quint64 peerId,
		const QString &field,
		const QString &oldValue,
		const QString &newValue);

	[[nodiscard]] std::vector<ProfileChangeRecord> forPeer(quint64 peerId) const;
	void clearForPeer(quint64 peerId);

private:
	ProfileHistoryStore() = default;
	void ensureLoadedLocked();
	void rewriteDiskLocked() const;
	void appendDiskLocked(const ProfileChangeRecord &rec) const;
	[[nodiscard]] static QString StorePath();

	mutable QMutex _mutex;
	std::vector<ProfileChangeRecord> _records;
	bool _loaded = false;
};

void ShowContactNoteBox(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer);

void ShowProfileHistoryBox(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer);

} // namespace Helix
