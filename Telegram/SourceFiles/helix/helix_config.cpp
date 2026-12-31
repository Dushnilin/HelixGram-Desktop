// HelixGram Desktop — persistent configuration store implementation.
#include "helix/helix_config.h"

#include "settings.h"

#include <crl/crl_on_main.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMutexLocker>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>

#include <openssl/rand.h>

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

std::vector<AdFilterRule> Config::DefaultAdFilterRules() {
	return {
		{ u"erid:"_q, false, true },
		{ u"#реклама"_q, false, true },
		{ u"Реклама."_q, false, true },
		{ u"ИНН\\s*\\d{10,12}"_q, true, true },
		{ u"промокод"_q, false, true },
	};
}

rpl::producer<> Config::changes() const {
	return _changes.events();
}

void Config::notifyChanged() {
	const auto app = QCoreApplication::instance();
	if (!app || QThread::currentThread() == app->thread()) {
		_changes.fire({});
	} else {
		crl::on_main([this] {
			_changes.fire({});
		});
	}
}

void Config::loadLocked() {
	if (_loaded) {
		return;
	}
	_loaded = true;
	_data.adFilterRules = DefaultAdFilterRules();

	QFile file(ConfigFilePath());
	if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(file.readAll());
	if (!doc.isObject()) {
		return;
	}
	const auto o = doc.object();

	// Ghost Mode 2.0
	_data.ghostMasterEnabled = o.value(u"ghostMasterEnabled"_q).toBool(_data.ghostMasterEnabled);
	_data.ghostReadReceipts = o.value(u"ghostReadReceipts"_q).toBool(_data.ghostReadReceipts);
	_data.ghostTyping = o.value(u"ghostTyping"_q).toBool(_data.ghostTyping);
	_data.ghostOnline = o.value(u"ghostOnline"_q).toBool(_data.ghostOnline);
	_data.ghostStoryViews = o.value(u"ghostStoryViews"_q).toBool(_data.ghostStoryViews);
	_data.ghostHideChannelViews = o.value(u"ghostHideChannelViews"_q).toBool(_data.ghostHideChannelViews);
	_data.ghostReadContents = o.value(u"ghostReadContents"_q).toBool(_data.ghostReadContents);
	_data.ghostOfflineAfterSend = o.value(u"ghostOfflineAfterSend"_q).toBool(_data.ghostOfflineAfterSend);
	_data.ghostMarkReadAfterSend = o.value(u"ghostMarkReadAfterSend"_q).toBool(_data.ghostMarkReadAfterSend);

	_data.perChatGhostRules.clear();
	const auto ghostObj = o.value(u"perChatGhostRules"_q).toObject();
	for (auto it = ghostObj.begin(); it != ghostObj.end(); ++it) {
		bool ok = false;
		const auto id = it.key().toULongLong(&ok);
		if (ok && id != 0 && it.value().isObject()) {
			const auto ro = it.value().toObject();
			PerChatGhostRule r;
			r.read = ro.value(u"r"_q).toInt(0);
			r.typing = ro.value(u"t"_q).toInt(0);
			r.stories = ro.value(u"s"_q).toInt(0);
			if (!r.isDefault()) {
				_data.perChatGhostRules.insert(id, r);
			}
		}
	}

	_data.saveDeletedMessages = o.value(u"saveDeletedMessages"_q).toBool(_data.saveDeletedMessages);
	_data.saveEditedHistory = o.value(u"saveEditedHistory"_q).toBool(_data.saveEditedHistory);
	_data.enableEditDiff = o.value(u"enableEditDiff"_q).toBool(_data.enableEditDiff);

	// Content Freedom & Media
	_data.allowSaveRestricted = o.value(u"allowSaveRestricted"_q).toBool(_data.allowSaveRestricted);
	_data.smartReuploadForward = o.value(u"smartReuploadForward"_q).toBool(_data.smartReuploadForward);
	_data.smartForwardIncludeSource = o.value(u"smartForwardIncludeSource"_q).toBool(_data.smartForwardIncludeSource);
	_data.allowScreenshotsEverywhere = o.value(u"allowScreenshotsEverywhere"_q).toBool(_data.allowScreenshotsEverywhere);
	_data.allowSaveTtlMedia = o.value(u"allowSaveTtlMedia"_q).toBool(_data.allowSaveTtlMedia);
	_data.autoSaveTtlMedia = o.value(u"autoSaveTtlMedia"_q).toBool(_data.autoSaveTtlMedia);
	_data.blockAllAds = o.value(u"blockAllAds"_q).toBool(_data.blockAllAds);

	// Channel Ad Filter & Guards
	_data.channelAdFilterEnabled = o.value(u"channelAdFilterEnabled"_q).toBool(_data.channelAdFilterEnabled);
	_data.channelAdFilterMode = o.value(u"channelAdFilterMode"_q).toInt(_data.channelAdFilterMode);
	_data.adFilterDefaultsSeeded = o.value(u"adFilterDefaultsSeeded"_q).toBool(false);
	if (o.contains(u"adFilterRules"_q) && o.value(u"adFilterRules"_q).isArray()) {
		_data.adFilterRules.clear();
		for (const auto &v : o.value(u"adFilterRules"_q).toArray()) {
			const auto ro = v.toObject();
			AdFilterRule rule;
			rule.pattern = ro.value(u"pattern"_q).toString().trimmed();
			rule.isRegex = ro.value(u"regex"_q).toBool(false);
			rule.enabled = ro.value(u"enabled"_q).toBool(true);
			if (!rule.pattern.isEmpty()) {
				_data.adFilterRules.push_back(std::move(rule));
			}
		}
	}
	_data.guardConfirmCalls = o.value(u"guardConfirmCalls"_q).toBool(_data.guardConfirmCalls);
	_data.guardConfirmMarkAllRead = o.value(u"guardConfirmMarkAllRead"_q).toBool(_data.guardConfirmMarkAllRead);
	_data.guardConfirmLeaveGroup = o.value(u"guardConfirmLeaveGroup"_q).toBool(_data.guardConfirmLeaveGroup);

	// Voice & Audio
	_data.whisperTranscribeEnabled = o.value(u"whisperTranscribeEnabled"_q).toBool(_data.whisperTranscribeEnabled);
	if (o.contains(u"whisperBaseUrl"_q)) {
		_data.whisperBaseUrl = o.value(u"whisperBaseUrl"_q).toString(_data.whisperBaseUrl);
	}
	_data.whisperApiKey = o.value(u"whisperApiKey"_q).toString();
	if (o.contains(u"whisperModel"_q)) {
		_data.whisperModel = o.value(u"whisperModel"_q).toString(_data.whisperModel);
	}
	_data.skipSilenceEnabled = o.value(u"skipSilenceEnabled"_q).toBool(_data.skipSilenceEnabled);

	// HelixArchive v2
	_data.archiveIncludeDeleted = o.value(u"archiveIncludeDeleted"_q).toBool(_data.archiveIncludeDeleted);
	_data.archiveMaxFileMb = o.value(u"archiveMaxFileMb"_q).toInt(_data.archiveMaxFileMb);
	_data.archiveLastMsgIds.clear();
	const auto lastObj = o.value(u"archiveLastMsgIds"_q).toObject();
	for (auto it = lastObj.begin(); it != lastObj.end(); ++it) {
		const auto id = static_cast<qint64>(it.value().toDouble(0));
		if (id > 0) {
			_data.archiveLastMsgIds.insert(it.key(), id);
		}
	}
	_data.archiveSchedules.clear();
	for (const auto &v : o.value(u"archiveSchedules"_q).toArray()) {
		const auto so = v.toObject();
		ArchiveSchedule sc;
		sc.peerId = so.value(u"peerId"_q).toString().toULongLong();
		sc.peerTitle = so.value(u"peerTitle"_q).toString();
		sc.intervalDays = std::max(1, so.value(u"intervalDays"_q).toInt(7));
		sc.incremental = so.value(u"incremental"_q).toBool(true);
		sc.lastRunSec = static_cast<qint64>(so.value(u"lastRunSec"_q).toDouble(0));
		sc.targetDir = so.value(u"targetDir"_q).toString();
		if (sc.peerId != 0) {
			_data.archiveSchedules.push_back(std::move(sc));
		}
	}

	// AI Suite
	_data.aiSummaryEnabled = o.value(u"aiSummaryEnabled"_q).toBool(_data.aiSummaryEnabled);
	_data.aiComposeEnabled = o.value(u"aiComposeEnabled"_q).toBool(_data.aiComposeEnabled);
	_data.aiVoiceSummaryEnabled = o.value(u"aiVoiceSummaryEnabled"_q).toBool(_data.aiVoiceSummaryEnabled);
	_data.aiFolderDigestEnabled = o.value(u"aiFolderDigestEnabled"_q).toBool(_data.aiFolderDigestEnabled);
	_data.aiLiveTranslateEnabled = o.value(u"aiLiveTranslateEnabled"_q).toBool(_data.aiLiveTranslateEnabled);
	_data.aiLiveTranslateTargetLang = o.value(u"aiLiveTranslateTargetLang"_q).toString();
	if (o.contains(u"aiApiUrl"_q)) {
		_data.aiApiUrl = o.value(u"aiApiUrl"_q).toString(_data.aiApiUrl);
	}
	_data.aiApiKey = o.value(u"aiApiKey"_q).toString(_data.aiApiKey);
	if (o.contains(u"aiModel"_q)) {
		_data.aiModel = o.value(u"aiModel"_q).toString(_data.aiModel);
	}

	// Privacy, Vault, Duress PIN & Metro Blur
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
	_data.duressPinHash = o.value(u"duressPinHash"_q).toString();
	_data.duressPinSalt = o.value(u"duressPinSalt"_q).toString();
	_data.duressClearHistory = o.value(u"duressClearHistory"_q).toBool(false);
	_data.duressHiddenFolderIds.clear();
	for (const auto &v : o.value(u"duressHiddenFolderIds"_q).toArray()) {
		const auto fid = v.toInt(0);
		if (fid != 0) {
			_data.duressHiddenFolderIds.insert(fid);
		}
	}
	_data.metroBlurDefault = o.value(u"metroBlurDefault"_q).toBool(false);

	// Notes, Quick Replies & Bookmarks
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
	_data.quickReplies.clear();
	for (const auto &v : o.value(u"quickReplies"_q).toArray()) {
		const auto qo = v.toObject();
		QuickReplyItem item;
		item.command = qo.value(u"cmd"_q).toString().trimmed();
		item.text = qo.value(u"text"_q).toString();
		if (!item.command.isEmpty() && !item.text.isEmpty()) {
			_data.quickReplies.push_back(std::move(item));
		}
	}
	_data.bookmarks.clear();
	for (const auto &v : o.value(u"bookmarks"_q).toArray()) {
		const auto bo = v.toObject();
		BookmarkItem bm;
		bm.peerId = bo.value(u"peerId"_q).toString().toULongLong();
		bm.msgId = static_cast<qint64>(bo.value(u"msgId"_q).toDouble(0));
		bm.peerTitle = bo.value(u"peerTitle"_q).toString();
		bm.sender = bo.value(u"sender"_q).toString();
		bm.text = bo.value(u"text"_q).toString();
		bm.note = bo.value(u"note"_q).toString();
		for (const auto &tv : bo.value(u"tags"_q).toArray()) {
			const auto t = tv.toString().trimmed();
			if (!t.isEmpty()) {
				bm.tags.append(t);
			}
		}
		bm.createdAt = static_cast<qint64>(bo.value(u"createdAt"_q).toDouble(0));
		if (bm.peerId != 0 && bm.msgId != 0) {
			_data.bookmarks.push_back(std::move(bm));
		}
	}

	// Local MCP Server
	_data.mcpEnabled = o.value(u"mcpEnabled"_q).toBool(false);
	_data.mcpPort = std::clamp(o.value(u"mcpPort"_q).toInt(27182), 1024, 65535);
	_data.mcpToken = o.value(u"mcpToken"_q).toString().trimmed();
	_data.mcpAllowAllChats = o.value(u"mcpAllowAllChats"_q).toBool(false);
	_data.mcpAllowedPeerIds.clear();
	for (const auto &v : o.value(u"mcpAllowedPeerIds"_q).toArray()) {
		bool ok = false;
		const auto id = v.toString().toULongLong(&ok);
		if (ok && id != 0) {
			_data.mcpAllowedPeerIds.insert(id);
		}
	}
	_data.mcpAllowedFolderIds.clear();
	for (const auto &v : o.value(u"mcpAllowedFolderIds"_q).toArray()) {
		const auto fid = v.toInt(0);
		if (fid != 0) {
			_data.mcpAllowedFolderIds.insert(fid);
		}
	}
	_data.mcpAllowWrite = o.value(u"mcpAllowWrite"_q).toBool(false);

	// Updates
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

	// Ghost Mode 2.0
	o.insert(u"ghostMasterEnabled"_q, _data.ghostMasterEnabled);
	o.insert(u"ghostReadReceipts"_q, _data.ghostReadReceipts);
	o.insert(u"ghostTyping"_q, _data.ghostTyping);
	o.insert(u"ghostOnline"_q, _data.ghostOnline);
	o.insert(u"ghostStoryViews"_q, _data.ghostStoryViews);
	o.insert(u"ghostHideChannelViews"_q, _data.ghostHideChannelViews);
	o.insert(u"ghostReadContents"_q, _data.ghostReadContents);
	o.insert(u"ghostOfflineAfterSend"_q, _data.ghostOfflineAfterSend);
	o.insert(u"ghostMarkReadAfterSend"_q, _data.ghostMarkReadAfterSend);
	QJsonObject ghostObj;
	for (auto it = _data.perChatGhostRules.cbegin(); it != _data.perChatGhostRules.cend(); ++it) {
		if (!it.value().isDefault()) {
			QJsonObject ro;
			ro.insert(u"r"_q, it.value().read);
			ro.insert(u"t"_q, it.value().typing);
			ro.insert(u"s"_q, it.value().stories);
			ghostObj.insert(QString::number(it.key()), ro);
		}
	}
	o.insert(u"perChatGhostRules"_q, ghostObj);

	o.insert(u"saveDeletedMessages"_q, _data.saveDeletedMessages);
	o.insert(u"saveEditedHistory"_q, _data.saveEditedHistory);
	o.insert(u"enableEditDiff"_q, _data.enableEditDiff);

	// Content Freedom & Media
	o.insert(u"allowSaveRestricted"_q, _data.allowSaveRestricted);
	o.insert(u"smartReuploadForward"_q, _data.smartReuploadForward);
	o.insert(u"smartForwardIncludeSource"_q, _data.smartForwardIncludeSource);
	o.insert(u"allowScreenshotsEverywhere"_q, _data.allowScreenshotsEverywhere);
	o.insert(u"allowSaveTtlMedia"_q, _data.allowSaveTtlMedia);
	o.insert(u"autoSaveTtlMedia"_q, _data.autoSaveTtlMedia);
	o.insert(u"blockAllAds"_q, _data.blockAllAds);

	// Filters & Guards
	o.insert(u"channelAdFilterEnabled"_q, _data.channelAdFilterEnabled);
	o.insert(u"channelAdFilterMode"_q, _data.channelAdFilterMode);
	o.insert(u"adFilterDefaultsSeeded"_q, true);
	QJsonArray adArr;
	for (const auto &r : _data.adFilterRules) {
		QJsonObject ro;
		ro.insert(u"pattern"_q, r.pattern);
		ro.insert(u"regex"_q, r.isRegex);
		ro.insert(u"enabled"_q, r.enabled);
		adArr.append(ro);
	}
	o.insert(u"adFilterRules"_q, adArr);
	o.insert(u"guardConfirmCalls"_q, _data.guardConfirmCalls);
	o.insert(u"guardConfirmMarkAllRead"_q, _data.guardConfirmMarkAllRead);
	o.insert(u"guardConfirmLeaveGroup"_q, _data.guardConfirmLeaveGroup);

	// Voice & Audio
	o.insert(u"whisperTranscribeEnabled"_q, _data.whisperTranscribeEnabled);
	o.insert(u"whisperBaseUrl"_q, _data.whisperBaseUrl);
	o.insert(u"whisperApiKey"_q, _data.whisperApiKey);
	o.insert(u"whisperModel"_q, _data.whisperModel);
	o.insert(u"skipSilenceEnabled"_q, _data.skipSilenceEnabled);

	// HelixArchive v2
	o.insert(u"archiveIncludeDeleted"_q, _data.archiveIncludeDeleted);
	o.insert(u"archiveMaxFileMb"_q, _data.archiveMaxFileMb);
	QJsonObject lastObj;
	for (auto it = _data.archiveLastMsgIds.cbegin(); it != _data.archiveLastMsgIds.cend(); ++it) {
		lastObj.insert(it.key(), static_cast<double>(it.value()));
	}
	o.insert(u"archiveLastMsgIds"_q, lastObj);
	QJsonArray schedArr;
	for (const auto &sc : _data.archiveSchedules) {
		QJsonObject so;
		so.insert(u"peerId"_q, QString::number(sc.peerId));
		so.insert(u"peerTitle"_q, sc.peerTitle);
		so.insert(u"intervalDays"_q, sc.intervalDays);
		so.insert(u"incremental"_q, sc.incremental);
		so.insert(u"lastRunSec"_q, static_cast<double>(sc.lastRunSec));
		so.insert(u"targetDir"_q, sc.targetDir);
		schedArr.append(so);
	}
	o.insert(u"archiveSchedules"_q, schedArr);

	// AI Suite
	o.insert(u"aiSummaryEnabled"_q, _data.aiSummaryEnabled);
	o.insert(u"aiComposeEnabled"_q, _data.aiComposeEnabled);
	o.insert(u"aiVoiceSummaryEnabled"_q, _data.aiVoiceSummaryEnabled);
	o.insert(u"aiFolderDigestEnabled"_q, _data.aiFolderDigestEnabled);
	o.insert(u"aiLiveTranslateEnabled"_q, _data.aiLiveTranslateEnabled);
	o.insert(u"aiLiveTranslateTargetLang"_q, _data.aiLiveTranslateTargetLang);
	o.insert(u"aiApiUrl"_q, _data.aiApiUrl);
	o.insert(u"aiApiKey"_q, _data.aiApiKey);
	o.insert(u"aiModel"_q, _data.aiModel);

	// Privacy, Vault, Duress & Blur
	o.insert(u"hiddenVaultPin"_q, _data.hiddenVaultPin);
	QJsonArray hiddenArr;
	for (const auto id : _data.hiddenPeerIds) {
		hiddenArr.append(QString::number(id));
	}
	o.insert(u"hiddenPeerIds"_q, hiddenArr);
	o.insert(u"stripExifOnSend"_q, _data.stripExifOnSend);
	o.insert(u"cleanUrlTrackers"_q, _data.cleanUrlTrackers);
	o.insert(u"duressPinHash"_q, _data.duressPinHash);
	o.insert(u"duressPinSalt"_q, _data.duressPinSalt);
	o.insert(u"duressClearHistory"_q, _data.duressClearHistory);
	QJsonArray durFolders;
	for (const auto fid : _data.duressHiddenFolderIds) {
		durFolders.append(fid);
	}
	o.insert(u"duressHiddenFolderIds"_q, durFolders);
	o.insert(u"metroBlurDefault"_q, _data.metroBlurDefault);

	// Notes, Quick Replies & Bookmarks
	o.insert(u"enableContactNotes"_q, _data.enableContactNotes);
	o.insert(u"enableProfileHistory"_q, _data.enableProfileHistory);
	QJsonObject notesObj;
	for (auto it = _data.contactNotes.cbegin(); it != _data.contactNotes.cend(); ++it) {
		notesObj.insert(QString::number(it.key()), it.value());
	}
	o.insert(u"contactNotes"_q, notesObj);
	QJsonArray qrArr;
	for (const auto &item : _data.quickReplies) {
		QJsonObject qo;
		qo.insert(u"cmd"_q, item.command);
		qo.insert(u"text"_q, item.text);
		qrArr.append(qo);
	}
	o.insert(u"quickReplies"_q, qrArr);
	QJsonArray bmArr;
	for (const auto &bm : _data.bookmarks) {
		QJsonObject bo;
		bo.insert(u"peerId"_q, QString::number(bm.peerId));
		bo.insert(u"msgId"_q, static_cast<double>(bm.msgId));
		bo.insert(u"peerTitle"_q, bm.peerTitle);
		bo.insert(u"sender"_q, bm.sender);
		bo.insert(u"text"_q, bm.text);
		bo.insert(u"note"_q, bm.note);
		QJsonArray tags;
		for (const auto &t : bm.tags) {
			tags.append(t);
		}
		bo.insert(u"tags"_q, tags);
		bo.insert(u"createdAt"_q, static_cast<double>(bm.createdAt));
		bmArr.append(bo);
	}
	o.insert(u"bookmarks"_q, bmArr);

	// Local MCP Server
	o.insert(u"mcpEnabled"_q, _data.mcpEnabled);
	o.insert(u"mcpPort"_q, _data.mcpPort);
	o.insert(u"mcpToken"_q, _data.mcpToken);
	o.insert(u"mcpAllowAllChats"_q, _data.mcpAllowAllChats);
	QJsonArray mcpPeers;
	for (const auto id : _data.mcpAllowedPeerIds) {
		mcpPeers.append(QString::number(id));
	}
	o.insert(u"mcpAllowedPeerIds"_q, mcpPeers);
	QJsonArray mcpFolders;
	for (const auto fid : _data.mcpAllowedFolderIds) {
		mcpFolders.append(fid);
	}
	o.insert(u"mcpAllowedFolderIds"_q, mcpFolders);
	o.insert(u"mcpAllowWrite"_q, _data.mcpAllowWrite);

	// Updates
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
	{
		QMutexLocker lock(&_mutex);
		loadLocked();
		mutator(_data);
		saveLocked();
	}
	notifyChanged();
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

void Config::setPerChatGhost(quint64 peerId, const PerChatGhostRule &rule) {
	update([=](ConfigData &d) {
		if (rule.isDefault()) {
			d.perChatGhostRules.remove(peerId);
		} else {
			d.perChatGhostRules.insert(peerId, rule);
		}
	});
}

void Config::setArchiveLastMsgId(const QString &key, qint64 msgId) {
	update([=](ConfigData &d) {
		if (msgId <= 0) {
			d.archiveLastMsgIds.remove(key);
		} else {
			d.archiveLastMsgIds.insert(key, msgId);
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
	root.insert(u"helixAutoSaveTtlMedia"_q, snap.autoSaveTtlMedia);
	root.insert(u"helixBlockAllAds"_q, snap.blockAllAds);
	root.insert(u"helixArchiveIncludeDeleted"_q, snap.archiveIncludeDeleted);
	root.insert(u"helixArchiveMaxFileMb"_q, snap.archiveMaxFileMb);
	root.insert(u"helixAiSummaryEnabled"_q, snap.aiSummaryEnabled);
	root.insert(u"helixAiComposeEnabled"_q, snap.aiComposeEnabled);
	root.insert(u"helixAiVoiceSummaryEnabled"_q, snap.aiVoiceSummaryEnabled);
	root.insert(u"helixAiFolderDigestEnabled"_q, snap.aiFolderDigestEnabled);
	root.insert(u"helixAiLiveTranslateEnabled"_q, snap.aiLiveTranslateEnabled);
	root.insert(u"helixAiLiveTranslateTargetLang"_q, snap.aiLiveTranslateTargetLang);
	root.insert(u"helixHiddenVaultPin"_q, snap.hiddenVaultPin);
	root.insert(u"helixStripExifOnSend"_q, snap.stripExifOnSend);
	root.insert(u"helixCleanUrlTrackers"_q, snap.cleanUrlTrackers);
	root.insert(u"helixEnableContactNotes"_q, snap.enableContactNotes);
	root.insert(u"helixEnableProfileHistory"_q, snap.enableProfileHistory);
	root.insert(u"ghostMasterEnabled"_q, snap.ghostMasterEnabled);
	root.insert(u"ghostReadReceipts"_q, snap.ghostReadReceipts);
	root.insert(u"ghostTyping"_q, snap.ghostTyping);
	root.insert(u"ghostOnline"_q, snap.ghostOnline);
	root.insert(u"ghostStoryViews"_q, snap.ghostStoryViews);
	root.insert(u"ghostHideChannelViews"_q, snap.ghostHideChannelViews);
	root.insert(u"ghostReadContents"_q, snap.ghostReadContents);
	root.insert(u"ghostOfflineAfterSend"_q, snap.ghostOfflineAfterSend);
	root.insert(u"ghostMarkReadAfterSend"_q, snap.ghostMarkReadAfterSend);
	root.insert(u"saveDeletedMessages"_q, snap.saveDeletedMessages);
	root.insert(u"saveEditedHistory"_q, snap.saveEditedHistory);
	root.insert(u"enableEditDiff"_q, snap.enableEditDiff);
	root.insert(u"channelAdFilterEnabled"_q, snap.channelAdFilterEnabled);
	root.insert(u"channelAdFilterMode"_q, snap.channelAdFilterMode);
	root.insert(u"guardConfirmCalls"_q, snap.guardConfirmCalls);
	root.insert(u"guardConfirmMarkAllRead"_q, snap.guardConfirmMarkAllRead);
	root.insert(u"guardConfirmLeaveGroup"_q, snap.guardConfirmLeaveGroup);
	root.insert(u"skipSilenceEnabled"_q, snap.skipSilenceEnabled);
	root.insert(u"metroBlurDefault"_q, snap.metroBlurDefault);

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
		readBool(u"helixAutoSaveTtlMedia"_q, d.autoSaveTtlMedia);
		readBool(u"helixBlockAllAds"_q, d.blockAllAds);
		readBool(u"helixArchiveIncludeDeleted"_q, d.archiveIncludeDeleted);
		if (o.contains(u"helixArchiveMaxFileMb"_q)) {
			d.archiveMaxFileMb = o.value(u"helixArchiveMaxFileMb"_q).toInt(d.archiveMaxFileMb);
		}
		readBool(u"helixAiSummaryEnabled"_q, d.aiSummaryEnabled);
		readBool(u"helixAiComposeEnabled"_q, d.aiComposeEnabled);
		readBool(u"helixAiVoiceSummaryEnabled"_q, d.aiVoiceSummaryEnabled);
		readBool(u"helixAiFolderDigestEnabled"_q, d.aiFolderDigestEnabled);
		readBool(u"helixAiLiveTranslateEnabled"_q, d.aiLiveTranslateEnabled);
		if (o.contains(u"helixAiLiveTranslateTargetLang"_q)) {
			d.aiLiveTranslateTargetLang = o.value(u"helixAiLiveTranslateTargetLang"_q).toString();
		}
		if (o.contains(u"helixHiddenVaultPin"_q)) {
			d.hiddenVaultPin = o.value(u"helixHiddenVaultPin"_q).toString();
		}
		readBool(u"helixStripExifOnSend"_q, d.stripExifOnSend);
		readBool(u"helixCleanUrlTrackers"_q, d.cleanUrlTrackers);
		readBool(u"helixEnableContactNotes"_q, d.enableContactNotes);
		readBool(u"helixEnableProfileHistory"_q, d.enableProfileHistory);
		readBool(u"ghostMasterEnabled"_q, d.ghostMasterEnabled);
		readBool(u"ghostReadReceipts"_q, d.ghostReadReceipts);
		readBool(u"ghostTyping"_q, d.ghostTyping);
		readBool(u"ghostOnline"_q, d.ghostOnline);
		readBool(u"ghostStoryViews"_q, d.ghostStoryViews);
		readBool(u"ghostHideChannelViews"_q, d.ghostHideChannelViews);
		readBool(u"ghostReadContents"_q, d.ghostReadContents);
		readBool(u"ghostOfflineAfterSend"_q, d.ghostOfflineAfterSend);
		readBool(u"ghostMarkReadAfterSend"_q, d.ghostMarkReadAfterSend);
		readBool(u"saveDeletedMessages"_q, d.saveDeletedMessages);
		readBool(u"saveEditedHistory"_q, d.saveEditedHistory);
		readBool(u"enableEditDiff"_q, d.enableEditDiff);
		readBool(u"channelAdFilterEnabled"_q, d.channelAdFilterEnabled);
		if (o.contains(u"channelAdFilterMode"_q)) {
			d.channelAdFilterMode = o.value(u"channelAdFilterMode"_q).toInt(d.channelAdFilterMode);
		}
		readBool(u"guardConfirmCalls"_q, d.guardConfirmCalls);
		readBool(u"guardConfirmMarkAllRead"_q, d.guardConfirmMarkAllRead);
		readBool(u"guardConfirmLeaveGroup"_q, d.guardConfirmLeaveGroup);
		readBool(u"skipSilenceEnabled"_q, d.skipSilenceEnabled);
		readBool(u"metroBlurDefault"_q, d.metroBlurDefault);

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

HELIX_BOOL_GETTER(GhostMasterEnabled, ghostMasterEnabled)
HELIX_BOOL_GETTER(GhostReadReceipts, ghostReadReceipts)
HELIX_BOOL_GETTER(GhostTyping, ghostTyping)
HELIX_BOOL_GETTER(GhostOnline, ghostOnline)
HELIX_BOOL_GETTER(GhostStoryViews, ghostStoryViews)
HELIX_BOOL_GETTER(GhostHideChannelViews, ghostHideChannelViews)
HELIX_BOOL_GETTER(GhostReadContents, ghostReadContents)
HELIX_BOOL_GETTER(GhostOfflineAfterSend, ghostOfflineAfterSend)
HELIX_BOOL_GETTER(GhostMarkReadAfterSend, ghostMarkReadAfterSend)
HELIX_BOOL_GETTER(SaveDeletedMessages, saveDeletedMessages)
HELIX_BOOL_GETTER(SaveEditedHistory, saveEditedHistory)
HELIX_BOOL_GETTER(EnableEditDiff, enableEditDiff)
HELIX_BOOL_GETTER(AllowSaveRestricted, allowSaveRestricted)
HELIX_BOOL_GETTER(SmartReuploadForward, smartReuploadForward)
HELIX_BOOL_GETTER(SmartForwardIncludeSource, smartForwardIncludeSource)
HELIX_BOOL_GETTER(AllowScreenshotsEverywhere, allowScreenshotsEverywhere)
HELIX_BOOL_GETTER(AllowSaveTtlMedia, allowSaveTtlMedia)
HELIX_BOOL_GETTER(AutoSaveTtlMedia, autoSaveTtlMedia)
HELIX_BOOL_GETTER(BlockAllAds, blockAllAds)
HELIX_BOOL_GETTER(ChannelAdFilterEnabled, channelAdFilterEnabled)
HELIX_BOOL_GETTER(GuardConfirmCalls, guardConfirmCalls)
HELIX_BOOL_GETTER(GuardConfirmMarkAllRead, guardConfirmMarkAllRead)
HELIX_BOOL_GETTER(GuardConfirmLeaveGroup, guardConfirmLeaveGroup)
HELIX_BOOL_GETTER(WhisperTranscribeEnabled, whisperTranscribeEnabled)
HELIX_BOOL_GETTER(SkipSilenceEnabled, skipSilenceEnabled)
HELIX_BOOL_GETTER(ArchiveIncludeDeleted, archiveIncludeDeleted)
HELIX_BOOL_GETTER(AiSummaryEnabled, aiSummaryEnabled)
HELIX_BOOL_GETTER(AiComposeEnabled, aiComposeEnabled)
HELIX_BOOL_GETTER(AiVoiceSummaryEnabled, aiVoiceSummaryEnabled)
HELIX_BOOL_GETTER(AiFolderDigestEnabled, aiFolderDigestEnabled)
HELIX_BOOL_GETTER(AiLiveTranslateEnabled, aiLiveTranslateEnabled)
HELIX_BOOL_GETTER(StripExifOnSend, stripExifOnSend)
HELIX_BOOL_GETTER(CleanUrlTrackers, cleanUrlTrackers)
HELIX_BOOL_GETTER(MetroBlurDefault, metroBlurDefault)
HELIX_BOOL_GETTER(EnableContactNotes, enableContactNotes)
HELIX_BOOL_GETTER(EnableProfileHistory, enableProfileHistory)
HELIX_BOOL_GETTER(McpEnabled, mcpEnabled)
HELIX_BOOL_GETTER(McpAllowAllChats, mcpAllowAllChats)
HELIX_BOOL_GETTER(McpAllowWrite, mcpAllowWrite)

#undef HELIX_BOOL_GETTER

PerChatGhostRule Config::PerChatGhost(quint64 peerId) {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.perChatGhostRules.value(peerId);
}

int Config::ChannelAdFilterMode() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.channelAdFilterMode;
}

std::vector<AdFilterRule> Config::AdFilterRules() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.adFilterRules;
}

QString Config::WhisperBaseUrl() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.whisperBaseUrl;
}

QString Config::WhisperApiKey() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.whisperApiKey;
}

QString Config::WhisperModel() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.whisperModel;
}

int Config::ArchiveMaxFileMb() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.archiveMaxFileMb;
}

qint64 Config::ArchiveLastMsgId(const QString &key) {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.archiveLastMsgIds.value(key, 0);
}

QString Config::AiLiveTranslateTargetLang() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.aiLiveTranslateTargetLang;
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

int Config::McpPort() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.mcpPort;
}

QString Config::McpToken() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.mcpToken;
}

QSet<quint64> Config::McpAllowedPeerIds() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.mcpAllowedPeerIds;
}

QSet<int> Config::McpAllowedFolderIds() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return inst._data.mcpAllowedFolderIds;
}

void Config::setPeerMcpAllowed(quint64 peerId, bool allowed) {
	update([=](ConfigData &d) {
		if (allowed) {
			d.mcpAllowedPeerIds.insert(peerId);
		} else {
			d.mcpAllowedPeerIds.remove(peerId);
		}
	});
}

void Config::setFolderMcpAllowed(int folderId, bool allowed) {
	update([=](ConfigData &d) {
		if (allowed) {
			d.mcpAllowedFolderIds.insert(folderId);
		} else {
			d.mcpAllowedFolderIds.remove(folderId);
		}
	});
}

QString Config::ensureMcpToken() {
	QString current = McpToken();
	if (!current.isEmpty()) {
		return current;
	}
	return regenerateMcpToken();
}

QString Config::regenerateMcpToken() {
	unsigned char bytes[20] = {};
	if (RAND_bytes(bytes, sizeof(bytes)) != 1) {
		for (int i = 0; i < static_cast<int>(sizeof(bytes)); ++i) {
			bytes[i] = static_cast<unsigned char>((i * 73 + 41) & 0xFF);
		}
	}
	const auto token = u"hx_"_q + QString::fromLatin1(
		QByteArray(reinterpret_cast<const char*>(bytes), sizeof(bytes)).toHex());
	update([token](ConfigData &d) {
		d.mcpToken = token;
	});
	return token;
}

UpdateChannel Config::GetUpdateChannel() {
	auto &inst = Instance();
	QMutexLocker lock(&inst._mutex);
	inst.loadLocked();
	return static_cast<UpdateChannel>(inst._data.updateChannel);
}

} // namespace Helix
