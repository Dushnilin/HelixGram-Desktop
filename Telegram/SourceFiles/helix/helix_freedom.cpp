// HelixGram Desktop — Content Freedom implementation.
#include "helix/helix_freedom.h"

#include "api/api_common.h"
#include "api/api_sending.h"
#include "apiwrap.h"
#include "data/data_document.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "helix/helix_config.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"

#include <QtCore/QBuffer>
#include <QtCore/QSet>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtGui/QImage>

namespace Helix {
namespace {

bool IsTrackingParam(const QString &key) {
	const auto lower = key.toLower();
	if (lower.startsWith(u"utm_"_q) || lower.startsWith(u"mtm_"_q) || lower.startsWith(u"pk_"_q)) {
		return true;
	}
	static const QSet<QString> kExact = {
		u"fbclid"_q, u"gclid"_q, u"gbraid"_q, u"wbraid"_q, u"dclid"_q,
		u"yclid"_q, u"ysclid"_q, u"igshid"_q, u"si"_q, u"mc_cid"_q,
		u"mc_eid"_q, u"ref_src"_q, u"ref_url"_q, u"spm"_q, u"ved"_q,
		u"ei"_q, u"mkt_tok"_q, u"_hsenc"_q, u"_hsmi"_q, u"rb_clickid"_q,
		u"etext"_q, u"oly_anon_id"_q, u"oly_enc_id"_q, u"vero_id"_q,
		u"s_cid"_q, u"msclkid"_q, u"twclid"_q, u"ttclid"_q, u"li_fat_id"_q,
	};
	return kExact.contains(lower);
}

QString BuildCopyText(not_null<HistoryItem*> item) {
	const auto text = item->originalText().text;
	if (Config::SmartForwardIncludeSource()) {
		const auto sourceName = item->history()->peer->name();
		return QString(u"↗ %1\n%2"_q).arg(sourceName, text);
	}
	return text;
}

} // namespace

QString CleanTrackingUrl(const QString &rawUrl) {
	if (!Config::CleanUrlTrackers() || rawUrl.isEmpty()) {
		return rawUrl;
	}
	const QUrl url(rawUrl);
	if (!url.isValid()) {
		return rawUrl;
	}
	const auto scheme = url.scheme().toLower();
	if (scheme != u"http"_q && scheme != u"https"_q) {
		return rawUrl;
	}
	if (!url.hasQuery()) {
		return rawUrl;
	}
	const QUrlQuery query(url);
	const auto items = query.queryItems(QUrl::FullyEncoded);
	if (items.isEmpty()) {
		return rawUrl;
	}
	QList<QPair<QString, QString>> kept;
	bool changed = false;
	for (const auto &pair : items) {
		if (IsTrackingParam(pair.first)) {
			changed = true;
		} else {
			kept.append(pair);
		}
	}
	if (!changed) {
		return rawUrl;
	}
	QUrl cleaned = url;
	if (kept.isEmpty()) {
		cleaned.setQuery(QString());
	} else {
		QUrlQuery newQuery;
		newQuery.setQueryItems(kept);
		cleaned.setQuery(newQuery);
	}
	return cleaned.toString(QUrl::FullyEncoded);
}

QByteArray StripImageMetadataIfNeeded(
		const QByteArray &rawBytes,
		const QString &mimeType) {
	if (!Config::StripExifOnSend() || rawBytes.isEmpty()) {
		return rawBytes;
	}
	const auto lower = mimeType.toLower();
	const char *fmt = nullptr;
	int quality = 92;
	if (lower == u"image/jpeg"_q || lower == u"image/jpg"_q) {
		fmt = "JPG";
	} else if (lower == u"image/png"_q) {
		fmt = "PNG";
		quality = -1;
	} else if (lower == u"image/webp"_q) {
		fmt = "WEBP";
	} else {
		return rawBytes;
	}
	QImage img;
	if (!img.loadFromData(rawBytes)) {
		return rawBytes;
	}
	QByteArray out;
	QBuffer buf(&out);
	if (!buf.open(QIODevice::WriteOnly)) {
		return rawBytes;
	}
	if (!img.save(&buf, fmt, quality) || out.isEmpty()) {
		return rawBytes;
	}
	return out;
}

bool SmartForwardIfRestricted(
		not_null<HistoryItem*> item,
		const Api::SendAction &action) {
	if (!Config::SmartReuploadForward()) {
		return false;
	}
	const auto peerRestricted = !item->history()->peer->allowsForwardingRaw();
	const auto itemRestricted = item->forbidsForwardRaw();
	if (!peerRestricted && !itemRestricted) {
		return false;
	}

	auto message = Api::MessageToSend(action);
	message.textWithTags = { BuildCopyText(item), {} };

	if (const auto media = item->media()) {
		if (const auto photo = media->photo()) {
			Api::SendExistingPhoto(std::move(message), photo);
			return true;
		}
		if (const auto document = media->document()) {
			Api::SendExistingDocument(std::move(message), document);
			return true;
		}
	}

	if (!message.textWithTags.text.isEmpty()) {
		action.history->session().api().sendMessage(std::move(message));
		return true;
	}
	return false;
}

} // namespace Helix
