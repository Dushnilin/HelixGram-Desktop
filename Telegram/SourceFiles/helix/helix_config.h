// HelixGram Desktop — persistent configuration store.
#pragma once

#include <QtCore/QHash>
#include <QtCore/QMutex>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <functional>
#include <vector>

#include <rpl/event_stream.h>

namespace Helix {

enum class UpdateChannel : int {
	Off = 0,
	Release = 1,
	Beta = 2,
};

// 0 = Follow global Ghost setting, 1 = Always Ghost, 2 = Always Normal
struct PerChatGhostRule {
	int read = 0;
	int typing = 0;
	int stories = 0;

	[[nodiscard]] bool isDefault() const {
		return read == 0 && typing == 0 && stories == 0;
	}
};

struct AdFilterRule {
	QString pattern;
	bool isRegex = false;
	bool enabled = true;
};

struct QuickReplyItem {
	QString command; // without leading '/'
	QString text;
};

struct BookmarkItem {
	quint64 peerId = 0;
	qint64 msgId = 0;
	QString peerTitle;
	QString sender;
	QString text;
	QString note;
	QStringList tags;
	qint64 createdAt = 0;
};

struct ArchiveSchedule {
	quint64 peerId = 0;
	QString peerTitle;
	int intervalDays = 7;
	bool incremental = true;
	qint64 lastRunSec = 0;
	QString targetDir;
};

struct ConfigData {
	// Ghost Mode 2.0 & Local History
	bool ghostMasterEnabled = false;
	bool ghostReadReceipts = false;
	bool ghostTyping = false;
	bool ghostOnline = false;
	bool ghostStoryViews = false;
	bool ghostHideChannelViews = true;
	bool ghostReadContents = true;
	bool ghostOfflineAfterSend = true;
	bool ghostMarkReadAfterSend = false;
	QHash<quint64, PerChatGhostRule> perChatGhostRules;
	bool saveDeletedMessages = true;
	bool saveEditedHistory = true;
	bool enableEditDiff = true;

	// Content Freedom & Media
	bool allowSaveRestricted = true;
	bool smartReuploadForward = true;
	bool smartForwardIncludeSource = true;
	bool allowScreenshotsEverywhere = true;
	bool allowSaveTtlMedia = true;
	bool autoSaveTtlMedia = false;
	bool blockAllAds = true;

	// Channel Ad Filter & Anti-Misclick Guards
	bool channelAdFilterEnabled = false;
	int channelAdFilterMode = 1; // 0 = hide completely, 1 = collapse stub
	std::vector<AdFilterRule> adFilterRules;
	bool adFilterDefaultsSeeded = false;
	bool guardConfirmCalls = false;
	bool guardConfirmMarkAllRead = false;
	bool guardConfirmLeaveGroup = false;

	// Voice & Audio
	bool whisperTranscribeEnabled = false;
	QString whisperBaseUrl = u"https://api.groq.com/openai/v1/audio/transcriptions"_q;
	QString whisperApiKey;
	QString whisperModel = u"whisper-large-v3-turbo"_q;
	bool skipSilenceEnabled = false;

	// HelixArchive v2
	bool archiveIncludeDeleted = true;
	int archiveMaxFileMb = 50; // 0 = unlimited
	QHash<QString, qint64> archiveLastMsgIds;
	std::vector<ArchiveSchedule> archiveSchedules;

	// AI Suite
	bool aiSummaryEnabled = true;
	bool aiComposeEnabled = true;
	bool aiVoiceSummaryEnabled = true;
	bool aiFolderDigestEnabled = true;
	bool aiLiveTranslateEnabled = false;
	QString aiLiveTranslateTargetLang;
	QString aiApiUrl = u"https://api.openai.com/v1/chat/completions"_q;
	QString aiApiKey;
	QString aiModel = u"gpt-4o-mini"_q;

	// Privacy, Vault, Duress PIN & Metro Blur
	QString hiddenVaultPin;
	QSet<quint64> hiddenPeerIds;
	bool stripExifOnSend = true;
	bool cleanUrlTrackers = true;
	QString duressPinHash;
	QString duressPinSalt;
	bool duressClearHistory = false;
	QSet<int> duressHiddenFolderIds;
	bool metroBlurDefault = false;

	// Notes, Profile History, Quick Replies & Bookmarks
	bool enableContactNotes = true;
	bool enableProfileHistory = true;
	QHash<quint64, QString> contactNotes;
	std::vector<QuickReplyItem> quickReplies;
	std::vector<BookmarkItem> bookmarks;

	// Local MCP Server (AI Agents)
	bool mcpEnabled = false;
	int mcpPort = 27182;
	QString mcpToken;
	bool mcpAllowAllChats = false;
	QSet<quint64> mcpAllowedPeerIds;
	QSet<int> mcpAllowedFolderIds;
	bool mcpAllowWrite = false;

	// GitHub Auto-Updater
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

	[[nodiscard]] ConfigData snapshot() const;
	void update(const std::function<void(ConfigData &)> &mutator);

	[[nodiscard]] rpl::producer<> changes() const;

	// Ghost Mode 2.0
	[[nodiscard]] static bool GhostMasterEnabled();
	[[nodiscard]] static bool GhostReadReceipts();
	[[nodiscard]] static bool GhostTyping();
	[[nodiscard]] static bool GhostOnline();
	[[nodiscard]] static bool GhostStoryViews();
	[[nodiscard]] static bool GhostHideChannelViews();
	[[nodiscard]] static bool GhostReadContents();
	[[nodiscard]] static bool GhostOfflineAfterSend();
	[[nodiscard]] static bool GhostMarkReadAfterSend();
	[[nodiscard]] static PerChatGhostRule PerChatGhost(quint64 peerId);
	void setPerChatGhost(quint64 peerId, const PerChatGhostRule &rule);

	// Local History & Diff
	[[nodiscard]] static bool SaveDeletedMessages();
	[[nodiscard]] static bool SaveEditedHistory();
	[[nodiscard]] static bool EnableEditDiff();

	// Content Freedom & Media
	[[nodiscard]] static bool AllowSaveRestricted();
	[[nodiscard]] static bool SmartReuploadForward();
	[[nodiscard]] static bool SmartForwardIncludeSource();
	[[nodiscard]] static bool AllowScreenshotsEverywhere();
	[[nodiscard]] static bool AllowSaveTtlMedia();
	[[nodiscard]] static bool AutoSaveTtlMedia();
	[[nodiscard]] static bool BlockAllAds();

	// Filters & Guards
	[[nodiscard]] static bool ChannelAdFilterEnabled();
	[[nodiscard]] static int ChannelAdFilterMode();
	[[nodiscard]] static std::vector<AdFilterRule> AdFilterRules();
	[[nodiscard]] static bool GuardConfirmCalls();
	[[nodiscard]] static bool GuardConfirmMarkAllRead();
	[[nodiscard]] static bool GuardConfirmLeaveGroup();

	// Voice & Audio
	[[nodiscard]] static bool WhisperTranscribeEnabled();
	[[nodiscard]] static QString WhisperBaseUrl();
	[[nodiscard]] static QString WhisperApiKey();
	[[nodiscard]] static QString WhisperModel();
	[[nodiscard]] static bool SkipSilenceEnabled();

	// Archive v2
	[[nodiscard]] static bool ArchiveIncludeDeleted();
	[[nodiscard]] static int ArchiveMaxFileMb();
	[[nodiscard]] static qint64 ArchiveLastMsgId(const QString &key);
	void setArchiveLastMsgId(const QString &key, qint64 msgId);

	// AI Suite
	[[nodiscard]] static bool AiSummaryEnabled();
	[[nodiscard]] static bool AiComposeEnabled();
	[[nodiscard]] static bool AiVoiceSummaryEnabled();
	[[nodiscard]] static bool AiFolderDigestEnabled();
	[[nodiscard]] static bool AiLiveTranslateEnabled();
	[[nodiscard]] static QString AiLiveTranslateTargetLang();
	[[nodiscard]] static QString AiApiUrl();
	[[nodiscard]] static QString AiApiKey();
	[[nodiscard]] static QString AiModel();

	// Privacy, Vault, Duress & Blur
	[[nodiscard]] static QString HiddenVaultPin();
	[[nodiscard]] static bool IsPeerHidden(quint64 peerId);
	[[nodiscard]] static QSet<quint64> HiddenPeerIds();
	[[nodiscard]] static bool StripExifOnSend();
	[[nodiscard]] static bool CleanUrlTrackers();
	[[nodiscard]] static bool MetroBlurDefault();

	// Notes & QoL
	[[nodiscard]] static bool EnableContactNotes();
	[[nodiscard]] static bool EnableProfileHistory();
	[[nodiscard]] static QString ContactNote(quint64 peerId);

	// Local MCP Server
	[[nodiscard]] static bool McpEnabled();
	[[nodiscard]] static int McpPort();
	[[nodiscard]] static QString McpToken();
	[[nodiscard]] static bool McpAllowAllChats();
	[[nodiscard]] static QSet<quint64> McpAllowedPeerIds();
	[[nodiscard]] static QSet<int> McpAllowedFolderIds();
	[[nodiscard]] static bool McpAllowWrite();
	void setPeerMcpAllowed(quint64 peerId, bool allowed);
	void setFolderMcpAllowed(int folderId, bool allowed);
	QString ensureMcpToken();
	QString regenerateMcpToken();

	// Updates
	[[nodiscard]] static UpdateChannel GetUpdateChannel();

	void setPeerHidden(quint64 peerId, bool hidden);
	void setContactNote(quint64 peerId, const QString &note);

	[[nodiscard]] QByteArray exportBackupJson() const;
	bool importBackupJson(const QByteArray &raw);

	[[nodiscard]] static QString DataDir();
	[[nodiscard]] static QString ConfigFilePath();
	[[nodiscard]] static std::vector<AdFilterRule> DefaultAdFilterRules();

private:
	Config();
	void loadLocked();
	void saveLocked() const;
	void notifyChanged();

	mutable QMutex _mutex;
	ConfigData _data;
	bool _loaded = false;
	mutable rpl::event_stream<> _changes;
};

} // namespace Helix
