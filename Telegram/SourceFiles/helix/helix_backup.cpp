// HelixGram Desktop — Unified Cross-Platform Encrypted Backup (.helixbackup v1, AES-256-GCM).
#include "helix/helix_backup.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "helix/helix_config.h"
#include "helix/helix_version.h"
#include "history/history.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "storage/localimageloader.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_settings.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QStandardPaths>
#include <QtWidgets/QFileDialog>

#include <openssl/evp.h>
#include <openssl/rand.h>

namespace Helix {
namespace {

constexpr int kPbkdf2Iterations = 120000;
constexpr int kSaltBytes = 16;
constexpr int kIvBytes = 12;
constexpr int kKeyBytes = 32;
constexpr int kTagBytes = 16;

QJsonObject BuildInnerPayload(bool includeAiSecrets) {
	const auto snap = Config::Instance().snapshot();
	QJsonObject inner;

	// Cross-platform settings mapped identically to Android helix_* keys.
	QJsonObject s;
	s.insert(u"helix_allow_save_restricted"_q, snap.allowSaveRestricted);
	s.insert(u"helix_smart_reupload_forward"_q, snap.smartReuploadForward);
	s.insert(u"helix_smart_forward_source"_q, snap.smartForwardIncludeSource);
	s.insert(u"helix_allow_screenshots"_q, snap.allowScreenshotsEverywhere);
	s.insert(u"helix_allow_save_ttl"_q, snap.allowSaveTtlMedia);
	s.insert(u"helix_auto_save_ttl"_q, snap.autoSaveTtlMedia);
	s.insert(u"helix_block_all_ads"_q, snap.blockAllAds);
	s.insert(u"helix_archive_include_deleted"_q, snap.archiveIncludeDeleted);
	s.insert(u"helix_archive_max_file_mb"_q, snap.archiveMaxFileMb);
	s.insert(u"helix_ai_summary"_q, snap.aiSummaryEnabled);
	s.insert(u"helix_ai_compose"_q, snap.aiComposeEnabled);
	s.insert(u"helix_ai_voice_summary"_q, snap.aiVoiceSummaryEnabled);
	s.insert(u"helix_ai_folder_digest"_q, snap.aiFolderDigestEnabled);
	s.insert(u"helix_ai_live_translate"_q, snap.aiLiveTranslateEnabled);
	s.insert(u"helix_ai_translate_lang"_q, snap.aiLiveTranslateTargetLang);
	s.insert(u"helix_whisper_enabled"_q, snap.whisperTranscribeEnabled);
	s.insert(u"helix_whisper_url"_q, snap.whisperBaseUrl);
	s.insert(u"helix_whisper_model"_q, snap.whisperModel);
	s.insert(u"helix_skip_silence"_q, snap.skipSilenceEnabled);
	s.insert(u"helix_strip_exif"_q, snap.stripExifOnSend);
	s.insert(u"helix_clean_url_trackers"_q, snap.cleanUrlTrackers);
	s.insert(u"helix_contact_notes"_q, snap.enableContactNotes);
	s.insert(u"helix_profile_history"_q, snap.enableProfileHistory);
	s.insert(u"helix_edit_diff"_q, snap.enableEditDiff);
	s.insert(u"helix_ad_filter_enabled"_q, snap.channelAdFilterEnabled);
	s.insert(u"helix_ad_filter_mode"_q, snap.channelAdFilterMode);
	s.insert(u"helix_guard_calls"_q, snap.guardConfirmCalls);
	s.insert(u"helix_guard_mark_read"_q, snap.guardConfirmMarkAllRead);
	s.insert(u"helix_guard_leave_group"_q, snap.guardConfirmLeaveGroup);
	s.insert(u"helix_metro_blur_default"_q, snap.metroBlurDefault);
	s.insert(u"helix_vault_pin"_q, snap.hiddenVaultPin);
	s.insert(u"ghost_master"_q, snap.ghostMasterEnabled);
	s.insert(u"ghost_read"_q, snap.ghostReadReceipts);
	s.insert(u"ghost_typing"_q, snap.ghostTyping);
	s.insert(u"ghost_online"_q, snap.ghostOnline);
	s.insert(u"ghost_stories"_q, snap.ghostStoryViews);
	s.insert(u"ghost_views"_q, snap.ghostHideChannelViews);
	s.insert(u"ghost_read_contents"_q, snap.ghostReadContents);
	s.insert(u"ghost_offline_after_send"_q, snap.ghostOfflineAfterSend);
	s.insert(u"ghost_mark_read_after_send"_q, snap.ghostMarkReadAfterSend);
	s.insert(u"save_deleted_messages"_q, snap.saveDeletedMessages);
	s.insert(u"save_edited_history"_q, snap.saveEditedHistory);
	inner.insert(u"settings"_q, s);

	if (includeAiSecrets) {
		QJsonObject ai;
		ai.insert(u"whisper_api_key"_q, snap.whisperApiKey);
		ai.insert(u"llm_base_url"_q, snap.aiApiUrl);
		ai.insert(u"llm_model"_q, snap.aiModel);
		ai.insert(u"llm_api_key"_q, snap.aiApiKey);
		inner.insert(u"ai_secrets"_q, ai);
	}

	QJsonObject notes;
	for (auto it = snap.contactNotes.cbegin(); it != snap.contactNotes.cend(); ++it) {
		notes.insert(QString::number(it.key()), it.value());
	}
	inner.insert(u"notes"_q, notes);

	QJsonArray vaultArr;
	for (const auto id : snap.hiddenPeerIds) {
		vaultArr.append(QString::number(id));
	}
	inner.insert(u"vault_dialogs"_q, vaultArr);

	QJsonArray adArr;
	for (const auto &r : snap.adFilterRules) {
		QJsonObject ro;
		ro.insert(u"pattern"_q, r.pattern);
		ro.insert(u"regex"_q, r.isRegex);
		ro.insert(u"enabled"_q, r.enabled);
		adArr.append(ro);
	}
	inner.insert(u"ad_filters"_q, adArr);

	QJsonObject pcg;
	for (auto it = snap.perChatGhostRules.cbegin(); it != snap.perChatGhostRules.cend(); ++it) {
		QJsonObject ro;
		ro.insert(u"read"_q, it.value().read);
		ro.insert(u"typing"_q, it.value().typing);
		ro.insert(u"stories"_q, it.value().stories);
		pcg.insert(QString::number(it.key()), ro);
	}
	inner.insert(u"per_chat_ghost"_q, pcg);

	QJsonArray qrArr;
	for (const auto &q : snap.quickReplies) {
		QJsonObject qo;
		qo.insert(u"command"_q, q.command);
		qo.insert(u"text"_q, q.text);
		qrArr.append(qo);
	}
	inner.insert(u"quick_replies"_q, qrArr);

	QJsonArray bmArr;
	for (const auto &b : snap.bookmarks) {
		QJsonObject bo;
		bo.insert(u"peer_id"_q, QString::number(b.peerId));
		bo.insert(u"msg_id"_q, static_cast<double>(b.msgId));
		bo.insert(u"peer_title"_q, b.peerTitle);
		bo.insert(u"sender"_q, b.sender);
		bo.insert(u"text"_q, b.text);
		bo.insert(u"note"_q, b.note);
		QJsonArray tags;
		for (const auto &t : b.tags) tags.append(t);
		bo.insert(u"tags"_q, tags);
		bo.insert(u"created_at"_q, static_cast<double>(b.createdAt));
		bmArr.append(bo);
	}
	inner.insert(u"bookmarks"_q, bmArr);

	QJsonArray schedArr;
	for (const auto &sc : snap.archiveSchedules) {
		QJsonObject so;
		so.insert(u"peer_id"_q, QString::number(sc.peerId));
		so.insert(u"peer_title"_q, sc.peerTitle);
		so.insert(u"interval_days"_q, sc.intervalDays);
		so.insert(u"incremental"_q, sc.incremental);
		so.insert(u"target_dir"_q, sc.targetDir);
		schedArr.append(so);
	}
	inner.insert(u"archive_schedule"_q, schedArr);

	return inner;
}

} // namespace

QByteArray BuildEncryptedBackup(
		const QString &password,
		bool includeAiSecrets,
		QString &outError) {
	if (password.size() < 4) {
		outError = Tr(
			u"Password must be at least 4 characters"_q,
			u"Пароль должен содержать минимум 4 символа"_q);
		return {};
	}

	const auto inner = BuildInnerPayload(includeAiSecrets);
	const auto plaintext = QJsonDocument(inner).toJson(QJsonDocument::Compact);

	unsigned char salt[kSaltBytes] = {};
	unsigned char iv[kIvBytes] = {};
	unsigned char key[kKeyBytes] = {};
	if (RAND_bytes(salt, kSaltBytes) != 1 || RAND_bytes(iv, kIvBytes) != 1) {
		outError = u"CSPRNG failed"_q;
		return {};
	}
	const auto passUtf8 = password.toUtf8();
	if (PKCS5_PBKDF2_HMAC(
			passUtf8.constData(),
			passUtf8.size(),
			salt,
			kSaltBytes,
			kPbkdf2Iterations,
			EVP_sha256(),
			kKeyBytes,
			key) != 1) {
		outError = u"PBKDF2-HMAC-SHA256 failed"_q;
		return {};
	}

	EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
	if (!ctx) {
		outError = u"Failed to allocate cipher context"_q;
		return {};
	}
	const auto ctxGuard = gsl::finally([&] { EVP_CIPHER_CTX_free(ctx); });

	QByteArray cipherAndTag(plaintext.size() + kTagBytes, '\0');
	int outLen1 = 0;
	int outLen2 = 0;
	if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1
		|| EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, kIvBytes, nullptr) != 1
		|| EVP_EncryptInit_ex(ctx, nullptr, nullptr, key, iv) != 1
		|| EVP_EncryptUpdate(
			ctx,
			reinterpret_cast<unsigned char*>(cipherAndTag.data()),
			&outLen1,
			reinterpret_cast<const unsigned char*>(plaintext.constData()),
			plaintext.size()) != 1
		|| EVP_EncryptFinal_ex(
			ctx,
			reinterpret_cast<unsigned char*>(cipherAndTag.data()) + outLen1,
			&outLen2) != 1
		|| EVP_CIPHER_CTX_ctrl(
			ctx,
			EVP_CTRL_GCM_GET_TAG,
			kTagBytes,
			reinterpret_cast<unsigned char*>(cipherAndTag.data()) + outLen1 + outLen2) != 1) {
		outError = u"AES-256-GCM encryption failed"_q;
		return {};
	}
	cipherAndTag.resize(outLen1 + outLen2 + kTagBytes);

	QJsonObject outer;
	outer.insert(u"format"_q, u"helixbackup"_q);
	outer.insert(u"version"_q, 1);
	outer.insert(u"source"_q, u"desktop"_q);
	outer.insert(u"created_at"_q, QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
	outer.insert(u"kdf"_q, u"pbkdf2-hmac-sha256"_q);
	outer.insert(u"iterations"_q, kPbkdf2Iterations);
	outer.insert(u"salt"_q, QString::fromLatin1(
		QByteArray(reinterpret_cast<const char*>(salt), kSaltBytes).toBase64()));
	outer.insert(u"cipher"_q, u"aes-256-gcm"_q);
	outer.insert(u"iv"_q, QString::fromLatin1(
		QByteArray(reinterpret_cast<const char*>(iv), kIvBytes).toBase64()));
	outer.insert(u"ciphertext"_q, QString::fromLatin1(cipherAndTag.toBase64()));

	return QJsonDocument(outer).toJson(QJsonDocument::Indented);
}

bool RestoreEncryptedBackup(
		const QByteArray &rawBytes,
		const QString &password,
		QString &outSummary,
		QString &outError) {
	const auto doc = QJsonDocument::fromJson(rawBytes);
	if (!doc.isObject()) {
		outError = Tr(u"Invalid .helixbackup file"_q, u"Некорректный файл .helixbackup"_q);
		return false;
	}
	const auto outer = doc.object();
	if (outer.value(u"format"_q).toString() != u"helixbackup"_q) {
		outError = Tr(u"Unsupported backup format"_q, u"Неподдерживаемый формат бэкапа"_q);
		return false;
	}

	const auto iterations = outer.value(u"iterations"_q).toInt(kPbkdf2Iterations);
	const auto salt = QByteArray::fromBase64(outer.value(u"salt"_q).toString().toLatin1());
	const auto iv = QByteArray::fromBase64(outer.value(u"iv"_q).toString().toLatin1());
	const auto combined = QByteArray::fromBase64(outer.value(u"ciphertext"_q).toString().toLatin1());
	if (salt.isEmpty() || iv.isEmpty() || combined.size() < kTagBytes) {
		outError = Tr(u"Corrupted backup payload"_q, u"Повреждённые данные бэкапа"_q);
		return false;
	}

	unsigned char key[kKeyBytes] = {};
	const auto passUtf8 = password.toUtf8();
	if (PKCS5_PBKDF2_HMAC(
			passUtf8.constData(),
			passUtf8.size(),
			reinterpret_cast<const unsigned char*>(salt.constData()),
			salt.size(),
			iterations,
			EVP_sha256(),
			kKeyBytes,
			key) != 1) {
		outError = u"PBKDF2 failed"_q;
		return false;
	}

	const int ctLen = combined.size() - kTagBytes;
	QByteArray plaintext(ctLen, '\0');
	QByteArray tag = combined.right(kTagBytes);

	EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
	if (!ctx) {
		outError = u"Cipher alloc failed"_q;
		return false;
	}
	const auto ctxGuard = gsl::finally([&] { EVP_CIPHER_CTX_free(ctx); });

	int outLen1 = 0;
	int outLen2 = 0;
	const bool ok =
		EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1
		&& EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, iv.size(), nullptr) == 1
		&& EVP_DecryptInit_ex(
			ctx, nullptr, nullptr, key,
			reinterpret_cast<const unsigned char*>(iv.constData())) == 1
		&& EVP_DecryptUpdate(
			ctx,
			reinterpret_cast<unsigned char*>(plaintext.data()),
			&outLen1,
			reinterpret_cast<const unsigned char*>(combined.constData()),
			ctLen) == 1
		&& EVP_CIPHER_CTX_ctrl(
			ctx, EVP_CTRL_GCM_SET_TAG, kTagBytes, tag.data()) == 1
		&& EVP_DecryptFinal_ex(
			ctx,
			reinterpret_cast<unsigned char*>(plaintext.data()) + outLen1,
			&outLen2) == 1;
	if (!ok) {
		outError = Tr(
			u"Wrong password or corrupted backup file"_q,
			u"Неверный пароль или повреждённый файл бэкапа"_q);
		return false;
	}
	plaintext.resize(outLen1 + outLen2);

	const auto innerDoc = QJsonDocument::fromJson(plaintext);
	if (!innerDoc.isObject()) {
		outError = Tr(u"Decrypted JSON is invalid"_q, u"Ошибка чтения расшифрованного JSON"_q);
		return false;
	}
	const auto inner = innerDoc.object();

	int restoredNotes = 0;
	int restoredBookmarks = 0;
	int restoredSnippets = 0;

	Config::Instance().update([&](ConfigData &d) {
		const auto s = inner.value(u"settings"_q).toObject();
		auto rb = [&](const QString &k, bool &dst) {
			if (s.contains(k) && s.value(k).isBool()) dst = s.value(k).toBool();
		};
		rb(u"helix_allow_save_restricted"_q, d.allowSaveRestricted);
		rb(u"helix_smart_reupload_forward"_q, d.smartReuploadForward);
		rb(u"helix_smart_forward_source"_q, d.smartForwardIncludeSource);
		rb(u"helix_allow_screenshots"_q, d.allowScreenshotsEverywhere);
		rb(u"helix_allow_save_ttl"_q, d.allowSaveTtlMedia);
		rb(u"helix_auto_save_ttl"_q, d.autoSaveTtlMedia);
		rb(u"helix_block_all_ads"_q, d.blockAllAds);
		rb(u"helix_archive_include_deleted"_q, d.archiveIncludeDeleted);
		if (s.contains(u"helix_archive_max_file_mb"_q)) {
			d.archiveMaxFileMb = s.value(u"helix_archive_max_file_mb"_q).toInt(d.archiveMaxFileMb);
		}
		rb(u"helix_ai_summary"_q, d.aiSummaryEnabled);
		rb(u"helix_ai_compose"_q, d.aiComposeEnabled);
		rb(u"helix_ai_voice_summary"_q, d.aiVoiceSummaryEnabled);
		rb(u"helix_ai_folder_digest"_q, d.aiFolderDigestEnabled);
		rb(u"helix_ai_live_translate"_q, d.aiLiveTranslateEnabled);
		if (s.contains(u"helix_ai_translate_lang"_q)) {
			d.aiLiveTranslateTargetLang = s.value(u"helix_ai_translate_lang"_q).toString();
		}
		rb(u"helix_whisper_enabled"_q, d.whisperTranscribeEnabled);
		if (s.contains(u"helix_whisper_url"_q) && !s.value(u"helix_whisper_url"_q).toString().isEmpty()) {
			d.whisperBaseUrl = s.value(u"helix_whisper_url"_q).toString();
		}
		if (s.contains(u"helix_whisper_model"_q) && !s.value(u"helix_whisper_model"_q).toString().isEmpty()) {
			d.whisperModel = s.value(u"helix_whisper_model"_q).toString();
		}
		rb(u"helix_skip_silence"_q, d.skipSilenceEnabled);
		rb(u"helix_strip_exif"_q, d.stripExifOnSend);
		rb(u"helix_clean_url_trackers"_q, d.cleanUrlTrackers);
		rb(u"helix_contact_notes"_q, d.enableContactNotes);
		rb(u"helix_profile_history"_q, d.enableProfileHistory);
		rb(u"helix_edit_diff"_q, d.enableEditDiff);
		rb(u"helix_ad_filter_enabled"_q, d.channelAdFilterEnabled);
		if (s.contains(u"helix_ad_filter_mode"_q)) {
			d.channelAdFilterMode = s.value(u"helix_ad_filter_mode"_q).toInt(d.channelAdFilterMode);
		}
		rb(u"helix_guard_calls"_q, d.guardConfirmCalls);
		rb(u"helix_guard_mark_read"_q, d.guardConfirmMarkAllRead);
		rb(u"helix_guard_leave_group"_q, d.guardConfirmLeaveGroup);
		rb(u"helix_metro_blur_default"_q, d.metroBlurDefault);
		if (s.contains(u"helix_vault_pin"_q)) {
			d.hiddenVaultPin = s.value(u"helix_vault_pin"_q).toString();
		}
		rb(u"ghost_master"_q, d.ghostMasterEnabled);
		rb(u"ghost_read"_q, d.ghostReadReceipts);
		rb(u"ghost_typing"_q, d.ghostTyping);
		rb(u"ghost_online"_q, d.ghostOnline);
		rb(u"ghost_stories"_q, d.ghostStoryViews);
		rb(u"ghost_views"_q, d.ghostHideChannelViews);
		rb(u"ghost_read_contents"_q, d.ghostReadContents);
		rb(u"ghost_offline_after_send"_q, d.ghostOfflineAfterSend);
		rb(u"ghost_mark_read_after_send"_q, d.ghostMarkReadAfterSend);
		rb(u"save_deleted_messages"_q, d.saveDeletedMessages);
		rb(u"save_edited_history"_q, d.saveEditedHistory);

		if (inner.contains(u"ai_secrets"_q)) {
			const auto ai = inner.value(u"ai_secrets"_q).toObject();
			if (!ai.value(u"whisper_api_key"_q).toString().isEmpty()) {
				d.whisperApiKey = ai.value(u"whisper_api_key"_q).toString();
			}
			if (!ai.value(u"llm_base_url"_q).toString().isEmpty()) {
				d.aiApiUrl = ai.value(u"llm_base_url"_q).toString();
			}
			if (!ai.value(u"llm_model"_q).toString().isEmpty()) {
				d.aiModel = ai.value(u"llm_model"_q).toString();
			}
			if (!ai.value(u"llm_api_key"_q).toString().isEmpty()) {
				d.aiApiKey = ai.value(u"llm_api_key"_q).toString();
			}
		}

		const auto notes = inner.value(u"notes"_q).toObject();
		for (auto it = notes.begin(); it != notes.end(); ++it) {
			bool okId = false;
			const auto id = it.key().toULongLong(&okId);
			const auto txt = it.value().toString().trimmed();
			if (okId && id != 0 && !txt.isEmpty()) {
				d.contactNotes.insert(id, txt);
				++restoredNotes;
			}
		}

		for (const auto &v : inner.value(u"vault_dialogs"_q).toArray()) {
			bool okId = false;
			const auto id = v.toString().toULongLong(&okId);
			if (okId && id != 0) {
				d.hiddenPeerIds.insert(id);
			}
		}

		if (inner.contains(u"ad_filters"_q) && inner.value(u"ad_filters"_q).isArray()) {
			d.adFilterRules.clear();
			for (const auto &v : inner.value(u"ad_filters"_q).toArray()) {
				const auto ro = v.toObject();
				const auto pat = ro.value(u"pattern"_q).toString().trimmed();
				if (!pat.isEmpty()) {
					d.adFilterRules.push_back({
						pat,
						ro.value(u"regex"_q).toBool(false),
						ro.value(u"enabled"_q).toBool(true),
					});
				}
			}
		}

		const auto pcg = inner.value(u"per_chat_ghost"_q).toObject();
		for (auto it = pcg.begin(); it != pcg.end(); ++it) {
			bool okId = false;
			const auto id = it.key().toULongLong(&okId);
			if (okId && id != 0 && it.value().isObject()) {
				const auto ro = it.value().toObject();
				PerChatGhostRule r;
				r.read = ro.value(u"read"_q).toInt(0);
				r.typing = ro.value(u"typing"_q).toInt(0);
				r.stories = ro.value(u"stories"_q).toInt(0);
				if (!r.isDefault()) {
					d.perChatGhostRules.insert(id, r);
				}
			}
		}

		for (const auto &v : inner.value(u"quick_replies"_q).toArray()) {
			const auto qo = v.toObject();
			const auto cmd = qo.value(u"command"_q).toString().trimmed();
			const auto txt = qo.value(u"text"_q).toString();
			if (!cmd.isEmpty() && !txt.isEmpty()) {
				bool updated = false;
				for (auto &ex : d.quickReplies) {
					if (ex.command.compare(cmd, Qt::CaseInsensitive) == 0) {
						ex.text = txt;
						updated = true;
						break;
					}
				}
				if (!updated) {
					d.quickReplies.push_back({ cmd, txt });
				}
				++restoredSnippets;
			}
		}

		for (const auto &v : inner.value(u"bookmarks"_q).toArray()) {
			const auto bo = v.toObject();
			BookmarkItem bm;
			bm.peerId = bo.value(u"peer_id"_q).toString().toULongLong();
			bm.msgId = static_cast<qint64>(bo.value(u"msg_id"_q).toDouble(0));
			bm.peerTitle = bo.value(u"peer_title"_q).toString();
			bm.sender = bo.value(u"sender"_q).toString();
			bm.text = bo.value(u"text"_q).toString();
			bm.note = bo.value(u"note"_q).toString();
			for (const auto &tv : bo.value(u"tags"_q).toArray()) {
				const auto t = tv.toString().trimmed();
				if (!t.isEmpty()) bm.tags.append(t);
			}
			bm.createdAt = static_cast<qint64>(bo.value(u"created_at"_q).toDouble(0));
			if (bm.peerId != 0 && bm.msgId != 0) {
				d.bookmarks.push_back(std::move(bm));
				++restoredBookmarks;
			}
		}
	});

	const auto src = outer.value(u"source"_q).toString(u"unknown"_q);
	outSummary = Tr(
		u"Restored from %1 backup: %2 notes, %3 snippets, %4 bookmarks."_q,
		u"Восстановлено из бэкапа (%1): заметок — %2, шаблонов — %3, закладок — %4."_q)
		.arg(src)
		.arg(restoredNotes)
		.arg(restoredSnippets)
		.arg(restoredBookmarks);
	return true;
}

void ShowEncryptedBackupBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"Encrypted Backup (.helixbackup)"_q,
			u"Зашифрованный бэкап (.helixbackup)"_q)));

		const auto content = box->verticalLayout();
		box->addRow(object_ptr<Ui::FlatLabel>(
			content,
			rpl::single(Tr(
				u"AES-256-GCM + PBKDF2-HMAC-SHA256 (120k) encrypted container, 100% compatible between HelixGram Android and HelixGram Desktop."_q,
				u"Зашифрованный контейнер AES-256-GCM + PBKDF2-HMAC-SHA256 (120 000 итераций), полностью совместимый между HelixGram Android и Desktop."_q)),
			st::boxLabel));
		Ui::AddSkip(content);

		const auto passField = box->addRow(object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(Tr(u"Backup encryption password (4+ chars)"_q, u"Пароль шифрования бэкапа (от 4 символов)"_q)),
			QString()));
		const auto includeKeysCb = box->addRow(object_ptr<Ui::Checkbox>(
			content,
			Tr(u"Include AI & Whisper API keys"_q, u"Включить API-ключи AI и Whisper"_q),
			false));
		const auto sendToSavedCb = box->addRow(object_ptr<Ui::Checkbox>(
			content,
			Tr(u"Also send backup file to Saved Messages"_q, u"Также отправить файл в «Избранное»"_q),
			false));

		Ui::AddSkip(content);
		Settings::AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Export Encrypted .helixbackup..."_q, u"Экспортировать .helixbackup..."_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			const auto pwd = passField->getLastText();
			QString err;
			const auto bytes = BuildEncryptedBackup(pwd, includeKeysCb->checked(), err);
			if (bytes.isEmpty()) {
				controller->showToast(err);
				return;
			}
			const auto dl = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
			const auto stamp = QDateTime::currentDateTime().toString(u"yyyyMMdd_HHmm"_q);
			const auto defaultFile = QDir(dl.isEmpty() ? Config::DataDir() : dl)
				.filePath(QString(u"helixgram_%1.helixbackup"_q).arg(stamp));
			const auto path = QFileDialog::getSaveFileName(
				box,
				Tr(u"Save Encrypted Backup"_q, u"Сохранить зашифрованный бэкап"_q),
				defaultFile,
				u"HelixGram Backup (*.helixbackup);;All (*.*)"_q);
			if (path.isEmpty()) {
				return;
			}
			QFile f(path);
			if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				controller->showToast(Tr(u"Cannot write file"_q, u"Не удалось записать файл"_q));
				return;
			}
			f.write(bytes);
			f.close();

			if (sendToSavedCb->checked()) {
				const auto self = controller->session().user();
				const auto history = controller->session().data().history(self);
				Api::SendAction action(history);
				controller->session().api().sendFile(bytes, SendMediaType::File, action);
			}
			controller->showToast(Tr(
				u"Encrypted backup saved!"_q,
				u"Зашифрованный бэкап сохранён!"_q));
		});

		Settings::AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Import Encrypted .helixbackup..."_q, u"Импортировать .helixbackup..."_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			const auto pwd = passField->getLastText();
			if (pwd.isEmpty()) {
				controller->showToast(Tr(
					u"Enter the backup password above first"_q,
					u"Сначала введите пароль бэкапа в поле выше"_q));
				return;
			}
			const auto path = QFileDialog::getOpenFileName(
				box,
				Tr(u"Open .helixbackup File"_q, u"Выберите файл .helixbackup"_q),
				QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
				u"HelixGram Backup (*.helixbackup *.json);;All (*.*)"_q);
			if (path.isEmpty()) {
				return;
			}
			QFile f(path);
			if (!f.open(QIODevice::ReadOnly)) {
				controller->showToast(Tr(u"Cannot read file"_q, u"Не удалось прочитать файл"_q));
				return;
			}
			QString summary, err;
			if (!RestoreEncryptedBackup(f.readAll(), pwd, summary, err)) {
				controller->showToast(err);
				return;
			}
			controller->showToast(summary);
			box->closeBox();
		});

		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

} // namespace Helix
