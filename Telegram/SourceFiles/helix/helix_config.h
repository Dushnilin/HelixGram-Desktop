// HelixGram Desktop — persistent configuration store (JSON, Android-compatible export/import).
#pragma once

#include <QtCore/QHash>
#include <QtCore/QMutex>
#include <QtCore/QSet>
#include <QtCore/QString>

namespace Helix {

enum class UpdateChannel : int {
	Off = 0,
	Release = 1,
	Beta = 2,
};

struct ConfigData {
	// Ghost Mode & local history
	bool ghostReadReceipts = false;
	bool ghostTyping = false;
	bool ghostOnline = false;
	bool ghostStoryViews = false;
	bool saveDeletedMessages = true;
	bool saveEditedHistory = true;

	// Block 1: Content Freedom
	bool allowSaveRestricted = true;
	bool smartReuploadForward = true;
	bool smartForwardIncludeSource = true;
	bool allowScreenshotsEverywhere = true;
	bool allowSaveTtlMedia = true;
	bool blockAllAds = true;

	// Block 2: HelixArchive
	bool archiveIncludeDeleted = true;
	int archiveMaxFileMb = 50;

	// Block 3: AI Suite
	bool aiSummaryEnabled = true;
	bool aiComposeEnabled = true;
	bool aiVoiceSummaryEnabled = true;
	QString aiApiUrl = u"https://api.openai.com/v1/chat/completions"_q;
	QString aiApiKey;
	QString aiModel = u"gpt-4o-mini"_q;

	// Block 4: Privacy & Control
	QString hiddenVaultPin;
	QSet<quint64> hiddenPeerIds;
	bool stripExifOnSend = true;
	bool cleanUrlTrackers = true;

	// Block 5: Power User QoL
	bool enableContactNotes = true;
	bool enableProfileHistory = true;
	QHash<quint64, QString> contactNotes;

	// GitHub Releases Auto-Updater
	int updateChannel = static_cast<int>(UpdateChannel::Release);
	qint64 lastUpdateCheckMs = 0;
	QString dismissedUpdateTag;
	qint64 dismissedUpdateTimeMs = 0;
	QString cachedEtagRelease;
	QString cachedJsonRelease;
	QString cachedEtagBeta;
	QString cachedJsonBeta;
};

class Config final {
public:
	static Config &Instance();

	[[nodiscard]] static QString DataDir();
	[[nodiscard]] static QString ConfigFilePath();

	[[nodiscard]] ConfigData snapshot() const;

	// Fast thread-safe getters for hot hooks
	[[nodiscard]] static bool GhostReadReceipts();
	[[nodiscard]] static bool GhostTyping();
	[[nodiscard]] static bool GhostOnline();
	[[nodiscard]] static bool GhostStoryViews();
	[[nodiscard]] static bool SaveDeletedMessages();
	[[nodiscard]] static bool SaveEditedHistory();

	[[nodiscard]] static bool AllowSaveRestricted();
	[[nodiscard]] static bool SmartReuploadForward();
	[[nodiscard]] static bool SmartForwardIncludeSource();
	[[nodiscard]] static bool AllowScreenshotsEverywhere();
	[[nodiscard]] static bool AllowSaveTtlMedia();
	[[nodiscard]] static bool BlockAllAds();

	[[nodiscard]] static bool ArchiveIncludeDeleted();
	[[nodiscard]] static int ArchiveMaxFileMb();

	[[nodiscard]] static bool AiSummaryEnabled();
	[[nodiscard]] static bool AiComposeEnabled();
	[[nodiscard]] static bool AiVoiceSummaryEnabled();
	[[nodiscard]] static QString AiApiUrl();
	[[nodiscard]] static QString AiApiKey();
	[[nodiscard]] static QString AiModel();

	[[nodiscard]] static QString HiddenVaultPin();
	[[nodiscard]] static bool IsPeerHidden(quint64 peerId);
	[[nodiscard]] static QSet<quint64> HiddenPeerIds();
	[[nodiscard]] static bool StripExifOnSend();
	[[nodiscard]] static bool CleanUrlTrackers();

	[[nodiscard]] static bool EnableContactNotes();
	[[nodiscard]] static bool EnableProfileHistory();
	[[nodiscard]] static QString ContactNote(quint64 peerId);

	[[nodiscard]] static UpdateChannel GetUpdateChannel();

	// Mutators (persist automatically)
	void update(const std::function<void(ConfigData &)> &mutator);
	void setPeerHidden(quint64 peerId, bool hidden);
	void setContactNote(quint64 peerId, const QString &note);

	// Portable JSON backup (compatible with HelixGram Android notes/settings export)
	[[nodiscard]] QByteArray exportBackupJson() const;
	[[nodiscard]] bool importBackupJson(const QByteArray &raw);

private:
	Config();
	void loadLocked();
	void saveLocked() const;

	mutable QMutex _mutex;
	ConfigData _data;
	bool _loaded = false;
};

} // namespace Helix
