// HelixGram Desktop — persistent configuration store implementation.
#include "helix/helix_config.h"

#include "settings.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMutexLocker>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>

namespace Helix {
namespace {

constexpr auto kNoteKeyPrefix = "helix_note_";
constexpr auto kVaultKeyPrefix = "helix_vault_";

QString ResolveDataDir() {
	QString base = cWorkingDir();
	if (base.isEmpty()) {
		base = QStandardPaths::writableLocation(
			QStandardPaths::AppDataLocation);
	}
	QDir dir(base);
	const auto path = dir.filePath(u"helix_data"_q);
	QDir().mkpath(path);
	return path;
}

} // namespace

Config::Config() = default;

Config &Config::Instance() {
	static Config instance;
	return instance;
}

QString Config::DataDir() {
	return ResolveDataDir();
}

QString Config::ConfigFilePath() {
	return QDir(ResolveDataDir()).filePath(u"config.json"_q);
}

void Config::loadLocked() {
	if (_loaded) {
		return;
	}
	_loaded = true;
	QFile file(ConfigFilePath());
	if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(file.readAll());
	if (!doc.isObject()) {
		return;
	}
	const auto o = doc.object();
	_data.ghostReadReceipts = o.value(u"ghostReadReceipts"_q).toBool(_data.ghostReadReceipts);
	_data.ghostTyping = o.value(u"ghostTyping"_q).toBool(_data.ghostTyping);
	_data.ghostOnline = o.value(u"ghostOnline"_q).toBool(_data.ghostOnline);
	_data.ghostStoryViews = o.value(u"ghostStoryViews"_q).toBool(_data.ghostStoryViews);
	_data.saveDeletedMessages = o.value(u"saveDeletedMessages"_q).toBool(_data.saveDeletedMessages);
	_data.saveEditedHistory = o.value(u"saveEditedHistory"_q).toBool(_data.saveEditedHistory);

	_data.allowSaveRestricted = o.value(u"allowSaveRestricted"_q).toBool(_data.allowSaveRestricted);
	_data.smartReuploadForward = o.value(u"smartReuploadForward"_q).toBool(_data.smartReuploadForward);
	_data.smartForwardIncludeSource = o.value(u"smartForwardIncludeSource"_q).toBool(_data.smartForwardIncludeSource);
	_data.allowScreenshotsEverywhere = o.value(u"allowScreenshotsEverywhere"_q).toBool(_data.allowScreenshotsEverywhere);
	_data.allowSaveTtlMedia = o.value(u"allowSaveTtlMedia"_q).toBool(_data.allowSaveTtlMedia);
	_data.blockAllAds = o.value(u"blockAllAds"_q).toBool(_data.blockAllAds);

	_data.archiveIncludeDeleted = o.value(u"archiveIncludeDeleted"_q).toBool(_data.archiveIncludeDeleted);
	_data.archiveMaxFileMb = o.value(u"archiveMaxFileMb"_q).toInt(_data.archiveMaxFileMb);

	_data.aiSummaryEnabled = o.value(u"aiSummaryEnabled"_q).toBool(_data.aiSummaryEnabled);
	_data.aiComposeEnabled = o.value(u"aiComposeEnabled"_q).toBool(_data.aiComposeEnabled);
	_data.aiVoiceSummaryEnabled = o.value(u"aiVoiceSummaryEnabled"_q).toBool(_data.aiVoiceSummaryEnabled);
	if (o.contains(u"aiApiUrl"_q)) {
		_data.aiApiUrl = o.value(u"aiApiUrl"_q).toString(_data.aiApiUrl);
	}
	_data.aiApiKey = o.value(u"aiApiKey"_q).toString(_data.aiApiKey);
	if (o.contains(u"aiModel"_q)) {
		_data.aiModel = o.value(u"aiModel"_q).toString(_data.aiModel);
	}

	_data.hiddenVaultPin = o.value(u"hiddenVaultPin"_q).toString();
	_data.hiddenPeerIds.clear();
	for (const auto &v : o.value(u"hiddenPeerIds"_q).toArray()) {
		bool ok = false;
		const auto id = v.toString().toULongLong(&ok);
		if (ok && id != 0) {
			_data.hiddenPeerIds.insert(id);
		}
	}
	_data.stripExifOnSend = o.value(u"stripExifOnSend"_q).toBool(_data.stripExifOnSend);
	_data.cleanUrlTrackers = o.value(u"cleanUrlTrackers"_q).toBool(_data.cleanUrlTrackers);

	_data.enableContactNotes = o.value(u"enableContactNotes"_q).toBool(_data.enableContactNotes);
	_data.enableProfileHistory = o.value(u"enableProfileHistory"_q).toBool(_data.enableProfileHistory);
	_data.contactNotes.clear();
	const auto notesObj = o.value(u"contactNotes"_q).toObject();
	for (auto it = notesObj.begin(); it != notesObj.end(); ++it) {
		bool ok = false;
		const auto id = it.key().toULongLong(&ok);
		const auto text = it.value().toString().trimmed();
		if (ok && id != 0 && !text.isEmpty()) {
			_data.contactNotes.insert(id, text);
		}
	}

	_data.updateChannel = o.value(u"updateChannel"_q).toInt(_data.updateChannel);
	_data.lastUpdateCheckMs = static_cast<qint64>(o.value(u"lastUpdateCheckMs"_q).toDouble(0));
	_data.dismissedUpdateTag = o.value(u"dismissedUpdateTag"_q).toString();
	_data.dismissedUpdateTimeMs = static_cast<qint64>(o.value(u"dismissedUpdateTimeMs"_q).toDouble(0));
	_data.cachedEtagRelease = o.value(u"cachedEtagRelease"_q).toString();
	_data.cachedJsonRelease = o.value(u"cachedJsonRelease"_q).toString();
	_data.cachedEtagBeta = o.value(u"cachedEtagBeta"_q).toString();
	_data.cachedJsonBeta = o.value(u"cachedJsonBeta"_q).toString();
}

void Config::saveLocked() const {
	QJsonObject o;
	o.insert(u"ghostReadReceipts"_q, _data.ghostReadReceipts);
	o.insert(u"ghostTyping"_q, _data.ghostTyping);
	o.insert(u"ghostOnline"_q, _data.ghostOnline);
	o.insert(u"ghostStoryViews"_q, _data.ghostStoryViews);
	o.insert(u"saveDeletedMessages"_q, _data.saveDeletedMessages);
	o.insert(u"saveEditedHistory"_q, _data.saveEditedHistory);

	o.insert(u"allowSaveRestricted"_q, _data.allowSaveRestricted);
	o.insert(u"smartReuploadForward"_q, _data.smartReuploadForward);
	o.insert(u"smartForwardIncludeSource"_q, _data.smartForwardIncludeSource);
	o.insert(u"allowScreenshotsEverywhere"_q, _data.allowScreenshotsEverywhere);
	o.insert(u"allowSaveTtlMedia"_q, _data.allowSaveTtlMedia);
	o.insert(u"blockAllAds"_q, _data.blockAllAds);

	o.insert(u"archiveIncludeDeleted"_q, _data.archiveIncludeDeleted);
	o.insert(u"archiveMaxFileMb"_q, _data.archiveMaxFileMb);

	o.insert(u"aiSummaryEnabled"_q, _data.aiSummaryEnabled);
	o.insert(u"aiComposeEnabled"_q, _data.aiComposeEnabled);
	o.insert(u"aiVoiceSummaryEnabled"_q, _data.aiVoiceSummaryEnabled);
	o.insert(u"aiApiUrl"_q, _data.aiApiUrl);
	o.insert(u"aiApiKey"_q, _data.aiApiKey);
	o.insert(u"aiModel"_q, _data.aiModel);

	o.insert(u"hiddenVaultPin"_q, _data.hiddenVaultPin);
	QJsonArray hiddenArr;
	for (const auto id : _data.hiddenPeerIds) {
		hiddenArr.append(QString::number(id));
	}
	o.insert(u"hiddenPeerIds"_q, hiddenArr);
	o.insert(u"stripExifOnSend"_q, _data.stripExifOnSend);
	o.insert(u"cleanUrlTrackers"_q, _data.cleanUrlTrackers);

	o.insert(u"enableContactNotes"_q, _data.enableContactNotes);
	o.insert(u"enableProfileHistory"_q, _data.enableProfileHistory);
	QJsonObject notesObj;
	for (auto it = _data.contactNotes.cbegin(); it != _data.contactNotes.cend(); ++it) {
		notesObj.insert(QString::number(it.key()), it.value());
	}
	o.insert(u"contactNotes"_q, notesObj);

	o.insert(u"updateChannel"_q, _data.updateChannel);
	o.insert(u"lastUpdateCheckMs"_q, static_cast<double>(_data.lastUpdateCheckMs));
	o.insert(u"dismissedUpdateTag"_q, _data.dismissedUpdateTag);
	o.insert(u"dismissedUpdateTimeMs"_q, static_cast<double>(_data.dismissedUpdateTimeMs));
	o.insert(u"cachedEtagRelease"_q, _data.cachedEtagRelease);
	o.insert(u"cachedJsonRelease"_q, _data.cachedJsonRelease);
	o.insert(u"cachedEtagBeta"_q, _data.cachedEtagBeta);
	o.insert(u"cachedJsonBeta"_q, _data.cachedJsonBeta);

	QSaveFile file(ConfigFilePath());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
		file.commit();
	}
}

ConfigData Config::snapshot() const {
	QMutexLocker lock(&_mutex);
	const_cast<Config*>(this)->loadLocked();
	return _data;
}

void Config::update(const std::function<void(ConfigData &)> &mutator) {
	QMutexLocker lock(&_mutex);
	loadLocked();
	mutator(_data);
	saveLocked();
}

void Config::setPeerHidden(quint64 peerId, bool hidden) {
	update([=](ConfigData &d) {
		if (hidden) {
			d.hiddenPeerIds.insert(peerId);
		} else {
			d.hiddenPeerIds.remove(peerId);
		}
	});
}

void Config::setContactNote(quint64 peerId, const QString &note) {
	const auto trimmed = note.trimmed();
	update([=](ConfigData &d) {
		if (trimmed.isEmpty()) {
			d.contactNotes.remove(peerId);
		} else {
			d.contactNotes.insert(peerId, trimmed);
		}
	});
}

QByteArray Config::exportBackupJson() const {
	const auto snap = snapshot();
	QJsonObject root;
	root.insert(u"format"_q, u"helixgram-sync-v1"_q);
	root.insert(u"helixAllowSaveRestricted"_q, snap.allowSaveRestricted);
	root.insert(u"helixSmartReuploadForward"_q, snap.smartReuploadForward);
	root.insert(u"helixSmartForwardIncludeSource"_q, snap.smartForwardIncludeSource);
	root.insert(u"helixAllowScreenshotsEverywhere"_q, snap.allowScreenshotsEverywhere);
	root.insert(u"helixAllowSaveTtlMedia"_q, snap.allowSaveTtlMedia);
	root.insert(u"helixBlockAllAds"_q, snap.blockAllAds);
	root.insert(u"helixArchiveIncludeDeleted"_q, snap.archiveIncludeDeleted);
	root.insert(u"helixArchiveMaxFileMb"_q, snap.archiveMaxFileMb);
	root.insert(u"helixAiSummaryEnabled"_q, snap.aiSummaryEnabled);
	root.insert(u"helixAiComposeEnabled"_q, snap.aiComposeEnabled);
	root.insert(u"helixAiVoiceSummaryEnabled"_q, snap.aiVoiceSummaryEnabled);
	root.insert(u"helixHiddenVaultPin"_q, snap.hiddenVaultPin);
	root.insert(u"helixStripExifOnSend"_q, snap.stripExifOnSend);
	root.insert(u"helixCleanUrlTrackers"_q, snap.cleanUrlTrackers);
	root.insert(u"helixEnableContactNotes"_q, snap.enableContactNotes);
	root.insert(u"helixEnableProfileHistory"_q, snap.enableProfileHistory);
	root.insert(u"ghostReadReceipts"_q, snap.ghostReadReceipts);
	root.insert(u"ghostTyping"_q, snap.ghostTyping);
	root.insert(u"ghostOnline"_q, snap.ghostOnline);
	root.insert(u"ghostStoryViews"_q, snap.ghostStoryViews);
	root.insert(u"saveDeletedMessages"_q, snap.saveDeletedMessages);
	root.insert(u"saveEditedHistory"_q, snap.saveEditedHistory);

	for (auto it = snap.contactNotes.cbegin(); it != snap.contactNotes.cend(); ++it) {
		root.insert(QString::fromLatin1(kNoteKeyPrefix) + QString::number(it.key()), it.value());
	}
	for (const auto id : snap.hiddenPeerIds) {
		root.insert(QString::fromLatin1(kVaultKeyPrefix) + QString::number(id), true);
	}
	return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool Config::importBackupJson(const QByteArray &raw) {
	const auto doc = QJsonDocument::fromJson(raw);
	if (!doc.isObject()) {
		return false;
	}
	const auto o = doc.object();
	update([&](ConfigData &d) {
		auto readBool = [&](const QString &key, bool &target) {
			if (o.contains(key) && o.value(key).isBool()) {
				target = o.value(key).toBool();
			}
		};
		readBool(u"helixAllowSaveRestricted"_q, d.allowSaveRestricted);
		readBool(u"helixSmartReuploadForward"_q, d.smartReuploadForward);
		readBool(u"helixSmartForwardIncludeSource"_q, d.smartForwardIncludeSource);
		readBool(u"helixAllowScreenshotsEverywhere"_q, d.allowScreenshotsEverywhere);
		readBool(u"helixAllowSaveTtlMedia"_q, d.allowSaveTtlMedia);
		readBool(u"helixBlockAllAds"_q, d.blockAllAds);
		readBool(u"helixArchiveIncludeDeleted"_q, d.archiveIncludeDeleted);
		if (o.contains(u"helixArchiveMaxFileMb"_q)) {
			d.archiveMaxFileMb = o.value(u"helixArchiveMaxFileMb"_q).toInt(d.archiveMaxFileMb);
		}
		readBool(u"helixAiSummaryEnabled"_q, d.aiSummaryEnabled);
		readBool(u"helixAiComposeEnabled"_q, d.aiComposeEnabled);
		readBool(u"helixAiVoiceSummaryEnabled"_q, d.aiVoiceSummaryEnabled);
		if (o.contains(u"helixHiddenVaultPin"_q)) {
			d.hiddenVaultPin = o.value(u"helixHiddenVaultPin"_q).toString();
		}
		readBool(u"helixStripExifOnSend"_q, d.stripExifOnSend);
		readBool(u"helixCleanUrlTrackers"_q, d.cleanUrlTrackers);
		readBool(u"helixEnableContactNotes"_q, d.enableContactNotes);
		readBool(u"helixEnableProfileHistory"_q, d.enableProfileHistory);
		readBool(u"ghostReadReceipts"_q, d.ghostReadReceipts);
		readBool(u"ghostTyping"_q, d.ghostTyping);
		readBool(u"ghostOnline"_q, d.ghostOnline);
		readBool(u"ghostStoryViews"_q, d.ghostStoryViews);
		readBool(u"saveDeletedMessages"_q, d.saveDeletedMessages);
		readBool(u"saveEditedHistory"_q, d.saveEditedHistory);

		const auto notePrefix = QString::fromLatin1(kNoteKeyPrefix);
		const auto vaultPrefix = QString::fromLatin1(kVaultKeyPrefix);
		for (auto it = o.begin(); it != o.end(); ++it) {
			if (it.key().startsWith(notePrefix)) {
				bool ok = false;
				const auto id = it.key().mid(notePrefix.size()).toULongLong(&ok);
				const auto val = it.value().toString().trimmed();
				if (ok && id != 0 && !val.isEmpty()) {
					d.contactNotes.insert(id, val);
				}
			} else if (it.key().startsWith(vaultPrefix) && it.value().toBool(false)) {
				bool ok = false;
				const auto id = it.key().mid(vaultPrefix.size()).toULongLong(&ok);
				if (ok && id != 0) {
					d.hiddenPeerIds.insert(id);
				}
			}
		}
	});
	return true;
}

#define HELIX_BOOL_GETTER(Name, Field) \
bool Config::Name() { \
	auto &inst = Instance(); \
	QMutexLocker lock(&inst._mutex); \
	inst.loadLocked(); \
	return inst._data.Field; \
}

HELIX_BOOL_GETTER(GhostReadReceipts, ghostReadReceipts)
HELIX_BOOL_GETTER(GhostTyping, ghostTyping)
HELIX_BOOL_GETTER(GhostOnline, ghostOnline)
HELIX_BOOL_GETTER(GhostStoryViews, ghostStoryViews)
HELIX_BOOL_GETTER(SaveDeletedMessages, saveDeletedMessages)
HELIX_BOOL_GETTER(SaveEditedHistory, saveEditedHistory)
HELIX_BOOL_GETTER(AllowSaveRestricted, allowSaveRestricted)
HELIX_BOOL_GETTER(SmartReuploadForward, smartReuploadForward)
HELIX_BOOL_GETTER(SmartForwardIncludeSource, smartForwardIncludeSource)
HELIX_BOOL_GETTER(AllowScreenshotsEverywhere, allowScreenshotsEverywhere)
HELIX_BOOL_GETTER(AllowSaveTtlMedia, allowSaveTtlMedia)
HELIX_BOOL_GETTER(BlockAllAds, blockAllAds)
HELIX_BOOL_GETTER(ArchiveIncludeDeleted, archiveIncludeDeleted)
HELIX_BOOL_GETTER(AiSummaryEnabled, aiSummaryEnabled)
HELIX_BOOL_GETTER(AiComposeEnabled, aiComposeEnabled)
HELIX_BOOL_GETTER(AiVoiceSummaryEnabled, aiVoiceSummaryEnabled)
HELIX_BOOL_GETTER(StripExifOnSend, stripExifOnSend)
HELIX_BOOL_GETTER(CleanUrlTrackers, cleanUrlTrackers)
HELIX_BOOL_GETTER(EnableContactNotes, enableContactNotes)
HELIX_BOOL_GETTER(EnableProfileHistory, enableProfileHistory)

#undef HELIX_BOOL_GETTER

int Config::ArchiveMaxFileMb() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.archiveMaxFileMb;
}

QString Config::AiApiUrl() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.aiApiUrl;
}

QString Config::AiApiKey() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.aiApiKey;
}

QString Config::AiModel() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.aiModel;
}

QString Config::HiddenVaultPin() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.hiddenVaultPin;
}

bool Config::IsPeerHidden(quint64 peerId) {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return !inst._data.hiddenVaultPin.isEmpty()
		&& inst._data.hiddenPeerIds.contains(peerId);
}

QSet<quint64> Config::HiddenPeerIds() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.hiddenPeerIds;
}

QString Config::ContactNote(quint64 peerId) {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.contactNotes.value(peerId);
}

UpdateChannel Config::GetUpdateChannel() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return static_cast<UpdateChannel>(inst._data.updateChannel);
}

} // namespace Helix
