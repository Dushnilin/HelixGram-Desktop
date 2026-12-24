// HelixGram Desktop — Message/User Inspector, Registration Date Estimator, Sticker Pack ZIP, TTL & Story Save.
#include "helix/helix_inspector.h"

#include "base/call_delayed.h"
#include "base/weak_ptr.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_origin.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_session.h"
#include "data/data_stories.h"
#include "data/data_story.h"
#include "data/data_user.h"
#include "helix/helix_config.h"
#include "helix/helix_version.h"
#include "helix/helix_zip_writer.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "main/main_session.h"
#include "ui/image/image.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/labels.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QSet>
#include <QtCore/QStandardPaths>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtWidgets/QFileDialog>

#include <array>
#include <cmath>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
} // extern "C"

namespace Helix {
namespace {

struct Anchor {
	quint64 id;
	int year;
	int month;
};

constexpr std::array<Anchor, 26> kRegAnchors = {{
	{ 2768409ULL, 2013, 11 },
	{ 7679610ULL, 2014, 1 },
	{ 11538514ULL, 2014, 2 },
	{ 15835244ULL, 2014, 3 },
	{ 23646077ULL, 2014, 5 },
	{ 38015510ULL, 2014, 8 },
	{ 44634663ULL, 2014, 10 },
	{ 54951404ULL, 2015, 1 },
	{ 84000000ULL, 2015, 6 },
	{ 120000000ULL, 2016, 1 },
	{ 195000000ULL, 2016, 9 },
	{ 280000000ULL, 2017, 4 },
	{ 390000000ULL, 2017, 11 },
	{ 510000000ULL, 2018, 6 },
	{ 670000000ULL, 2019, 1 },
	{ 870000000ULL, 2019, 8 },
	{ 1100000000ULL, 2020, 4 },
	{ 1450000000ULL, 2020, 11 },
	{ 1850000000ULL, 2021, 6 },
	{ 2200000000ULL, 2022, 1 },
	{ 5100000000ULL, 2022, 6 },
	{ 5800000000ULL, 2023, 1 },
	{ 6400000000ULL, 2023, 9 },
	{ 7000000000ULL, 2024, 5 },
	{ 7600000000ULL, 2025, 2 },
	{ 8300000000ULL, 2026, 3 },
}};

QString ProbeMediaCodecs(const QString &filePath) {
	if (filePath.isEmpty() || !QFileInfo::exists(filePath)) {
		return {};
	}
	AVFormatContext *fmt = nullptr;
	const auto utf8 = filePath.toUtf8();
	if (avformat_open_input(&fmt, utf8.constData(), nullptr, nullptr) < 0) {
		return {};
	}
	const auto guard = gsl::finally([&] { avformat_close_input(&fmt); });
	if (avformat_find_stream_info(fmt, nullptr) < 0) {
		return {};
	}
	QStringList parts;
	for (unsigned i = 0; i < fmt->nb_streams; ++i) {
		const auto *st = fmt->streams[i];
		const auto *par = st->codecpar;
		const char *name = avcodec_get_name(par->codec_id);
		if (par->codec_type == AVMEDIA_TYPE_VIDEO) {
			parts.append(QString(u"Video: %1 (%2x%3)"_q)
				.arg(QString::fromLatin1(name))
				.arg(par->width)
				.arg(par->height));
		} else if (par->codec_type == AVMEDIA_TYPE_AUDIO) {
			parts.append(QString(u"Audio: %1 (%2 Hz, %3 ch)"_q)
				.arg(QString::fromLatin1(name))
				.arg(par->sample_rate)
				.arg(par->ch_layout.nb_channels));
		}
	}
	if (fmt->bit_rate > 0) {
		parts.append(QString(u"Bitrate: %1 kbps"_q).arg(fmt->bit_rate / 1000));
	}
	return parts.join(u" • "_q);
}

QMutex &TtlSavedMutex() {
	static QMutex m;
	return m;
}

QSet<QPair<quint64, qint64>> &TtlSavedSet() {
	static QSet<QPair<quint64, qint64>> s;
	return s;
}

} // namespace

QString EstimateRegistrationDate(quint64 userId) {
	if (userId == 0) {
		return u"Unknown"_q;
	}
	if (userId <= kRegAnchors.front().id) {
		return Tr(u"Before Nov 2013"_q, u"До нояб. 2013"_q);
	}
	if (userId >= kRegAnchors.back().id) {
		return Tr(u"After Mar 2026"_q, u"После мар. 2026"_q);
	}
	for (size_t i = 1; i < kRegAnchors.size(); ++i) {
		const auto &a = kRegAnchors[i - 1];
		const auto &b = kRegAnchors[i];
		if (userId <= b.id) {
			const double t = static_cast<double>(userId - a.id)
				/ static_cast<double>(b.id - a.id);
			const double mA = a.year * 12.0 + (a.month - 1);
			const double mB = b.year * 12.0 + (b.month - 1);
			const int mEst = static_cast<int>(std::round(mA + t * (mB - mA)));
			const int year = mEst / 12;
			const int month = (mEst % 12) + 1;
			return QString(u"~%1.%2"_q)
				.arg(month, 2, 10, QChar('0'))
				.arg(year);
		}
	}
	return u"Unknown"_q;
}

void ShowMessageInspectorBox(
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item) {
	const auto peer = item->history()->peer;
	const auto from = item->from();
	const auto fid = item->fullId();

	QJsonObject json;
	json.insert(u"msg_id"_q, static_cast<double>(fid.msg.bare));
	json.insert(u"peer_id"_q, QString::number(peer->id.value));
	json.insert(u"peer_title"_q, peer->name());
	json.insert(u"sender_id"_q, QString::number(from->id.value));
	json.insert(u"sender_name"_q, from->name());
	json.insert(u"date_unix"_q, static_cast<double>(item->date()));
	json.insert(u"date_iso"_q, QDateTime::fromSecsSinceEpoch(item->date()).toString(Qt::ISODate));
	json.insert(u"outgoing"_q, item->out());
	json.insert(u"text_length"_q, static_cast<int>(item->originalText().text.size()));
	if (const auto edited = item->Get<HistoryMessageEdited>()) {
		json.insert(u"edit_date"_q, QDateTime::fromSecsSinceEpoch(edited->date).toString(Qt::ISODate));
	}
	if (item->viewsCount() >= 0) {
		json.insert(u"views"_q, item->viewsCount());
	}

	QStringList lines;
	lines.append(QString(u"Message ID: %1"_q).arg(fid.msg.bare));
	lines.append(QString(u"Chat: %1 (ID: %2)"_q).arg(peer->name(), QString::number(peer->id.value)));
	lines.append(QString(u"Sender: %1 (ID: %2)"_q).arg(from->name(), QString::number(from->id.value)));
	if (const auto u = from->asUser()) {
		const auto bareUid = peerToUser(u->id).bare;
		const auto reg = EstimateRegistrationDate(bareUid);
		lines.append(Tr(u"Est. Registration: %1"_q, u"Оценка регистрации: %1"_q).arg(reg));
		json.insert(u"sender_est_registration"_q, reg);
	}
	lines.append(Tr(u"Sent: %1"_q, u"Отправлено: %1"_q).arg(
		QDateTime::fromSecsSinceEpoch(item->date()).toString(u"yyyy-MM-dd HH:mm:ss"_q)));
	if (const auto edited = item->Get<HistoryMessageEdited>()) {
		lines.append(Tr(u"Edited: %1"_q, u"Изменено: %1"_q).arg(
			QDateTime::fromSecsSinceEpoch(edited->date).toString(u"yyyy-MM-dd HH:mm:ss"_q)));
	}
	if (item->viewsCount() >= 0) {
		lines.append(Tr(u"Views: %1"_q, u"Просмотры: %1"_q).arg(item->viewsCount()));
	}
	if (const auto media = item->media()) {
		if (const auto doc = media->document()) {
			lines.append(QString(u"Document ID: %1 • %2 • %3 KB"_q)
				.arg(doc->id)
				.arg(doc->mimeString())
				.arg(doc->size / 1024));
			json.insert(u"document_id"_q, QString::number(doc->id));
			json.insert(u"mime"_q, doc->mimeString());
			json.insert(u"size_bytes"_q, static_cast<double>(doc->size));
			if (doc->dimensions.isValid()) {
				lines.append(QString(u"Dimensions: %1x%2"_q)
					.arg(doc->dimensions.width())
					.arg(doc->dimensions.height()));
			}
			const auto path = doc->filepath(true);
			const auto codecs = ProbeMediaCodecs(path);
			if (!codecs.isEmpty()) {
				lines.append(Tr(u"Streams: %1"_q, u"Потоки FFmpeg: %1"_q).arg(codecs));
				json.insert(u"ffmpeg_streams"_q, codecs);
			}
		} else if (const auto photo = media->photo()) {
			lines.append(QString(u"Photo ID: %1"_q).arg(photo->id));
			json.insert(u"photo_id"_q, QString::number(photo->id));
		}
		if (media->ttlSeconds() > 0) {
			lines.append(Tr(u"TTL: %1 sec"_q, u"Таймер TTL: %1 сек"_q).arg(media->ttlSeconds()));
		}
	}
	const auto entitiesCount = item->originalText().entities.size();
	if (entitiesCount > 0) {
		lines.append(Tr(u"Text entities: %1"_q, u"Форматирование (entities): %1"_q).arg(entitiesCount));
	}

	const auto summary = lines.join('\n');
	const auto jsonText = QString::fromUtf8(QJsonDocument(json).toJson(QJsonDocument::Indented));

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"Message Inspector"_q,
			u"Инспектор сообщения"_q)));

		const auto lbl = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(summary),
			st::boxLabel));
		lbl->setSelectable(true);

		box->addLeftButton(rpl::single(Tr(u"Copy JSON"_q, u"Копировать JSON"_q)), [=] {
			QGuiApplication::clipboard()->setText(jsonText);
			controller->showToast(Tr(u"Inspector JSON copied"_q, u"JSON инспектора скопирован"_q));
		});
		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

void ShowUserInspectorBox(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	QJsonObject json;
	QStringList lines;

	lines.append(QString(u"Name: %1"_q).arg(peer->name()));
	lines.append(QString(u"Internal Peer ID: %1"_q).arg(peer->id.value));
	json.insert(u"name"_q, peer->name());
	json.insert(u"peer_id"_q, QString::number(peer->id.value));

	if (!peer->username().isEmpty()) {
		lines.append(u"Username: @"_q + peer->username());
		json.insert(u"username"_q, peer->username());
	}

	if (const auto user = peer->asUser()) {
		const auto bareId = peerToUser(user->id).bare;
		const auto reg = EstimateRegistrationDate(bareId);
		lines.append(QString(u"User ID: %1"_q).arg(bareId));
		lines.append(Tr(u"Est. Registration: %1"_q, u"Оценка регистрации: %1"_q).arg(reg));
		lines.append(QString(u"Bot: %1 • Verified: %2 • Premium: %3"_q)
			.arg(user->isBot() ? u"Yes"_q : u"No"_q)
			.arg(user->isVerified() ? u"Yes"_q : u"No"_q)
			.arg(user->isPremium() ? u"Yes"_q : u"No"_q));
		json.insert(u"user_id"_q, static_cast<double>(bareId));
		json.insert(u"est_registration"_q, reg);
		json.insert(u"is_bot"_q, user->isBot());
		json.insert(u"is_verified"_q, user->isVerified());
		json.insert(u"is_premium"_q, user->isPremium());
		if (user->isScam() || user->isFake()) {
			lines.append(u"Warning: Marked SCAM/FAKE"_q);
		}
	} else if (const auto channel = peer->asChannel()) {
		const auto bareId = peerToChannel(channel->id).bare;
		lines.append(QString(u"Channel/Group ID: -100%1"_q).arg(bareId));
		lines.append(QString(u"Type: %1 • Broadcast: %2 • Forum: %3"_q)
			.arg(channel->isMegagroup() ? u"Supergroup"_q : u"Channel"_q)
			.arg(channel->isBroadcast() ? u"Yes"_q : u"No"_q)
			.arg(channel->isForum() ? u"Yes"_q : u"No"_q));
		lines.append(QString(u"NoForwards flag: %1"_q)
			.arg((channel->flags() & ChannelDataFlag::NoForwards) ? u"Yes"_q : u"No"_q));
		json.insert(u"channel_id"_q, QString(u"-100%1"_q).arg(bareId));
		json.insert(u"is_megagroup"_q, channel->isMegagroup());
		json.insert(u"is_forum"_q, channel->isForum());
	} else if (const auto chat = peer->asChat()) {
		const auto bareId = peerToChat(chat->id).bare;
		lines.append(QString(u"Basic Group ID: -%1"_q).arg(bareId));
		json.insert(u"chat_id"_q, QString(u"-%1"_q).arg(bareId));
	}

	const auto note = Config::ContactNote(peer->id.value);
	if (!note.isEmpty()) {
		lines.append(Tr(u"Local Note: %1"_q, u"Локальная заметка: %1"_q).arg(note));
		json.insert(u"local_note"_q, note);
	}

	const auto summary = lines.join('\n');
	const auto jsonText = QString::fromUtf8(QJsonDocument(json).toJson(QJsonDocument::Indented));

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"Profile & Chat Inspector"_q,
			u"Инспектор профиля / чата"_q)));

		const auto lbl = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(summary),
			st::boxLabel));
		lbl->setSelectable(true);

		box->addLeftButton(rpl::single(Tr(u"Copy JSON"_q, u"Копировать JSON"_q)), [=] {
			QGuiApplication::clipboard()->setText(jsonText);
			controller->showToast(Tr(u"Inspector JSON copied"_q, u"JSON инспектора скопирован"_q));
		});
		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

void ExportStickerSetToZip(
		not_null<Window::SessionController*> controller,
		const QString &shortName,
		const QString &title,
		std::vector<not_null<DocumentData*>> documents) {
	if (documents.empty()) {
		controller->showToast(Tr(u"Pack is empty"_q, u"Набор пуст"_q));
		return;
	}
	const auto dl = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
	const auto baseName = (shortName.isEmpty() ? u"stickers"_q : shortName) + u"_pack.zip"_q;
	const auto outPath = QFileDialog::getSaveFileName(
		nullptr,
		Tr(u"Export Sticker Pack to ZIP"_q, u"Экспорт стикерпака в ZIP"_q),
		QDir(dl.isEmpty() ? Config::DataDir() : dl).filePath(baseName),
		u"ZIP Archive (*.zip)"_q);
	if (outPath.isEmpty()) {
		return;
	}

	controller->showToast(Tr(
		u"Exporting %1 stickers to ZIP..."_q,
		u"Экспорт %1 стикеров в ZIP..."_q).arg(documents.size()));

	// Trigger download for any missing items first.
	struct PackExportState {
		std::vector<not_null<DocumentData*>> docs;
		std::vector<std::shared_ptr<Data::DocumentMedia>> mediaViews;
		QString outPath;
		QString shortName;
		QString title;
		rpl::lifetime lifetime;
		bool finished = false;
	};
	auto state = std::make_shared<PackExportState>();
	state->docs = std::move(documents);
	state->outPath = outPath;
	state->shortName = shortName;
	state->title = title;

	for (const auto &doc : state->docs) {
		auto view = doc->createMediaView();
		view->automaticLoad(Data::FileOriginStickerSet(0, 0), nullptr);
		state->mediaViews.push_back(std::move(view));
	}

	const auto weakCtrl = base::make_weak(controller);
	const auto tryFinalize = [state, weakCtrl](bool forceWrite) {
		if (state->finished) {
			return;
		}
		int ready = 0;
		for (size_t i = 0; i < state->docs.size(); ++i) {
			const auto &v = state->mediaViews[i];
			const auto path = state->docs[i]->filepath(true);
			if ((v && !v->bytes().isEmpty()) || (!path.isEmpty() && QFileInfo::exists(path))) {
				++ready;
			}
		}
		if (!forceWrite && ready < static_cast<int>(state->docs.size())) {
			return;
		}
		state->finished = true;
		state->lifetime.destroy();

		ZipWriter writer(state->outPath, QString());
		if (!writer.open()) {
			if (const auto c = weakCtrl.get()) {
				c->showToast(Tr(u"Failed to create ZIP"_q, u"Не удалось создать ZIP"_q));
			}
			return;
		}

		QJsonArray itemsArr;
		int savedCount = 0;
		for (size_t i = 0; i < state->docs.size(); ++i) {
			const auto doc = state->docs[i];
			QByteArray bytes;
			if (state->mediaViews[i] && !state->mediaViews[i]->bytes().isEmpty()) {
				bytes = state->mediaViews[i]->bytes();
			} else {
				const auto path = doc->filepath(true);
				if (!path.isEmpty() && QFileInfo::exists(path)) {
					QFile f(path);
					if (f.open(QIODevice::ReadOnly)) {
						bytes = f.readAll();
					}
				}
			}
			if (bytes.isEmpty()) {
				continue;
			}
			QString ext = u"webp"_q;
			const auto mime = doc->mimeString().toLower();
			if (mime.contains(u"tgsticker"_q)) {
				ext = u"tgs"_q;
			} else if (mime.contains(u"webm"_q)) {
				ext = u"webm"_q;
			} else if (mime.contains(u"png"_q)) {
				ext = u"png"_q;
			}
			const auto fileName = QString(u"stickers/%1.%2"_q)
				.arg(i + 1, 3, 10, QChar('0'))
				.arg(ext);
			[[maybe_unused]] const auto added = writer.addEntry(fileName, bytes);
			++savedCount;

			QJsonObject itemObj;
			itemObj.insert(u"index"_q, static_cast<int>(i + 1));
			itemObj.insert(u"file"_q, fileName);
			itemObj.insert(u"document_id"_q, QString::number(doc->id));
			itemObj.insert(u"mime"_q, doc->mimeString());
			if (const auto st = doc->sticker()) {
				itemObj.insert(u"emoji"_q, st->alt);
			}
			itemsArr.append(itemObj);
		}

		QJsonObject manifest;
		manifest.insert(u"app"_q, u"HelixGram Desktop"_q);
		manifest.insert(u"short_name"_q, state->shortName);
		manifest.insert(u"title"_q, state->title);
		manifest.insert(u"total"_q, static_cast<int>(state->docs.size()));
		manifest.insert(u"exported"_q, savedCount);
		manifest.insert(u"items"_q, itemsArr);
		[[maybe_unused]] const auto addedManifest = writer.addEntry(
			u"manifest.json"_q,
			QJsonDocument(manifest).toJson(QJsonDocument::Indented));
		[[maybe_unused]] const auto finished = writer.finish();

		if (const auto c = weakCtrl.get()) {
			c->showToast(Tr(
				u"Exported %1/%2 stickers to ZIP"_q,
				u"Экспортировано %1/%2 стикеров в ZIP"_q)
				.arg(savedCount)
				.arg(state->docs.size()));
		}
	};

	tryFinalize(false);
	if (!state->finished) {
		controller->session().downloaderTaskFinished() | rpl::on_next([=] {
			tryFinalize(false);
		}, state->lifetime);
		// Fallback timeout after 12 seconds so partial packs still export cleanly.
		base::call_delayed(12000, &controller->session(), [=] {
			tryFinalize(true);
		});
	}
}

void AutoSaveTtlItemIfEnabled(not_null<HistoryItem*> item) {
	if (!Config::AutoSaveTtlMedia()) {
		return;
	}
	const auto media = item->media();
	if (!media || media->ttlSeconds() <= 0) {
		return;
	}
	const auto fid = item->fullId();
	{
		QMutexLocker lock(&TtlSavedMutex());
		if (TtlSavedSet().contains({ fid.peer.value, fid.msg.bare })) {
			return;
		}
		TtlSavedSet().insert({ fid.peer.value, fid.msg.bare });
	}

	const auto outDir = QDir(Config::DataDir()).filePath(u"ttl_saved"_q);
	QDir().mkpath(outDir);
	const auto stamp = QDateTime::currentDateTime().toString(u"yyyyMMdd_HHmmss"_q);

	if (const auto photo = media->photo()) {
		const auto view = photo->createMediaView();
		if (view) {
			const auto img = view->image(Data::PhotoSize::Large);
			if (img && !img->isNull()) {
				const auto path = QDir(outDir).filePath(
					QString(u"ttl_%1_%2_%3.jpg"_q)
						.arg(fid.peer.value)
						.arg(fid.msg.bare)
						.arg(stamp));
				img->original().save(path, "JPG", 94);
			}
		}
	} else if (const auto doc = media->document()) {
		const auto src = doc->filepath(true);
		if (!src.isEmpty() && QFileInfo::exists(src)) {
			const auto ext = QFileInfo(src).suffix();
			const auto dst = QDir(outDir).filePath(
				QString(u"ttl_%1_%2_%3.%4"_q)
					.arg(fid.peer.value)
					.arg(fid.msg.bare)
					.arg(stamp)
					.arg(ext.isEmpty() ? u"bin"_q : ext));
			QFile::copy(src, dst);
		}
	}
}

void SaveStoryMediaToDisk(
		not_null<Window::SessionController*> controller,
		not_null<Data::Story*> story) {
	const auto dl = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
	const auto targetDir = dl.isEmpty() ? Config::DataDir() : dl;
	const auto stamp = QDateTime::currentDateTime().toString(u"yyyyMMdd_HHmmss"_q);

	if (const auto photo = story->photo()) {
		const auto view = photo->createMediaView();
		if (view) {
			if (const auto img = view->image(Data::PhotoSize::Large); img && !img->isNull()) {
				const auto out = QDir(targetDir).filePath(
					QString(u"HelixStory_%1_%2.jpg"_q).arg(story->id()).arg(stamp));
				if (img->original().save(out, "JPG", 95)) {
					controller->showToast(Tr(u"Story photo saved"_q, u"Фото истории сохранено"_q));
					return;
				}
			}
		}
	} else if (const auto doc = story->document()) {
		const auto src = doc->filepath(true);
		if (!src.isEmpty() && QFileInfo::exists(src)) {
			const auto out = QDir(targetDir).filePath(
				QString(u"HelixStory_%1_%2.mp4"_q).arg(story->id()).arg(stamp));
			if (QFile::copy(src, out)) {
				controller->showToast(Tr(u"Story video saved"_q, u"Видео истории сохранено"_q));
				return;
			}
		}
		doc->save(Data::FileOriginStory{ story->peer()->id, story->id() },
			QDir(targetDir).filePath(
				QString(u"HelixStory_%1_%2.mp4"_q).arg(story->id()).arg(stamp)));
		controller->showToast(Tr(u"Saving story video..."_q, u"Сохранение видео истории..."_q));
		return;
	}
	controller->showToast(Tr(
		u"Story media is still loading, try again in a second"_q,
		u"Медиа истории ещё загружается, повторите через секунду"_q));
}

} // namespace Helix
