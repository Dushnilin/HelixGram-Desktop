// HelixGram Desktop — Built-in Local MCP Server (127.0.0.1, Streamable HTTP + SSE).
#include "helix/helix_mcp.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "base/weak_ptr.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_chat_filters.h"
#include "data/data_document.h"
#include "data/data_drafts.h"
#include "data/data_forum.h"
#include "data/data_forum_topic.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "helix/helix_config.h"
#include "helix/helix_history_store.h"
#include "helix/helix_inspector.h"
#include "helix/helix_privacy.h"
#include "helix/helix_version.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/text/text.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_settings.h"

#include <QtCore/QDateTime>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtCore/QUuid>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>

#include <algorithm>

namespace Helix {
namespace {

constexpr int kMaxHttpBodyBytes = 1024 * 1024;
constexpr int kMaxAuditEntries = 50;
constexpr int kAsyncTimeoutMs = 15000;

bool ConstantTimeEquals(const QByteArray &a, const QByteArray &b) {
	if (a.size() != b.size() || a.isEmpty()) {
		return false;
	}
	unsigned char diff = 0;
	for (qsizetype i = 0; i < a.size(); ++i) {
		diff |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]);
	}
	return diff == 0;
}

void WriteHttpResponse(
		QTcpSocket *socket,
		int statusCode,
		const QByteArray &statusText,
		const QByteArray &contentType,
		const QByteArray &body,
		const QByteArray &extraHeaders = {}) {
	if (!socket || socket->state() != QAbstractSocket::ConnectedState) {
		return;
	}
	QByteArray out;
	out.reserve(256 + body.size());
	out.append("HTTP/1.1 ");
	out.append(QByteArray::number(statusCode));
	out.append(' ');
	out.append(statusText);
	out.append("\r\n");
	out.append("Access-Control-Allow-Origin: *\r\n");
	out.append("Access-Control-Allow-Headers: Authorization, Content-Type, X-MCP-Token, Mcp-Session-Id\r\n");
	out.append("Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n");
	out.append("Access-Control-Expose-Headers: Mcp-Session-Id\r\n");
	if (!contentType.isEmpty()) {
		out.append("Content-Type: ");
		out.append(contentType);
		out.append("\r\n");
	}
	if (!extraHeaders.isEmpty()) {
		out.append(extraHeaders);
	}
	out.append("Content-Length: ");
	out.append(QByteArray::number(body.size()));
	out.append("\r\nConnection: close\r\n\r\n");
	out.append(body);
	socket->write(out);
	socket->flush();
	socket->disconnectFromHost();
}

void WriteSseEvent(
		QTcpSocket *socket,
		const QByteArray &eventName,
		const QByteArray &data) {
	if (!socket || socket->state() != QAbstractSocket::ConnectedState) {
		return;
	}
	QByteArray out;
	out.append("event: ");
	out.append(eventName);
	out.append("\ndata: ");
	out.append(data);
	out.append("\n\n");
	socket->write(out);
	socket->flush();
}

QJsonObject JsonRpcSuccess(const QJsonValue &id, const QJsonValue &result) {
	QJsonObject obj;
	obj.insert(u"jsonrpc"_q, u"2.0"_q);
	obj.insert(u"id"_q, id);
	obj.insert(u"result"_q, result);
	return obj;
}

QJsonObject JsonRpcError(const QJsonValue &id, int code, const QString &message) {
	QJsonObject err;
	err.insert(u"code"_q, code);
	err.insert(u"message"_q, message);
	QJsonObject obj;
	obj.insert(u"jsonrpc"_q, u"2.0"_q);
	obj.insert(u"id"_q, id);
	obj.insert(u"error"_q, err);
	return obj;
}

QJsonObject WrapToolResult(const QJsonValue &payload, bool isError = false) {
	QString text;
	if (payload.isString()) {
		text = payload.toString();
	} else if (payload.isObject()) {
		text = QString::fromUtf8(
			QJsonDocument(payload.toObject()).toJson(QJsonDocument::Indented));
	} else if (payload.isArray()) {
		text = QString::fromUtf8(
			QJsonDocument(payload.toArray()).toJson(QJsonDocument::Indented));
	} else {
		QJsonObject wrap;
		wrap.insert(u"value"_q, payload);
		text = QString::fromUtf8(
			QJsonDocument(wrap).toJson(QJsonDocument::Indented));
	}
	QJsonObject item;
	item.insert(u"type"_q, u"text"_q);
	item.insert(u"text"_q, text);
	QJsonArray content;
	content.append(item);
	QJsonObject res;
	res.insert(u"content"_q, content);
	if (isError) {
		res.insert(u"isError"_q, true);
	}
	return res;
}

struct ReplyHandle : std::enable_shared_from_this<ReplyHandle> {
	QPointer<QTcpSocket> socket;
	bool isSse = false;
	QString mcpSessionId;
	QJsonValue rpcId;
	bool finished = false;
	std::unique_ptr<QTimer> timer;

	void sendJsonRpc(const QJsonObject &obj) {
		if (finished) {
			return;
		}
		finished = true;
		if (timer) {
			timer->stop();
			timer.reset();
		}
		const auto bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
		if (isSse) {
			WriteSseEvent(socket.data(), "message", bytes);
		} else {
			QByteArray extra;
			if (!mcpSessionId.isEmpty()) {
				extra = "Mcp-Session-Id: " + mcpSessionId.toUtf8() + "\r\n";
			}
			WriteHttpResponse(
				socket.data(),
				200,
				"OK",
				"application/json; charset=utf-8",
				bytes,
				extra);
		}
	}

	void finishToolOk(const QJsonValue &payload) {
		sendJsonRpc(JsonRpcSuccess(rpcId, WrapToolResult(payload, false)));
	}

	void finishToolError(const QString &message) {
		QJsonObject errObj;
		errObj.insert(u"error"_q, message);
		sendJsonRpc(JsonRpcSuccess(rpcId, WrapToolResult(errObj, true)));
	}

	void armTimeout() {
		timer = std::make_unique<QTimer>();
		timer->setSingleShot(true);
		const auto self = shared_from_this();
		QObject::connect(timer.get(), &QTimer::timeout, [self] {
			self->finishToolError(u"Telegram API request timed out (15s)."_q);
		});
		timer->start(kAsyncTimeoutMs);
	}
};

QString BotApiIdForPeer(not_null<PeerData*> peer) {
	if (const auto user = peer->asUser()) {
		return QString::number(peerToUser(user->id).bare);
	}
	if (const auto channel = peer->asChannel()) {
		return u"-100"_q + QString::number(peerToChannel(channel->id).bare);
	}
	if (const auto chat = peer->asChat()) {
		return u"-"_q + QString::number(peerToChat(chat->id).bare);
	}
	return QString::number(peer->id.value);
}

QString PeerKindString(not_null<PeerData*> peer) {
	if (const auto user = peer->asUser()) {
		return user->isBot() ? u"bot"_q : u"user"_q;
	}
	if (const auto channel = peer->asChannel()) {
		if (channel->isForum()) {
			return u"forum"_q;
		}
		return channel->isMegagroup() ? u"group"_q : u"channel"_q;
	}
	if (peer->isChat()) {
		return u"group"_q;
	}
	return u"unknown"_q;
}

QString DescribeMedia(not_null<HistoryItem*> item, QString *fileNameOut = nullptr) {
	const auto media = item->media();
	if (!media) {
		return {};
	}
	if (media->photo()) {
		return u"photo"_q;
	}
	if (const auto doc = media->document()) {
		if (fileNameOut) {
			*fileNameOut = doc->filename();
		}
		if (doc->isVideoMessage()) return u"video_note"_q;
		if (doc->isVoiceMessage()) return u"voice"_q;
		if (doc->isVideoFile()) return u"video"_q;
		if (doc->isAudioFile()) return u"audio"_q;
		if (doc->isAnimation()) return u"gif"_q;
		if (doc->sticker()) return u"sticker"_q;
		return u"document"_q;
	}
	if (media->webpage()) return u"webpage"_q;
	if (media->poll()) return u"poll"_q;
	if (media->location()) return u"location"_q;
	return u"media"_q;
}

QJsonObject SerializeItem(not_null<HistoryItem*> item) {
	QJsonObject o;
	o.insert(u"id"_q, static_cast<double>(item->id.bare));
	o.insert(u"date"_q, QDateTime::fromSecsSinceEpoch(item->date()).toUTC().toString(Qt::ISODate));
	o.insert(u"timestamp"_q, static_cast<double>(item->date()));
	const auto peer = item->history()->peer;
	o.insert(u"peer_id"_q, QString::number(peer->id.value));
	o.insert(u"bot_api_id"_q, BotApiIdForPeer(peer));
	o.insert(u"chat_title"_q, peer->name());
	const auto from = item->from();
	o.insert(u"sender_id"_q, QString::number(from->id.value));
	o.insert(u"sender_name"_q, from->name());
	if (!from->username().isEmpty()) {
		o.insert(u"sender_username"_q, from->username());
	}
	o.insert(u"outgoing"_q, item->out());
	if (const auto replyId = item->replyToId()) {
		o.insert(u"reply_to_msg_id"_q, static_cast<double>(replyId.bare));
	}
	if (const auto topicId = item->topicRootId()) {
		o.insert(u"topic_id"_q, static_cast<double>(topicId.bare));
	}
	o.insert(u"text"_q, item->originalText().text);
	QString mediaName;
	const auto mediaType = DescribeMedia(item, &mediaName);
	if (!mediaType.isEmpty()) {
		o.insert(u"media_type"_q, mediaType);
		if (!mediaName.isEmpty()) {
			o.insert(u"media_name"_q, mediaName);
		}
	}
	if (const auto views = item->viewsCount(); views > 0) {
		o.insert(u"views"_q, views);
	}
	if (const auto replies = item->repliesCount(); replies > 0) {
		o.insert(u"replies_count"_q, replies);
	}
	if (HistoryStore::Instance().isMarkedDeleted(item->fullId())) {
		o.insert(u"deleted_locally"_q, true);
	}
	return o;
}

PeerData *ResolvePeerArg(
		not_null<Main::Session*> session,
		const QJsonValue &arg) {
	QString raw;
	if (arg.isString()) {
		raw = arg.toString().trimmed();
	} else if (arg.isDouble()) {
		raw = QString::number(static_cast<qint64>(arg.toDouble()));
	}
	if (raw.isEmpty()) {
		return nullptr;
	}
	auto &data = session->data();

	// Handle @username lookup across loaded dialogs.
	if (raw.startsWith('@') || (!raw[0].isDigit() && raw[0] != '-')) {
		const auto uname = raw.startsWith('@') ? raw.mid(1) : raw;
		if (!uname.isEmpty()) {
			if (const auto list = data.chatsList()) {
				for (const auto &row : list->indexed()->all()) {
					if (const auto history = row->history()) {
						if (history->peer->username().compare(uname, Qt::CaseInsensitive) == 0) {
							return history->peer;
						}
					}
				}
			}
		}
		return nullptr;
	}

	// Bot API channel/supergroup format: -100<bare>
	if (raw.startsWith(u"-100"_q)) {
		bool ok = false;
		const auto bare = raw.mid(4).toULongLong(&ok);
		if (ok && bare > 0) {
			if (const auto p = data.peerLoaded(peerFromChannel(ChannelId(bare)))) {
				return p;
			}
		}
	}
	// Bot API basic chat format: -<bare>
	if (raw.startsWith('-')) {
		bool ok = false;
		const auto bare = raw.mid(1).toULongLong(&ok);
		if (ok && bare > 0) {
			if (const auto p = data.peerLoaded(peerFromChat(ChatId(bare)))) {
				return p;
			}
		}
	}

	bool ok = false;
	const auto num = raw.toULongLong(&ok);
	if (!ok || num == 0) {
		return nullptr;
	}
	if (const auto p = data.peerLoaded(PeerId(num))) {
		return p;
	}
	if (const auto p = data.peerLoaded(peerFromUser(UserId(num)))) {
		return p;
	}
	if (const auto p = data.peerLoaded(peerFromChannel(ChannelId(num)))) {
		return p;
	}
	if (const auto p = data.peerLoaded(peerFromChat(ChatId(num)))) {
		return p;
	}
	return nullptr;
}

QJsonObject SerializeChatRow(not_null<History*> history) {
	const auto peer = history->peer;
	const auto badges = history->chatListBadgesState();
	QJsonObject o;
	o.insert(u"peer_id"_q, QString::number(peer->id.value));
	o.insert(u"bot_api_id"_q, BotApiIdForPeer(peer));
	o.insert(u"title"_q, peer->name());
	if (!peer->username().isEmpty()) {
		o.insert(u"username"_q, peer->username());
	}
	o.insert(u"type"_q, PeerKindString(peer));
	o.insert(u"is_forum"_q, peer->isForum());
	o.insert(u"unread_count"_q, badges.unreadCounter);
	if (badges.unread && badges.unreadCounter == 0) {
		o.insert(u"unread_mark"_q, true);
	}
	o.insert(u"has_mention"_q, badges.mention);
	o.insert(u"has_reaction"_q, badges.reaction);
	o.insert(u"has_poll"_q, badges.poll);
	o.insert(u"muted"_q, badges.unreadMuted);
	if (const auto last = history->chatListPreviewMessage()) {
		auto txt = last->originalText().text.trimmed();
		txt.replace('\n', ' ');
		if (txt.isEmpty()) {
			const auto mt = DescribeMedia(last);
			if (!mt.isEmpty()) {
				txt = u"["_q + mt + u"]"_q;
			}
		}
		if (txt.size() > 160) {
			txt = txt.left(160) + u"…"_q;
		}
		o.insert(u"last_message_preview"_q, txt);
		o.insert(u"last_message_id"_q, static_cast<double>(last->id.bare));
		o.insert(
			u"last_message_date"_q,
			QDateTime::fromSecsSinceEpoch(last->date()).toUTC().toString(Qt::ISODate));
	}
	return o;
}

QJsonObject Prop(const QString &type, const QString &desc) {
	QJsonObject o;
	o.insert(u"type"_q, type);
	o.insert(u"description"_q, desc);
	return o;
}

QJsonObject MakeToolDef(
		const QString &name,
		const QString &description,
		const QJsonObject &properties,
		const QStringList &required = {}) {
	QJsonObject schema;
	schema.insert(u"type"_q, u"object"_q);
	schema.insert(u"properties"_q, properties);
	if (!required.isEmpty()) {
		QJsonArray req;
		for (const auto &r : required) {
			req.append(r);
		}
		schema.insert(u"required"_q, req);
	}
	QJsonObject t;
	t.insert(u"name"_q, name);
	t.insert(u"description"_q, description);
	t.insert(u"inputSchema"_q, schema);
	return t;
}

QJsonArray BuildToolsList() {
	QJsonArray arr;

	arr.append(MakeToolDef(
		u"list_folders"_q,
		u"List Telegram chat folders with unread counts and MCP access status."_q,
		QJsonObject()));

	{
		QJsonObject p;
		p.insert(u"folder_id"_q, Prop(u"integer"_q, u"Optional folder ID from list_folders (0 = all chats)."_q));
		p.insert(u"query"_q, Prop(u"string"_q, u"Optional case-insensitive filter by chat title or @username."_q));
		p.insert(u"type"_q, Prop(u"string"_q, u"Optional filter: all, user, bot, group, channel, forum."_q));
		p.insert(u"only_unread"_q, Prop(u"boolean"_q, u"If true, return only chats with unread messages, mentions, or reactions."_q));
		p.insert(u"limit"_q, Prop(u"integer"_q, u"Max chats to return (1-200, default 50)."_q));
		arr.append(MakeToolDef(
			u"list_chats"_q,
			u"List MCP-accessible chats, groups, channels, and forums."_q,
			p));
	}

	{
		QJsonObject p;
		p.insert(u"peer_id"_q, Prop(u"string"_q, u"Forum group peer_id, bot_api_id (-100...), or @username."_q));
		p.insert(u"query"_q, Prop(u"string"_q, u"Optional topic title filter."_q));
		p.insert(u"limit"_q, Prop(u"integer"_q, u"Max topics to fetch (1-100, default 50)."_q));
		arr.append(MakeToolDef(
			u"list_forum_topics"_q,
			u"Fetch topics (threads) inside a Telegram forum supergroup."_q,
			p,
			{ u"peer_id"_q }));
	}

	{
		QJsonObject p;
		p.insert(u"peer_id"_q, Prop(u"string"_q, u"Chat/user/channel peer_id, bot_api_id, or @username."_q));
		arr.append(MakeToolDef(
			u"get_chat_info"_q,
			u"Get detailed metadata, member count, description, local note, and unread stats for a chat."_q,
			p,
			{ u"peer_id"_q }));
	}

	{
		QJsonObject p;
		p.insert(u"peer_id"_q, Prop(u"string"_q, u"Chat peer_id, bot_api_id, or @username."_q));
		p.insert(u"topic_id"_q, Prop(u"integer"_q, u"Optional forum topic_id from list_forum_topics to read only that topic."_q));
		p.insert(u"limit"_q, Prop(u"integer"_q, u"Number of messages to read (1-200, default 30)."_q));
		p.insert(u"offset_id"_q, Prop(u"integer"_q, u"Pagination cursor: fetch messages older than this msg_id."_q));
		p.insert(u"only_unread"_q, Prop(u"boolean"_q, u"If true, return only unread messages."_q));
		p.insert(u"include_deleted"_q, Prop(u"boolean"_q, u"Include locally preserved deleted messages (default true)."_q));
		arr.append(MakeToolDef(
			u"read_messages"_q,
			u"Passively read messages from a chat or forum topic without marking them as read."_q,
			p,
			{ u"peer_id"_q }));
	}

	{
		QJsonObject p;
		p.insert(u"query"_q, Prop(u"string"_q, u"Search text query."_q));
		p.insert(u"peer_id"_q, Prop(u"string"_q, u"Optional chat peer_id/bot_api_id/@username. Omit to search globally across allowed chats."_q));
		p.insert(u"topic_id"_q, Prop(u"integer"_q, u"Optional forum topic_id when peer_id is set."_q));
		p.insert(u"limit"_q, Prop(u"integer"_q, u"Max results (1-100, default 30)."_q));
		arr.append(MakeToolDef(
			u"search_messages"_q,
			u"Search messages inside a specific chat/topic or across all MCP-allowed chats."_q,
			p,
			{ u"query"_q }));
	}

	{
		QJsonObject p;
		p.insert(u"peer_id"_q, Prop(u"string"_q, u"Channel or group peer_id/bot_api_id/@username."_q));
		p.insert(u"msg_id"_q, Prop(u"integer"_q, u"Post ID (for channel comments) or root message ID (for group reply thread)."_q));
		p.insert(u"limit"_q, Prop(u"integer"_q, u"Max replies to fetch (1-100, default 50)."_q));
		arr.append(MakeToolDef(
			u"get_message_thread"_q,
			u"Read a comment thread on a channel post or a reply thread in a group."_q,
			p,
			{ u"peer_id"_q, u"msg_id"_q }));
	}

	{
		QJsonObject p;
		p.insert(u"folder_id"_q, Prop(u"integer"_q, u"Optional folder ID (0 = all allowed chats)."_q));
		p.insert(u"limit"_q, Prop(u"integer"_q, u"Max unread chats to list (1-200, default 50)."_q));
		arr.append(MakeToolDef(
			u"get_unread_summary"_q,
			u"Get a summary of all unread chats, unread counts, @mentions, reactions, and previews."_q,
			p));
	}

	{
		QJsonObject p;
		p.insert(u"peer_id"_q, Prop(u"string"_q, u"Optional peer_id to filter bookmarks and contact note."_q));
		p.insert(u"query"_q, Prop(u"string"_q, u"Optional search text or #tag filter."_q));
		arr.append(MakeToolDef(
			u"get_bookmarks_and_notes"_q,
			u"Read local HelixGram message bookmarks (#tags) and private contact notes for allowed chats."_q,
			p));
	}

	{
		QJsonObject p;
		p.insert(u"peer_id"_q, Prop(u"string"_q, u"Optional peer_id filter."_q));
		p.insert(u"kind"_q, Prop(u"string"_q, u"Filter: all, deleted, edited (default all)."_q));
		p.insert(u"query"_q, Prop(u"string"_q, u"Optional text filter."_q));
		p.insert(u"limit"_q, Prop(u"integer"_q, u"Max entries (1-200, default 50)."_q));
		arr.append(MakeToolDef(
			u"get_deleted_edited_history"_q,
			u"Read locally archived deleted and edited messages for MCP-allowed chats."_q,
			p));
	}

	{
		QJsonObject p;
		p.insert(u"peer_id"_q, Prop(u"string"_q, u"Target chat peer_id, bot_api_id, or @username."_q));
		p.insert(u"text"_q, Prop(u"string"_q, u"Draft text to place in the input box for user review."_q));
		p.insert(u"topic_id"_q, Prop(u"integer"_q, u"Optional forum topic_id."_q));
		p.insert(u"reply_to_msg_id"_q, Prop(u"integer"_q, u"Optional message ID to reply to."_q));
		arr.append(MakeToolDef(
			u"create_draft"_q,
			u"Create or update a local message draft in a chat or topic without sending it."_q,
			p,
			{ u"peer_id"_q, u"text"_q }));
	}

	{
		QJsonObject p;
		p.insert(u"peer_id"_q, Prop(u"string"_q, u"Target chat peer_id, bot_api_id, or @username."_q));
		p.insert(u"text"_q, Prop(u"string"_q, u"Message text to send."_q));
		p.insert(u"topic_id"_q, Prop(u"integer"_q, u"Optional forum topic_id."_q));
		p.insert(u"reply_to_msg_id"_q, Prop(u"integer"_q, u"Optional message ID to reply to."_q));
		p.insert(u"silent"_q, Prop(u"boolean"_q, u"Send silently without notification sound (default false)."_q));
		arr.append(MakeToolDef(
			u"send_message"_q,
			u"Send a text message to an allowed chat or topic (requires Allow Write enabled in HelixGram MCP settings)."_q,
			p,
			{ u"peer_id"_q, u"text"_q }));
	}

	return arr;
}

QJsonArray BuildResourcesList() {
	QJsonArray arr;
	auto addRes = [&](const QString &uri, const QString &name, const QString &desc) {
		QJsonObject r;
		r.insert(u"uri"_q, uri);
		r.insert(u"name"_q, name);
		r.insert(u"description"_q, desc);
		r.insert(u"mimeType"_q, u"application/json"_q);
		arr.append(r);
	};
	addRes(u"helix://folders"_q, u"Telegram Folders"_q, u"Chat folders and unread counts."_q);
	addRes(u"helix://unread"_q, u"Unread Summary"_q, u"Overview of unread chats accessible via MCP."_q);
	addRes(u"helix://bookmarks"_q, u"Local Bookmarks & Notes"_q, u"HelixGram bookmarks and contact notes."_q);
	return arr;
}

} // namespace

McpServer::McpServer() {
	Config::Instance().changes(
	) | rpl::on_next([=] {
		syncRunningState();
	}, _configLifetime);
}

McpServer::~McpServer() {
	stopServer();
}

McpServer &McpServer::Instance() {
	static McpServer instance;
	return instance;
}

void McpServer::attachSession(not_null<Main::Session*> session) {
	_session = session.get();
	syncRunningState();
}

void McpServer::detachSession(Main::Session *session) {
	if (_session == session) {
		_session = nullptr;
		stopServer();
	}
}

bool McpServer::isRunning() const {
	return _server && _server->isListening();
}

quint16 McpServer::listeningPort() const {
	return isRunning() ? _server->serverPort() : 0;
}

QString McpServer::lastError() const {
	return _lastError;
}

QString McpServer::endpointUrl() const {
	const auto port = isRunning() ? int(listeningPort()) : Config::McpPort();
	return QString(u"http://127.0.0.1:%1/mcp"_q).arg(port);
}

QString McpServer::sseEndpointUrl() const {
	const auto port = isRunning() ? int(listeningPort()) : Config::McpPort();
	return QString(u"http://127.0.0.1:%1/sse"_q).arg(port);
}

QString McpServer::statusBadgeText() const {
	if (!Config::McpEnabled()) {
		return Tr(u"Off"_q, u"Выкл"_q);
	}
	if (isRunning()) {
		return QString(u":%1"_q).arg(listeningPort());
	}
	if (!_lastError.isEmpty()) {
		return Tr(u"Error"_q, u"Ошибка"_q);
	}
	return Tr(u"Stopped"_q, u"Остановлен"_q);
}

QString McpServer::buildClientConfigJson() const {
	const auto token = Config::Instance().ensureMcpToken();
	QJsonObject headers;
	headers.insert(u"Authorization"_q, u"Bearer "_q + token);

	QJsonObject server;
	server.insert(u"url"_q, endpointUrl());
	server.insert(u"headers"_q, headers);

	QJsonObject mcpServers;
	mcpServers.insert(u"helixgram"_q, server);

	QJsonObject root;
	root.insert(u"mcpServers"_q, mcpServers);
	return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Indented));
}

rpl::producer<> McpServer::stateChanges() const {
	return _stateChanges.events();
}

std::vector<McpAuditEntry> McpServer::auditLog() const {
	return _audit;
}

void McpServer::clearAuditLog() {
	_audit.clear();
	_stateChanges.fire({});
}

void McpServer::recordAudit(
		const QString &tool,
		const QString &summary,
		const QString &status) {
	McpAuditEntry e;
	e.timestampSec = QDateTime::currentSecsSinceEpoch();
	e.tool = tool;
	e.summary = summary.left(120);
	e.status = status;
	_audit.insert(_audit.begin(), std::move(e));
	if (_audit.size() > kMaxAuditEntries) {
		_audit.resize(kMaxAuditEntries);
	}
	_stateChanges.fire({});
}

bool McpServer::isPeerAllowed(not_null<PeerData*> peer) const {
	if (!_session || Privacy::IsDuressActive()) {
		return false;
	}
	if (Config::IsPeerHidden(peer->id.value)) {
		return false;
	}
	if (Config::McpAllowAllChats()) {
		return true;
	}
	if (Config::McpAllowedPeerIds().contains(peer->id.value)) {
		return true;
	}
	const auto allowedFolders = Config::McpAllowedFolderIds();
	if (!allowedFolders.isEmpty()) {
		const auto &filters = _session->data().chatsFilters();
		const auto history = _session->data().historyLoaded(peer->id);
		if (history) {
			for (const auto fid : allowedFolders) {
				if (Privacy::IsFolderHiddenByDuress(fid)) {
					continue;
				}
				const auto list = filters.chatsList(FilterId(fid));
				if (list) {
					for (const auto &row : list->indexed()->all()) {
						if (row->history() == history) {
							return true;
						}
					}
				}
			}
		}
	}
	return false;
}

void McpServer::syncRunningState() {
	const auto wantEnabled = Config::McpEnabled() && (_session != nullptr);
	const auto wantPort = static_cast<quint16>(std::clamp(Config::McpPort(), 1024, 65535));
	if (!wantEnabled) {
		if (isRunning() || !_lastError.isEmpty()) {
			stopServer();
		}
		return;
	}
	Config::Instance().ensureMcpToken();
	if (isRunning() && listeningPort() == wantPort) {
		return;
	}
	stopServer();
	startServer();
}

void McpServer::startServer() {
	const auto port = static_cast<quint16>(std::clamp(Config::McpPort(), 1024, 65535));
	_server = std::make_unique<QTcpServer>();
	QObject::connect(_server.get(), &QTcpServer::newConnection, [this] {
		handleNewConnection();
	});
	if (!_server->listen(QHostAddress::LocalHost, port)) {
		_lastError = _server->errorString();
		_server.reset();
	} else {
		_lastError.clear();
	}
	_stateChanges.fire({});
}

void McpServer::stopServer() {
	for (auto it = _connections.begin(); it != _connections.end(); ++it) {
		if (auto *sock = it.key()) {
			sock->disconnect();
			sock->close();
			sock->deleteLater();
		}
	}
	_connections.clear();
	_sseClients.clear();
	if (_server) {
		_server->close();
		_server.reset();
	}
	_lastError.clear();
	_stateChanges.fire({});
}

void McpServer::handleNewConnection() {
	if (!_server) {
		return;
	}
	while (_server->hasPendingConnections()) {
		auto *socket = _server->nextPendingConnection();
		if (!socket) {
			continue;
		}
		_connections.insert(socket, ConnectionState{});
		QObject::connect(socket, &QTcpSocket::readyRead, [this, socket] {
			processSocketBuffer(socket);
		});
		QObject::connect(socket, &QTcpSocket::disconnected, [this, socket] {
			const auto st = _connections.take(socket);
			if (!st.sseSessionId.isEmpty()) {
				_sseClients.remove(st.sseSessionId);
			}
			socket->deleteLater();
		});
	}
}

void McpServer::processSocketBuffer(QTcpSocket *socket) {
	auto it = _connections.find(socket);
	if (it == _connections.end() || it->isSse) {
		return;
	}
	it->buffer.append(socket->readAll());
	if (it->buffer.size() > kMaxHttpBodyBytes + 32768) {
		WriteHttpResponse(
			socket,
			413,
			"Payload Too Large",
			"application/json",
			"{\"error\":\"Payload too large\"}");
		return;
	}

	const auto headerEnd = it->buffer.indexOf("\r\n\r\n");
	if (headerEnd < 0) {
		return;
	}

	const auto headerBlock = it->buffer.left(headerEnd);
	const auto lines = headerBlock.split('\n');
	if (lines.isEmpty()) {
		WriteHttpResponse(socket, 400, "Bad Request", "application/json", "{\"error\":\"Malformed request\"}");
		return;
	}
	const auto reqLine = lines[0].trimmed().split(' ');
	if (reqLine.size() < 2) {
		WriteHttpResponse(socket, 400, "Bad Request", "application/json", "{\"error\":\"Malformed request line\"}");
		return;
	}
	const auto method = reqLine[0].toUpper();
	const auto rawPath = reqLine[1];

	QHash<QByteArray, QByteArray> headers;
	for (qsizetype i = 1; i < lines.size(); ++i) {
		const auto line = lines[i].trimmed();
		const auto colon = line.indexOf(':');
		if (colon > 0) {
			headers.insert(
				line.left(colon).trimmed().toLower(),
				line.mid(colon + 1).trimmed());
		}
	}

	int contentLength = 0;
	if (headers.contains("content-length")) {
		bool ok = false;
		contentLength = headers.value("content-length").toInt(&ok);
		if (!ok || contentLength < 0 || contentLength > kMaxHttpBodyBytes) {
			WriteHttpResponse(socket, 413, "Payload Too Large", "application/json", "{\"error\":\"Invalid Content-Length\"}");
			return;
		}
	}

	const auto bodyStart = headerEnd + 4;
	if (it->buffer.size() < bodyStart + contentLength) {
		return;
	}

	const auto body = it->buffer.mid(bodyStart, contentLength);
	it->buffer.remove(0, bodyStart + contentLength);

	handleHttpRequest(socket, method, rawPath, headers, body);
}

void McpServer::handleHttpRequest(
		QTcpSocket *socket,
		const QByteArray &method,
		const QByteArray &rawPath,
		const QHash<QByteArray, QByteArray> &headers,
		const QByteArray &body) {
	const QUrl url(u"http://127.0.0.1"_q + QString::fromUtf8(rawPath));
	const auto path = url.path();
	const QUrlQuery query(url);

	if (method == "OPTIONS") {
		WriteHttpResponse(socket, 204, "No Content", {}, {});
		return;
	}

	if (method == "GET" && path == u"/health"_q) {
		QJsonObject h;
		h.insert(u"ok"_q, true);
		h.insert(u"app"_q, u"HelixGram Desktop"_q);
		h.insert(u"version"_q, QString::fromLatin1(kVersionStr));
		h.insert(u"mcp_endpoint"_q, u"/mcp"_q);
		h.insert(u"sse_endpoint"_q, u"/sse"_q);
		WriteHttpResponse(
			socket,
			200,
			"OK",
			"application/json; charset=utf-8",
			QJsonDocument(h).toJson(QJsonDocument::Compact));
		return;
	}

	// Authenticate request via Bearer token.
	const auto expectedToken = Config::McpToken().toUtf8();
	QByteArray provided;
	const auto authHeader = headers.value("authorization");
	if (authHeader.startsWith("Bearer ") || authHeader.startsWith("bearer ")) {
		provided = authHeader.mid(7).trimmed();
	} else if (headers.contains("x-mcp-token")) {
		provided = headers.value("x-mcp-token").trimmed();
	} else if ((path == u"/sse"_q || path == u"/messages"_q) && query.hasQueryItem(u"token"_q)) {
		provided = query.queryItemValue(u"token"_q).toUtf8().trimmed();
	}
	if (!ConstantTimeEquals(provided, expectedToken)) {
		recordAudit(u"auth"_q, path, u"DENIED"_q);
		WriteHttpResponse(
			socket,
			401,
			"Unauthorized",
			"application/json; charset=utf-8",
			"{\"error\":\"Unauthorized: missing or invalid Bearer token\"}");
		return;
	}

	// Legacy SSE endpoint: GET /sse
	if (method == "GET" && path == u"/sse"_q) {
		const auto sid = QUuid::createUuid().toString(QUuid::WithoutBraces);
		if (auto it = _connections.find(socket); it != _connections.end()) {
			it->isSse = true;
			it->sseSessionId = sid;
		}
		_sseClients.insert(sid, socket);

		QByteArray hdr;
		hdr.append("HTTP/1.1 200 OK\r\n");
		hdr.append("Content-Type: text/event-stream; charset=utf-8\r\n");
		hdr.append("Cache-Control: no-cache\r\n");
		hdr.append("Connection: keep-alive\r\n");
		hdr.append("Access-Control-Allow-Origin: *\r\n\r\n");
		socket->write(hdr);

		const auto endpointPath = QString(u"/messages?sessionId=%1"_q).arg(sid);
		WriteSseEvent(socket, "endpoint", endpointPath.toUtf8());

		auto *keepAlive = new QTimer(socket);
		QObject::connect(keepAlive, &QTimer::timeout, socket, [socket] {
			if (socket->state() == QAbstractSocket::ConnectedState) {
				socket->write(": ping\n\n");
				socket->flush();
			}
		});
		keepAlive->start(20000);
		return;
	}

	const bool isMcpPost = (method == "POST" && path == u"/mcp"_q);
	const bool isSsePost = (method == "POST" && path == u"/messages"_q);
	if (!isMcpPost && !isSsePost) {
		WriteHttpResponse(
			socket,
			404,
			"Not Found",
			"application/json; charset=utf-8",
			"{\"error\":\"Not found. Use POST /mcp or GET /sse\"}");
		return;
	}

	QPointer<QTcpSocket> targetSocket = socket;
	if (isSsePost) {
		const auto sid = query.queryItemValue(u"sessionId"_q);
		targetSocket = _sseClients.value(sid);
		if (!targetSocket) {
			WriteHttpResponse(
				socket,
				404,
				"Not Found",
				"application/json; charset=utf-8",
				"{\"error\":\"Unknown or closed SSE sessionId\"}");
			return;
		}
	}

	QJsonParseError parseErr;
	const auto doc = QJsonDocument::fromJson(body, &parseErr);
	if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
		const auto err = QJsonDocument(JsonRpcError(
			QJsonValue::Null,
			-32700,
			u"Parse error: invalid JSON"_q)).toJson(QJsonDocument::Compact);
		WriteHttpResponse(socket, 400, "Bad Request", "application/json; charset=utf-8", err);
		return;
	}

	const auto req = doc.object();
	const auto rpcMethod = req.value(u"method"_q).toString();
	const auto hasId = req.contains(u"id"_q) && !req.value(u"id"_q).isNull();
	const auto rpcId = req.value(u"id"_q);
	const auto params = req.value(u"params"_q).toObject();

	if (isSsePost) {
		WriteHttpResponse(socket, 202, "Accepted", "application/json", "{\"accepted\":true}");
	}

	// JSON-RPC Notification (no response expected).
	if (!hasId || rpcMethod.startsWith(u"notifications/"_q)) {
		if (isMcpPost) {
			WriteHttpResponse(socket, 202, "Accepted", {}, {});
		}
		return;
	}

	auto reply = std::make_shared<ReplyHandle>();
	reply->socket = targetSocket;
	reply->isSse = isSsePost;
	reply->rpcId = rpcId;
	reply->mcpSessionId = QString::fromUtf8(headers.value("mcp-session-id"));
	if (reply->mcpSessionId.isEmpty()) {
		reply->mcpSessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
	}

	if (rpcMethod == u"initialize"_q) {
		const auto clientProto = params.value(u"protocolVersion"_q).toString();
		const auto negotiated = (clientProto == u"2024-11-05"_q || clientProto == u"2025-03-26"_q)
			? clientProto
			: u"2025-03-26"_q;
		QJsonObject caps;
		QJsonObject toolsCap;
		toolsCap.insert(u"listChanged"_q, false);
		caps.insert(u"tools"_q, toolsCap);
		QJsonObject resCap;
		resCap.insert(u"subscribe"_q, false);
		resCap.insert(u"listChanged"_q, false);
		caps.insert(u"resources"_q, resCap);

		QJsonObject serverInfo;
		serverInfo.insert(u"name"_q, u"helixgram-desktop"_q);
		serverInfo.insert(u"version"_q, QString::fromLatin1(kVersionStr));

		QJsonObject result;
		result.insert(u"protocolVersion"_q, negotiated);
		result.insert(u"capabilities"_q, caps);
		result.insert(u"serverInfo"_q, serverInfo);
		result.insert(
			u"instructions"_q,
			u"HelixGram Desktop local MCP server. Use list_folders and list_chats first to discover accessible peer_ids, list_forum_topics for forum groups, read_messages for passive history reading, and get_message_thread for channel comment threads."_q);
		recordAudit(u"initialize"_q, negotiated, u"OK"_q);
		reply->sendJsonRpc(JsonRpcSuccess(rpcId, result));
		return;
	}

	if (rpcMethod == u"ping"_q) {
		reply->sendJsonRpc(JsonRpcSuccess(rpcId, QJsonObject()));
		return;
	}

	if (rpcMethod == u"tools/list"_q) {
		QJsonObject res;
		res.insert(u"tools"_q, BuildToolsList());
		reply->sendJsonRpc(JsonRpcSuccess(rpcId, res));
		return;
	}

	if (rpcMethod == u"prompts/list"_q) {
		QJsonObject res;
		res.insert(u"prompts"_q, QJsonArray());
		reply->sendJsonRpc(JsonRpcSuccess(rpcId, res));
		return;
	}

	if (rpcMethod == u"resources/list"_q) {
		QJsonObject res;
		res.insert(u"resources"_q, BuildResourcesList());
		reply->sendJsonRpc(JsonRpcSuccess(rpcId, res));
		return;
	}

	if (!_session) {
		reply->sendJsonRpc(JsonRpcError(rpcId, -32000, u"No active Telegram session in HelixGram Desktop."_q));
		return;
	}
	if (Privacy::IsDuressActive()) {
		recordAudit(rpcMethod, u"duress"_q, u"DENIED"_q);
		reply->finishToolError(u"Access denied while privacy mode is active."_q);
		return;
	}

	// Helper builders shared by resources/read and tools/call.
	auto buildFoldersJson = [this]() -> QJsonObject {
		QJsonArray folders;
		const auto allowedFolders = Config::McpAllowedFolderIds();
		const auto allowAll = Config::McpAllowAllChats();
		const auto &filters = _session->data().chatsFilters();
		for (const auto &f : filters.list()) {
			if (f.id() == 0 || Privacy::IsFolderHiddenByDuress(f.id())) {
				continue;
			}
			int totalChats = 0;
			int unreadChats = 0;
			int unreadMessages = 0;
			if (const auto list = filters.chatsList(f.id())) {
				for (const auto &row : list->indexed()->all()) {
					const auto history = row->history();
					if (!history || Config::IsPeerHidden(history->peer->id.value)) {
						continue;
					}
					++totalChats;
					const auto badges = history->chatListBadgesState();
					if (badges.unread || badges.mention || badges.reaction || badges.poll) {
						++unreadChats;
						unreadMessages += badges.unreadCounter;
					}
				}
			}
			QJsonObject fo;
			fo.insert(u"id"_q, int(f.id()));
			fo.insert(u"title"_q, f.title().text.text);
			fo.insert(u"chat_count"_q, totalChats);
			fo.insert(u"unread_chats"_q, unreadChats);
			fo.insert(u"unread_messages"_q, unreadMessages);
			fo.insert(u"allowed_in_mcp"_q, allowAll || allowedFolders.contains(int(f.id())));
			folders.append(fo);
		}
		QJsonObject out;
		out.insert(u"allow_all_chats"_q, allowAll);
		out.insert(u"folders"_q, folders);
		return out;
	};

	auto buildUnreadJson = [this](int folderId, int limit) -> QJsonObject {
		auto &data = _session->data();
		const auto list = (folderId > 0)
			? data.chatsFilters().chatsList(FilterId(folderId))
			: data.chatsList();
		QJsonArray chats;
		int totalUnreadMsgs = 0;
		int mentionChats = 0;
		if (list) {
			for (const auto &row : list->indexed()->all()) {
				const auto history = row->history();
				if (!history || !isPeerAllowed(history->peer)) {
					continue;
				}
				const auto badges = history->chatListBadgesState();
				if (!badges.unread && !badges.mention && !badges.reaction && !badges.poll) {
					continue;
				}
				totalUnreadMsgs += badges.unreadCounter;
				if (badges.mention) {
					++mentionChats;
				}
				if (chats.size() < limit) {
					chats.append(SerializeChatRow(history));
				}
			}
		}
		QJsonObject out;
		out.insert(u"folder_id"_q, folderId);
		out.insert(u"unread_chats_returned"_q, chats.size());
		out.insert(u"total_unread_messages"_q, totalUnreadMsgs);
		out.insert(u"chats_with_mentions"_q, mentionChats);
		out.insert(u"chats"_q, chats);
		return out;
	};

	auto buildBookmarksJson = [this](const QJsonValue &peerArg, const QString &q) -> QJsonObject {
		quint64 filterPeerId = 0;
		if (!peerArg.isUndefined() && !peerArg.isNull()) {
			if (const auto p = ResolvePeerArg(_session, peerArg)) {
				if (!isPeerAllowed(p)) {
					QJsonObject err;
					err.insert(u"error"_q, u"Chat is not in MCP allowlist."_q);
					return err;
				}
				filterPeerId = p->id.value;
			}
		}
		auto peerIdAllowed = [this](quint64 pid) -> bool {
			if (Config::IsPeerHidden(pid)) {
				return false;
			}
			if (const auto p = _session->data().peerLoaded(PeerId(pid))) {
				return isPeerAllowed(p);
			}
			return Config::McpAllowAllChats() || Config::McpAllowedPeerIds().contains(pid);
		};

		const auto snap = Config::Instance().snapshot();
		QJsonArray bmArr;
		for (const auto &bm : snap.bookmarks) {
			if (!peerIdAllowed(bm.peerId)) continue;
			if (filterPeerId != 0 && bm.peerId != filterPeerId) continue;
			if (!q.isEmpty()) {
				const auto tagsJoined = bm.tags.join(' ');
				if (!bm.text.contains(q, Qt::CaseInsensitive)
					&& !bm.note.contains(q, Qt::CaseInsensitive)
					&& !bm.peerTitle.contains(q, Qt::CaseInsensitive)
					&& !tagsJoined.contains(q, Qt::CaseInsensitive)) {
					continue;
				}
			}
			QJsonObject bo;
			bo.insert(u"peer_id"_q, QString::number(bm.peerId));
			bo.insert(u"msg_id"_q, static_cast<double>(bm.msgId));
			bo.insert(u"peer_title"_q, bm.peerTitle);
			bo.insert(u"sender"_q, bm.sender);
			bo.insert(u"text"_q, bm.text);
			bo.insert(u"note"_q, bm.note);
			QJsonArray tags;
			for (const auto &t : bm.tags) tags.append(t);
			bo.insert(u"tags"_q, tags);
			bo.insert(u"created_at"_q, QDateTime::fromSecsSinceEpoch(bm.createdAt).toUTC().toString(Qt::ISODate));
			bmArr.append(bo);
		}
		QJsonArray notesArr;
		for (auto it = snap.contactNotes.cbegin(); it != snap.contactNotes.cend(); ++it) {
			if (!peerIdAllowed(it.key())) continue;
			if (filterPeerId != 0 && it.key() != filterPeerId) continue;
			const auto p = _session->data().peerLoaded(PeerId(it.key()));
			const auto title = p ? p->name() : QString::number(it.key());
			if (!q.isEmpty()
				&& !it.value().contains(q, Qt::CaseInsensitive)
				&& !title.contains(q, Qt::CaseInsensitive)) {
				continue;
			}
			QJsonObject no;
			no.insert(u"peer_id"_q, QString::number(it.key()));
			no.insert(u"title"_q, title);
			no.insert(u"note"_q, it.value());
			notesArr.append(no);
		}
		QJsonObject out;
		out.insert(u"bookmarks"_q, bmArr);
		out.insert(u"contact_notes"_q, notesArr);
		return out;
	};

	if (rpcMethod == u"resources/read"_q) {
		const auto uri = params.value(u"uri"_q).toString();
		QJsonObject dataObj;
		if (uri == u"helix://folders"_q) {
			dataObj = buildFoldersJson();
		} else if (uri == u"helix://unread"_q) {
			dataObj = buildUnreadJson(0, 50);
		} else if (uri == u"helix://bookmarks"_q) {
			dataObj = buildBookmarksJson(QJsonValue(), QString());
		} else {
			reply->sendJsonRpc(JsonRpcError(rpcId, -32602, u"Unknown resource URI: "_q + uri));
			return;
		}
		QJsonObject content;
		content.insert(u"uri"_q, uri);
		content.insert(u"mimeType"_q, u"application/json"_q);
		content.insert(u"text"_q, QString::fromUtf8(QJsonDocument(dataObj).toJson(QJsonDocument::Indented)));
		QJsonArray contents;
		contents.append(content);
		QJsonObject res;
		res.insert(u"contents"_q, contents);
		recordAudit(u"resources/read"_q, uri, u"OK"_q);
		reply->sendJsonRpc(JsonRpcSuccess(rpcId, res));
		return;
	}

	if (rpcMethod != u"tools/call"_q) {
		reply->sendJsonRpc(JsonRpcError(rpcId, -32601, u"Method not found: "_q + rpcMethod));
		return;
	}

	const auto toolName = params.value(u"name"_q).toString();
	const auto args = params.value(u"arguments"_q).toObject();

	// -----------------------------------------------------------------
	// 1. list_folders
	// -----------------------------------------------------------------
	if (toolName == u"list_folders"_q) {
		recordAudit(toolName, {}, u"OK"_q);
		reply->finishToolOk(buildFoldersJson());
		return;
	}

	// -----------------------------------------------------------------
	// 2. list_chats
	// -----------------------------------------------------------------
	if (toolName == u"list_chats"_q) {
		const auto folderId = args.value(u"folder_id"_q).toInt(0);
		const auto q = args.value(u"query"_q).toString().trimmed();
		const auto typeFilter = args.value(u"type"_q).toString(u"all"_q).trimmed().toLower();
		const auto onlyUnread = args.value(u"only_unread"_q).toBool(false);
		const auto limit = std::clamp(args.value(u"limit"_q).toInt(50), 1, 200);

		if (folderId > 0 && Privacy::IsFolderHiddenByDuress(folderId)) {
			recordAudit(toolName, QString(u"folder=%1"_q).arg(folderId), u"DENIED"_q);
			reply->finishToolError(u"Folder is not accessible."_q);
			return;
		}
		auto &data = _session->data();
		const auto list = (folderId > 0)
			? data.chatsFilters().chatsList(FilterId(folderId))
			: data.chatsList();
		QJsonArray chats;
		if (list) {
			for (const auto &row : list->indexed()->all()) {
				const auto history = row->history();
				if (!history || !isPeerAllowed(history->peer)) {
					continue;
				}
				const auto peer = history->peer;
				if (typeFilter != u"all"_q && !typeFilter.isEmpty()) {
					const auto kind = PeerKindString(peer);
					if (typeFilter == u"group"_q) {
						if (kind != u"group"_q && kind != u"forum"_q) continue;
					} else if (kind != typeFilter) {
						continue;
					}
				}
				if (onlyUnread) {
					const auto b = history->chatListBadgesState();
					if (!b.unread && !b.mention && !b.reaction && !b.poll) continue;
				}
				if (!q.isEmpty()
					&& !peer->name().contains(q, Qt::CaseInsensitive)
					&& !peer->username().contains(q, Qt::CaseInsensitive)) {
					continue;
				}
				chats.append(SerializeChatRow(history));
				if (chats.size() >= limit) {
					break;
				}
			}
		}
		QJsonObject out;
		out.insert(u"allow_all_chats"_q, Config::McpAllowAllChats());
		out.insert(u"count"_q, chats.size());
		out.insert(u"chats"_q, chats);
		if (chats.isEmpty() && !Config::McpAllowAllChats()
			&& Config::McpAllowedPeerIds().isEmpty()
			&& Config::McpAllowedFolderIds().isEmpty()) {
			out.insert(
				u"hint"_q,
				u"No chats or folders are allowlisted yet. Open HelixGram+ -> MCP Server -> Manage Allowed Folders & Chats (or enable Allow all non-Vault chats)."_q);
		}
		recordAudit(toolName, QString(u"folder=%1 q=%2 -> %3"_q).arg(folderId).arg(q).arg(chats.size()), u"OK"_q);
		reply->finishToolOk(out);
		return;
	}

	// -----------------------------------------------------------------
	// 3. list_forum_topics (live MTPmessages_GetForumTopics)
	// -----------------------------------------------------------------
	if (toolName == u"list_forum_topics"_q) {
		const auto peer = ResolvePeerArg(_session, args.value(u"peer_id"_q));
		if (!peer) {
			recordAudit(toolName, u"peer not found"_q, u"ERR"_q);
			reply->finishToolError(u"Chat not found. Pass peer_id, bot_api_id, or @username from list_chats."_q);
			return;
		}
		if (!isPeerAllowed(peer)) {
			recordAudit(toolName, peer->name(), u"DENIED"_q);
			reply->finishToolError(u"Access denied: add this chat or its folder to MCP allowlist in HelixGram settings."_q);
			return;
		}
		if (!peer->isForum()) {
			recordAudit(toolName, peer->name() + u" (not forum)"_q, u"ERR"_q);
			reply->finishToolError(u"This chat is not a forum group with topics."_q);
			return;
		}
		const auto q = args.value(u"query"_q).toString().trimmed();
		const auto limit = std::clamp(args.value(u"limit"_q).toInt(50), 1, 100);
		reply->armTimeout();

		using Flag = MTPmessages_GetForumTopics::Flag;
		const auto flags = q.isEmpty() ? MTPmessages_GetForumTopics::Flags(0) : Flag::f_q;
		const auto sessionPtr = _session;
		const auto peerIdVal = peer->id;

		_session->api().request(MTPmessages_GetForumTopics(
			MTP_flags(flags),
			peer->input(),
			q.isEmpty() ? MTPstring() : MTP_string(q),
			MTPlong(),
			MTPBool(),
			MTP_int(0),
			MTP_int(0),
			MTP_int(0),
			MTP_int(limit)
		)).done([this, reply, sessionPtr, peerIdVal](const MTPmessages_ForumTopics &result) {
			if (reply->finished || _session != sessionPtr) {
				return;
			}
			const auto p = sessionPtr->data().peerLoaded(peerIdVal);
			if (!p) {
				reply->finishToolError(u"Peer became unavailable."_q);
				return;
			}
			const auto &data = result.data();
			sessionPtr->data().processUsers(data.vusers());
			sessionPtr->data().processChats(data.vchats());

			QHash<qint64, QJsonObject> msgPreviews;
			for (const auto &m : data.vmessages().v) {
				if (const auto item = sessionPtr->data().addNewMessage(
						m, MessageFlags(), NewMessageType::Existing)) {
					QJsonObject mp;
					mp.insert(u"text"_q, item->originalText().text.left(200));
					mp.insert(u"date"_q, QDateTime::fromSecsSinceEpoch(item->date()).toUTC().toString(Qt::ISODate));
					mp.insert(u"sender"_q, item->from()->name());
					msgPreviews.insert(item->id.bare, mp);
				}
			}
			if (const auto forum = p->forum()) {
				(void)forum->applyReceivedTopics(result);
			}

			QJsonArray topicsArr;
			for (const auto &t : data.vtopics().v) {
				t.match([&](const MTPDforumTopic &td) {
					QJsonObject to;
					const auto tid = td.vid().v;
					const auto topMsg = td.vtop_message().v;
					to.insert(u"topic_id"_q, static_cast<double>(tid));
					to.insert(u"title"_q, qs(td.vtitle()));
					to.insert(u"closed"_q, td.is_closed());
					to.insert(u"pinned"_q, td.is_pinned());
					to.insert(u"hidden"_q, td.is_hidden());
					to.insert(u"unread_count"_q, td.vunread_count().v);
					to.insert(u"unread_mentions"_q, td.vunread_mentions_count().v);
					to.insert(u"unread_reactions"_q, td.vunread_reactions_count().v);
					to.insert(u"top_message_id"_q, static_cast<double>(topMsg));
					to.insert(
						u"created_date"_q,
						QDateTime::fromSecsSinceEpoch(td.vdate().v).toUTC().toString(Qt::ISODate));
					if (msgPreviews.contains(topMsg)) {
						const auto mp = msgPreviews.value(topMsg);
						to.insert(u"last_message_preview"_q, mp.value(u"text"_q));
						to.insert(u"last_message_sender"_q, mp.value(u"sender"_q));
						to.insert(u"last_message_date"_q, mp.value(u"date"_q));
					}
					topicsArr.append(to);
				}, [&](const MTPDforumTopicDeleted &) {
				});
			}
			QJsonObject out;
			out.insert(u"peer_id"_q, QString::number(p->id.value));
			out.insert(u"chat_title"_q, p->name());
			out.insert(u"total_count"_q, data.vcount().v);
			out.insert(u"topics"_q, topicsArr);
			recordAudit(u"list_forum_topics"_q, p->name() + QString(u" (%1)"_q).arg(topicsArr.size()), u"OK"_q);
			reply->finishToolOk(out);
		}).fail([this, reply, name = peer->name()](const MTP::Error &error) {
			recordAudit(u"list_forum_topics"_q, name + u": "_q + error.type(), u"ERR"_q);
			reply->finishToolError(u"Telegram API error: "_q + error.type());
		}).send();
		return;
	}

	// -----------------------------------------------------------------
	// 4. get_chat_info
	// -----------------------------------------------------------------
	if (toolName == u"get_chat_info"_q) {
		const auto peer = ResolvePeerArg(_session, args.value(u"peer_id"_q));
		if (!peer) {
			recordAudit(toolName, u"peer not found"_q, u"ERR"_q);
			reply->finishToolError(u"Chat not found."_q);
			return;
		}
		if (!isPeerAllowed(peer)) {
			recordAudit(toolName, peer->name(), u"DENIED"_q);
			reply->finishToolError(u"Access denied: chat is not in MCP allowlist."_q);
			return;
		}
		QJsonObject o;
		o.insert(u"peer_id"_q, QString::number(peer->id.value));
		o.insert(u"bot_api_id"_q, BotApiIdForPeer(peer));
		o.insert(u"title"_q, peer->name());
		o.insert(u"type"_q, PeerKindString(peer));
		if (!peer->username().isEmpty()) {
			o.insert(u"username"_q, peer->username());
		}
		if (!peer->about().isEmpty()) {
			o.insert(u"about"_q, peer->about());
		}
		if (const auto user = peer->asUser()) {
			const auto bare = peerToUser(user->id).bare;
			o.insert(u"user_id"_q, static_cast<double>(bare));
			o.insert(u"is_bot"_q, user->isBot());
			o.insert(u"is_verified"_q, user->isVerified());
			o.insert(u"is_premium"_q, user->isPremium());
			o.insert(u"est_registration"_q, EstimateRegistrationDate(bare));
		} else if (const auto channel = peer->asChannel()) {
			o.insert(u"is_forum"_q, channel->isForum());
			o.insert(u"is_megagroup"_q, channel->isMegagroup());
			o.insert(u"is_broadcast"_q, channel->isBroadcast());
			o.insert(u"no_forwards"_q, bool(channel->flags() & ChannelDataFlag::NoForwards));
			if (channel->membersCount() > 0) {
				o.insert(u"members_count"_q, channel->membersCount());
			}
			if (const auto linked = channel->linkedChat()) {
				o.insert(u"linked_discussion_peer_id"_q, QString::number(linked->id.value));
				o.insert(u"linked_discussion_title"_q, linked->name());
			}
		} else if (const auto chat = peer->asChat()) {
			if (chat->count > 0) {
				o.insert(u"members_count"_q, chat->count);
			}
		}
		if (const auto history = _session->data().historyLoaded(peer->id)) {
			const auto b = history->chatListBadgesState();
			o.insert(u"unread_count"_q, b.unreadCounter);
			o.insert(u"has_mention"_q, b.mention);
			o.insert(u"has_reaction"_q, b.reaction);
			o.insert(u"muted"_q, b.unreadMuted);
		}
		const auto note = Config::ContactNote(peer->id.value);
		if (!note.isEmpty()) {
			o.insert(u"local_note"_q, note);
		}
		recordAudit(toolName, peer->name(), u"OK"_q);
		reply->finishToolOk(o);
		return;
	}

	// -----------------------------------------------------------------
	// 5. read_messages (live MTPmessages_GetHistory / MTPmessages_GetReplies)
	// -----------------------------------------------------------------
	if (toolName == u"read_messages"_q) {
		const auto peer = ResolvePeerArg(_session, args.value(u"peer_id"_q));
		if (!peer) {
			recordAudit(toolName, u"peer not found"_q, u"ERR"_q);
			reply->finishToolError(u"Chat not found."_q);
			return;
		}
		if (!isPeerAllowed(peer)) {
			recordAudit(toolName, peer->name(), u"DENIED"_q);
			reply->finishToolError(u"Access denied: add this chat or its folder to MCP allowlist in HelixGram settings."_q);
			return;
		}
		const auto topicId = static_cast<qint64>(args.value(u"topic_id"_q).toDouble(0));
		const auto limit = std::clamp(args.value(u"limit"_q).toInt(30), 1, 200);
		const auto offsetId = static_cast<qint64>(args.value(u"offset_id"_q).toDouble(0));
		const auto onlyUnread = args.value(u"only_unread"_q).toBool(false);
		const auto includeDeleted = args.value(u"include_deleted"_q).toBool(true);

		reply->armTimeout();
		const auto sessionPtr = _session;
		const auto peerIdVal = peer->id;

		auto onDone = [this, reply, sessionPtr, peerIdVal, topicId, onlyUnread, includeDeleted](
				const MTPmessages_Messages &result) {
			if (reply->finished || _session != sessionPtr) {
				return;
			}
			const auto p = sessionPtr->data().peerLoaded(peerIdVal);
			if (!p) {
				reply->finishToolError(u"Peer became unavailable."_q);
				return;
			}
			const auto history = sessionPtr->data().history(p);
			std::vector<QJsonObject> msgs;
			qint64 minId = 0;

			auto processBatch = [&](
					const MTPVector<MTPMessage> &messages,
					const MTPVector<MTPChat> &chats,
					const MTPVector<MTPUser> &users) {
				sessionPtr->data().processUsers(users);
				sessionPtr->data().processChats(chats);
				for (const auto &m : messages.v) {
					if (const auto item = sessionPtr->data().addNewMessage(
							m, MessageFlags(), NewMessageType::Existing)) {
						if (minId == 0 || item->id.bare < minId) {
							minId = item->id.bare;
						}
						if (onlyUnread && !history->isServerSideUnread(item)) {
							continue;
						}
						msgs.push_back(SerializeItem(item));
					}
				}
			};
			result.match([&](const MTPDmessages_messages &d) {
				processBatch(d.vmessages(), d.vchats(), d.vusers());
			}, [&](const MTPDmessages_messagesSlice &d) {
				processBatch(d.vmessages(), d.vchats(), d.vusers());
			}, [&](const MTPDmessages_channelMessages &d) {
				processBatch(d.vmessages(), d.vchats(), d.vusers());
			}, [&](const MTPDmessages_messagesNotModified &) {
			});

			// Order chronologically (oldest -> newest) for natural reading.
			std::reverse(msgs.begin(), msgs.end());
			QJsonArray msgArr;
			for (const auto &mo : msgs) {
				msgArr.append(mo);
			}

			QJsonObject out;
			out.insert(u"peer_id"_q, QString::number(p->id.value));
			out.insert(u"bot_api_id"_q, BotApiIdForPeer(p));
			out.insert(u"chat_title"_q, p->name());
			if (topicId > 0) {
				out.insert(u"topic_id"_q, static_cast<double>(topicId));
				if (const auto forum = p->forum()) {
					if (const auto topic = forum->topicFor(MsgId(topicId))) {
						out.insert(u"topic_title"_q, topic->title());
					}
				}
			}
			out.insert(u"count"_q, msgArr.size());
			if (minId > 0) {
				out.insert(u"next_offset_id"_q, static_cast<double>(minId));
			}
			out.insert(u"messages"_q, msgArr);

			if (includeDeleted && topicId == 0 && !onlyUnread) {
				const auto deleted = HistoryStore::Instance().query(0, {}, p->id.value, 25);
				if (!deleted.empty()) {
					QJsonArray delArr;
					for (const auto &ev : deleted) {
						QJsonObject dobj;
						dobj.insert(u"id"_q, static_cast<double>(ev.msgId));
						dobj.insert(u"sender_name"_q, ev.senderName);
						dobj.insert(u"date"_q, QDateTime::fromSecsSinceEpoch(ev.messageDate).toUTC().toString(Qt::ISODate));
						dobj.insert(u"deleted_at"_q, QDateTime::fromSecsSinceEpoch(ev.eventDate).toUTC().toString(Qt::ISODate));
						dobj.insert(u"text"_q, ev.text);
						delArr.append(dobj);
					}
					out.insert(u"locally_preserved_deleted"_q, delArr);
				}
			}
			recordAudit(
				u"read_messages"_q,
				p->name() + (topicId > 0 ? QString(u" #%1"_q).arg(topicId) : QString()) + QString(u" (%1)"_q).arg(msgArr.size()),
				u"OK"_q);
			reply->finishToolOk(out);
		};

		auto onFail = [this, reply, name = peer->name()](const MTP::Error &error) {
			recordAudit(u"read_messages"_q, name + u": "_q + error.type(), u"ERR"_q);
			reply->finishToolError(u"Telegram API error: "_q + error.type());
		};

		if (topicId > 0) {
			_session->api().request(MTPmessages_GetReplies(
				peer->input(),
				MTP_int(static_cast<int32>(topicId)),
				MTP_int(static_cast<int32>(offsetId)),
				MTP_int(0),
				MTP_int(0),
				MTP_int(limit),
				MTP_int(0),
				MTP_int(0),
				MTP_long(0)
			)).done(std::move(onDone)).fail(std::move(onFail)).send();
		} else {
			_session->api().request(MTPmessages_GetHistory(
				peer->input(),
				MTP_int(static_cast<int32>(offsetId)),
				MTP_int(0),
				MTP_int(0),
				MTP_int(limit),
				MTP_int(0),
				MTP_int(0),
				MTP_long(0)
			)).done(std::move(onDone)).fail(std::move(onFail)).send();
		}
		return;
	}

	// -----------------------------------------------------------------
	// 6. search_messages (scoped or global filtered by MCP allowlist)
	// -----------------------------------------------------------------
	if (toolName == u"search_messages"_q) {
		const auto q = args.value(u"query"_q).toString().trimmed();
		if (q.isEmpty()) {
			recordAudit(toolName, u"empty query"_q, u"ERR"_q);
			reply->finishToolError(u"Query must not be empty."_q);
			return;
		}
		const auto limit = std::clamp(args.value(u"limit"_q).toInt(30), 1, 100);
		const auto topicId = static_cast<qint64>(args.value(u"topic_id"_q).toDouble(0));
		const auto hasPeerArg = args.contains(u"peer_id"_q)
			&& !args.value(u"peer_id"_q).isNull()
			&& !args.value(u"peer_id"_q).toString().trimmed().isEmpty();

		PeerData *peer = nullptr;
		if (hasPeerArg) {
			peer = ResolvePeerArg(_session, args.value(u"peer_id"_q));
			if (!peer) {
				recordAudit(toolName, u"peer not found"_q, u"ERR"_q);
				reply->finishToolError(u"Chat not found."_q);
				return;
			}
			if (!isPeerAllowed(peer)) {
				recordAudit(toolName, peer->name(), u"DENIED"_q);
				reply->finishToolError(u"Access denied: chat is not in MCP allowlist."_q);
				return;
			}
		}

		reply->armTimeout();
		const auto sessionPtr = _session;
		const auto scopeName = peer ? peer->name() : u"global"_q;

		auto onDone = [this, reply, sessionPtr, q, limit, scopeName](
				const MTPmessages_Messages &result) {
			if (reply->finished || _session != sessionPtr) {
				return;
			}
			QJsonArray msgArr;
			auto processBatch = [&](
					const MTPVector<MTPMessage> &messages,
					const MTPVector<MTPChat> &chats,
					const MTPVector<MTPUser> &users) {
				sessionPtr->data().processUsers(users);
				sessionPtr->data().processChats(chats);
				for (const auto &m : messages.v) {
					if (msgArr.size() >= limit) {
						break;
					}
					if (const auto item = sessionPtr->data().addNewMessage(
							m, MessageFlags(), NewMessageType::Existing)) {
						if (!isPeerAllowed(item->history()->peer)) {
							continue;
						}
						msgArr.append(SerializeItem(item));
					}
				}
			};
			result.match([&](const MTPDmessages_messages &d) {
				processBatch(d.vmessages(), d.vchats(), d.vusers());
			}, [&](const MTPDmessages_messagesSlice &d) {
				processBatch(d.vmessages(), d.vchats(), d.vusers());
			}, [&](const MTPDmessages_channelMessages &d) {
				processBatch(d.vmessages(), d.vchats(), d.vusers());
			}, [&](const MTPDmessages_messagesNotModified &) {
			});

			QJsonObject out;
			out.insert(u"query"_q, q);
			out.insert(u"scope"_q, scopeName);
			out.insert(u"count"_q, msgArr.size());
			out.insert(u"messages"_q, msgArr);
			recordAudit(u"search_messages"_q, scopeName + u": "_q + q + QString(u" (%1)"_q).arg(msgArr.size()), u"OK"_q);
			reply->finishToolOk(out);
		};
		auto onFail = [this, reply, scopeName](const MTP::Error &error) {
			recordAudit(u"search_messages"_q, scopeName + u": "_q + error.type(), u"ERR"_q);
			reply->finishToolError(u"Telegram API error: "_q + error.type());
		};

		if (peer) {
			using Flag = MTPmessages_Search::Flag;
			const auto flags = (topicId > 0)
				? Flag::f_top_msg_id
				: MTPmessages_Search::Flags(0);
			_session->api().request(MTPmessages_Search(
				MTP_flags(flags),
				peer->input(),
				MTP_string(q),
				MTP_inputPeerEmpty(),
				MTP_inputPeerEmpty(),
				MTP_vector<MTPReaction>(),
				MTP_int(static_cast<int32>(topicId)),
				MTP_inputMessagesFilterEmpty(),
				MTP_int(0),
				MTP_int(0),
				MTP_int(0),
				MTP_int(0),
				MTP_int(limit),
				MTP_int(0),
				MTP_int(0),
				MTP_long(0)
			)).done(std::move(onDone)).fail(std::move(onFail)).send();
		} else {
			// Over-fetch slightly when allowlist filters out non-allowed chats.
			const auto fetchLimit = std::min(100, std::max(limit, 60));
			_session->api().request(MTPmessages_SearchGlobal(
				MTP_flags(0),
				MTP_int(0),
				MTPInputChannel(),
				MTP_string(q),
				MTP_inputMessagesFilterEmpty(),
				MTP_int(0),
				MTP_int(0),
				MTP_int(0),
				MTP_inputPeerEmpty(),
				MTP_int(0),
				MTP_int(fetchLimit)
			)).done(std::move(onDone)).fail(std::move(onFail)).send();
		}
		return;
	}

	// -----------------------------------------------------------------
	// 7. get_message_thread (channel post comments OR group reply thread)
	// -----------------------------------------------------------------
	if (toolName == u"get_message_thread"_q) {
		const auto peer = ResolvePeerArg(_session, args.value(u"peer_id"_q));
		const auto msgId = static_cast<qint64>(args.value(u"msg_id"_q).toDouble(0));
		const auto limit = std::clamp(args.value(u"limit"_q).toInt(50), 1, 100);
		if (!peer || msgId <= 0) {
			recordAudit(toolName, u"invalid args"_q, u"ERR"_q);
			reply->finishToolError(u"Valid peer_id and positive msg_id are required."_q);
			return;
		}
		if (!isPeerAllowed(peer)) {
			recordAudit(toolName, peer->name(), u"DENIED"_q);
			reply->finishToolError(u"Access denied: chat is not in MCP allowlist."_q);
			return;
		}
		reply->armTimeout();
		const auto sessionPtr = _session;
		const auto sourceTitle = peer->name();

		auto fetchRepliesFor = [this, reply, sessionPtr, sourceTitle, limit](
				not_null<PeerData*> targetPeer,
				qint64 rootMsgId,
				const QJsonObject &rootPostJson) {
			sessionPtr->api().request(MTPmessages_GetReplies(
				targetPeer->input(),
				MTP_int(static_cast<int32>(rootMsgId)),
				MTP_int(0),
				MTP_int(0),
				MTP_int(0),
				MTP_int(limit),
				MTP_int(0),
				MTP_int(0),
				MTP_long(0)
			)).done([this, reply, sessionPtr, targetPeerId = targetPeer->id, sourceTitle, rootMsgId, rootPostJson](
					const MTPmessages_Messages &result) {
				if (reply->finished || _session != sessionPtr) {
					return;
				}
				std::vector<QJsonObject> replies;
				auto processBatch = [&](
						const MTPVector<MTPMessage> &messages,
						const MTPVector<MTPChat> &chats,
						const MTPVector<MTPUser> &users) {
					sessionPtr->data().processUsers(users);
					sessionPtr->data().processChats(chats);
					for (const auto &m : messages.v) {
						if (const auto item = sessionPtr->data().addNewMessage(
								m, MessageFlags(), NewMessageType::Existing)) {
							replies.push_back(SerializeItem(item));
						}
					}
				};
				result.match([&](const MTPDmessages_messages &d) {
					processBatch(d.vmessages(), d.vchats(), d.vusers());
				}, [&](const MTPDmessages_messagesSlice &d) {
					processBatch(d.vmessages(), d.vchats(), d.vusers());
				}, [&](const MTPDmessages_channelMessages &d) {
					processBatch(d.vmessages(), d.vchats(), d.vusers());
				}, [&](const MTPDmessages_messagesNotModified &) {
				});
				std::reverse(replies.begin(), replies.end());
				QJsonArray arr;
				for (const auto &r : replies) arr.append(r);

				QJsonObject out;
				out.insert(u"source_chat"_q, sourceTitle);
				out.insert(u"discussion_peer_id"_q, QString::number(targetPeerId.value));
				out.insert(u"root_msg_id"_q, static_cast<double>(rootMsgId));
				if (!rootPostJson.isEmpty()) {
					out.insert(u"root_message"_q, rootPostJson);
				}
				out.insert(u"replies_count"_q, arr.size());
				out.insert(u"replies"_q, arr);
				recordAudit(u"get_message_thread"_q, sourceTitle + QString(u" #%1 (%2)"_q).arg(rootMsgId).arg(arr.size()), u"OK"_q);
				reply->finishToolOk(out);
			}).fail([this, reply, sourceTitle](const MTP::Error &error) {
				recordAudit(u"get_message_thread"_q, sourceTitle + u": "_q + error.type(), u"ERR"_q);
				reply->finishToolError(u"Telegram API error: "_q + error.type());
			}).send();
		};

		if (peer->isBroadcast()) {
			_session->api().request(MTPmessages_GetDiscussionMessage(
				peer->input(),
				MTP_int(static_cast<int32>(msgId))
			)).done([this, reply, sessionPtr, fetchRepliesFor](
					const MTPmessages_DiscussionMessage &result) {
				if (reply->finished || _session != sessionPtr) {
					return;
				}
				result.match([&](const MTPDmessages_discussionMessage &data) {
					auto &owner = sessionPtr->data();
					owner.processUsers(data.vusers());
					owner.processChats(data.vchats());
					const auto &list = data.vmessages().v;
					if (list.isEmpty()) {
						reply->finishToolError(u"This channel post has no discussion thread."_q);
						return;
					}
					const auto discItem = owner.addNewMessage(
						list.front(), MessageFlags(), NewMessageType::Existing);
					if (!discItem) {
						reply->finishToolError(u"Failed to resolve discussion thread."_q);
						return;
					}
					fetchRepliesFor(
						discItem->history()->peer,
						discItem->id.bare,
						SerializeItem(discItem));
				});
			}).fail([this, reply, sourceTitle](const MTP::Error &error) {
				recordAudit(u"get_message_thread"_q, sourceTitle + u": "_q + error.type(), u"ERR"_q);
				reply->finishToolError(u"Discussion thread error: "_q + error.type());
			}).send();
		} else {
			QJsonObject rootJson;
			if (const auto existing = _session->data().message(peer->id, MsgId(msgId))) {
				rootJson = SerializeItem(existing);
			}
			fetchRepliesFor(peer, msgId, rootJson);
		}
		return;
	}

	// -----------------------------------------------------------------
	// 8. get_unread_summary
	// -----------------------------------------------------------------
	if (toolName == u"get_unread_summary"_q) {
		const auto folderId = args.value(u"folder_id"_q).toInt(0);
		const auto limit = std::clamp(args.value(u"limit"_q).toInt(50), 1, 200);
		if (folderId > 0 && Privacy::IsFolderHiddenByDuress(folderId)) {
			recordAudit(toolName, QString(u"folder=%1"_q).arg(folderId), u"DENIED"_q);
			reply->finishToolError(u"Folder is not accessible."_q);
			return;
		}
		const auto out = buildUnreadJson(folderId, limit);
		recordAudit(toolName, QString(u"folder=%1 -> %2"_q).arg(folderId).arg(out.value(u"unread_chats_returned"_q).toInt()), u"OK"_q);
		reply->finishToolOk(out);
		return;
	}

	// -----------------------------------------------------------------
	// 9. get_bookmarks_and_notes
	// -----------------------------------------------------------------
	if (toolName == u"get_bookmarks_and_notes"_q) {
		const auto q = args.value(u"query"_q).toString().trimmed();
		const auto res = buildBookmarksJson(args.value(u"peer_id"_q), q);
		if (res.contains(u"error"_q)) {
			recordAudit(toolName, q, u"DENIED"_q);
			reply->finishToolError(res.value(u"error"_q).toString());
		} else {
			recordAudit(toolName, q, u"OK"_q);
			reply->finishToolOk(res);
		}
		return;
	}

	// -----------------------------------------------------------------
	// 10. get_deleted_edited_history
	// -----------------------------------------------------------------
	if (toolName == u"get_deleted_edited_history"_q) {
		quint64 filterPeerId = 0;
		if (args.contains(u"peer_id"_q) && !args.value(u"peer_id"_q).isNull()
			&& !args.value(u"peer_id"_q).toString().trimmed().isEmpty()) {
			const auto p = ResolvePeerArg(_session, args.value(u"peer_id"_q));
			if (!p) {
				recordAudit(toolName, u"peer not found"_q, u"ERR"_q);
				reply->finishToolError(u"Chat not found."_q);
				return;
			}
			if (!isPeerAllowed(p)) {
				recordAudit(toolName, p->name(), u"DENIED"_q);
				reply->finishToolError(u"Access denied: chat is not in MCP allowlist."_q);
				return;
			}
			filterPeerId = p->id.value;
		}
		const auto kindStr = args.value(u"kind"_q).toString(u"all"_q).trimmed().toLower();
		int filterKind = -1;
		if (kindStr == u"deleted"_q) filterKind = 0;
		else if (kindStr == u"edited"_q) filterKind = 1;
		const auto q = args.value(u"query"_q).toString().trimmed();
		const auto limit = std::clamp(args.value(u"limit"_q).toInt(50), 1, 200);

		const auto events = HistoryStore::Instance().query(filterKind, q, filterPeerId, limit * 2);
		QJsonArray arr;
		for (const auto &ev : events) {
			if (Config::IsPeerHidden(ev.peerId)) continue;
			bool allowed = false;
			if (const auto p = _session->data().peerLoaded(PeerId(ev.peerId))) {
				allowed = isPeerAllowed(p);
			} else {
				allowed = Config::McpAllowAllChats() || Config::McpAllowedPeerIds().contains(ev.peerId);
			}
			if (!allowed) continue;

			QJsonObject eo;
			eo.insert(u"kind"_q, ev.kind == HistoryEvent::Kind::Deleted ? u"deleted"_q : u"edited"_q);
			eo.insert(u"peer_id"_q, QString::number(ev.peerId));
			eo.insert(u"peer_title"_q, ev.peerTitle);
			eo.insert(u"msg_id"_q, static_cast<double>(ev.msgId));
			eo.insert(u"sender"_q, ev.senderName);
			eo.insert(u"message_date"_q, QDateTime::fromSecsSinceEpoch(ev.messageDate).toUTC().toString(Qt::ISODate));
			eo.insert(u"event_date"_q, QDateTime::fromSecsSinceEpoch(ev.eventDate).toUTC().toString(Qt::ISODate));
			eo.insert(u"text"_q, ev.text);
			arr.append(eo);
			if (arr.size() >= limit) break;
		}
		QJsonObject out;
		out.insert(u"count"_q, arr.size());
		out.insert(u"events"_q, arr);
		recordAudit(toolName, QString(u"%1 (%2)"_q).arg(kindStr).arg(arr.size()), u"OK"_q);
		reply->finishToolOk(out);
		return;
	}

	// -----------------------------------------------------------------
	// 11. create_draft (safe local draft — never sends)
	// -----------------------------------------------------------------
	if (toolName == u"create_draft"_q) {
		const auto peer = ResolvePeerArg(_session, args.value(u"peer_id"_q));
		const auto text = args.value(u"text"_q).toString();
		const auto topicId = static_cast<qint64>(args.value(u"topic_id"_q).toDouble(0));
		const auto replyToMsgId = static_cast<qint64>(args.value(u"reply_to_msg_id"_q).toDouble(0));
		if (!peer) {
			recordAudit(toolName, u"peer not found"_q, u"ERR"_q);
			reply->finishToolError(u"Chat not found."_q);
			return;
		}
		if (!isPeerAllowed(peer)) {
			recordAudit(toolName, peer->name(), u"DENIED"_q);
			reply->finishToolError(u"Access denied: chat is not in MCP allowlist."_q);
			return;
		}
		const auto history = _session->data().history(peer);
		FullReplyTo replyTo;
		replyTo.topicRootId = MsgId(topicId);
		if (replyToMsgId > 0) {
			replyTo.messageId = FullMsgId(peer->id, MsgId(replyToMsgId));
		}
		const auto cursor = MessageCursor{
			int(text.size()),
			int(text.size()),
			Ui::kQFixedMax
		};
		history->setLocalDraft(std::make_unique<Data::Draft>(
			TextWithTags{ text, {} },
			replyTo,
			SuggestOptions(),
			cursor,
			Data::WebPageDraft()));
		history->clearLocalEditDraft(MsgId(topicId), PeerId());
		_session->changes().entryUpdated(
			history,
			Data::EntryUpdate::Flag::LocalDraftSet);
		if (topicId > 0) {
			if (const auto forum = peer->forum()) {
				if (const auto topic = forum->topicFor(MsgId(topicId))) {
					_session->changes().entryUpdated(
						topic,
						Data::EntryUpdate::Flag::LocalDraftSet);
				}
			}
		}
		QJsonObject out;
		out.insert(u"ok"_q, true);
		out.insert(u"peer_id"_q, QString::number(peer->id.value));
		out.insert(u"chat_title"_q, peer->name());
		if (topicId > 0) {
			out.insert(u"topic_id"_q, static_cast<double>(topicId));
		}
		out.insert(u"length"_q, int(text.size()));
		recordAudit(toolName, peer->name(), u"OK"_q);
		reply->finishToolOk(out);
		return;
	}

	// -----------------------------------------------------------------
	// 12. send_message (strictly gated behind explicit Config::McpAllowWrite)
	// -----------------------------------------------------------------
	if (toolName == u"send_message"_q) {
		if (!Config::McpAllowWrite()) {
			recordAudit(toolName, u"write disabled"_q, u"DENIED"_q);
			reply->finishToolError(
				u"Write access is disabled. Enable \"Allow sending messages (Write)\" in HelixGram+ -> MCP Server settings, or use create_draft instead."_q);
			return;
		}
		const auto peer = ResolvePeerArg(_session, args.value(u"peer_id"_q));
		const auto text = args.value(u"text"_q).toString().trimmed();
		const auto topicId = static_cast<qint64>(args.value(u"topic_id"_q).toDouble(0));
		const auto replyToMsgId = static_cast<qint64>(args.value(u"reply_to_msg_id"_q).toDouble(0));
		const auto silent = args.value(u"silent"_q).toBool(false);
		if (!peer || text.isEmpty()) {
			recordAudit(toolName, u"invalid args"_q, u"ERR"_q);
			reply->finishToolError(u"Valid peer_id and non-empty text are required."_q);
			return;
		}
		if (!isPeerAllowed(peer)) {
			recordAudit(toolName, peer->name(), u"DENIED"_q);
			reply->finishToolError(u"Access denied: chat is not in MCP allowlist."_q);
			return;
		}
		const auto history = _session->data().history(peer);
		Data::Thread *thread = history;
		if (topicId > 0) {
			if (const auto forum = peer->forum()) {
				if (const auto topic = forum->topicFor(MsgId(topicId))) {
					thread = topic;
				}
			}
		}
		Api::SendAction action(not_null<Data::Thread*>(thread));
		action.clearDraft = false;
		if (topicId > 0) {
			action.replyTo.topicRootId = MsgId(topicId);
		}
		if (replyToMsgId > 0) {
			action.replyTo.messageId = FullMsgId(peer->id, MsgId(replyToMsgId));
		}
		if (silent) {
			action.options.silent = true;
		}
		Api::MessageToSend message(std::move(action));
		message.textWithTags = { text, {} };
		_session->api().sendMessage(std::move(message));

		QJsonObject out;
		out.insert(u"ok"_q, true);
		out.insert(u"peer_id"_q, QString::number(peer->id.value));
		out.insert(u"chat_title"_q, peer->name());
		if (topicId > 0) {
			out.insert(u"topic_id"_q, static_cast<double>(topicId));
		}
		recordAudit(toolName, peer->name() + u": "_q + text.left(40), u"OK"_q);
		reply->finishToolOk(out);
		return;
	}

	recordAudit(toolName, u"unknown tool"_q, u"ERR"_q);
	reply->finishToolError(u"Unknown tool: "_q + toolName);
}

// =========================================================================
// Native UI Dialogs: Allowlist Manager, Audit Log, Client Config Snippet
// =========================================================================

void ShowMcpAllowlistBox(not_null<Window::SessionController*> controller) {
	if (Privacy::IsDuressActive()) {
		return;
	}
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"MCP Allowed Folders & Chats"_q,
			u"Разрешённые папки и чаты для MCP"_q)));

		const auto content = box->verticalLayout();
		box->addRow(object_ptr<Ui::FlatLabel>(
			content,
			rpl::single(Tr(
				u"Select which folders or individual groups/channels AI agents can read via MCP. Hidden Vault chats are always blocked."_q,
				u"Выберите папки или отдельные группы/каналы, которые AI-агенты смогут читать через MCP. Чаты из Сейфа заблокированы всегда."_q)),
			st::boxDividerLabel));
		Ui::AddSkip(content);

		const auto searchField = box->addRow(object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(Tr(u"Filter folders or chats..."_q, u"Поиск папки или чата..."_q)),
			QString()));

		const auto listWrap = content->add(object_ptr<Ui::VerticalLayout>(content));
		const auto session = &controller->session();

		const auto rebuild = std::make_shared<Fn<void()>>();
		*rebuild = [=] {
			while (listWrap->count() > 0) {
				delete listWrap->widgetAt(0);
			}
			const auto q = searchField->getLastText().trimmed();
			const auto allowedFolders = Config::McpAllowedFolderIds();
			const auto allowedPeers = Config::McpAllowedPeerIds();

			// Folders section
			const auto &filters = session->data().chatsFilters().list();
			bool addedFolderHeader = false;
			for (const auto &f : filters) {
				if (f.id() == 0 || Privacy::IsFolderHiddenByDuress(f.id())) {
					continue;
				}
				const auto title = f.title().text.text;
				if (!q.isEmpty() && !title.contains(q, Qt::CaseInsensitive)) {
					continue;
				}
				if (!addedFolderHeader) {
					Ui::AddSubsectionTitle(listWrap, rpl::single(Tr(u"Folders"_q, u"Папки"_q)));
					addedFolderHeader = true;
				}
				const auto fid = int(f.id());
				const auto btn = Settings::AddButtonWithIcon(
					listWrap,
					rpl::single(u"📁 "_q + title),
					st::settingsButtonNoIcon);
				btn->toggleOn(rpl::single(allowedFolders.contains(fid)));
				btn->toggledChanges(
				) | rpl::on_next([fid](bool v) {
					Config::Instance().setFolderMcpAllowed(fid, v);
				}, btn->lifetime());
			}

			if (addedFolderHeader) {
				Ui::AddSkip(listWrap);
				Ui::AddDivider(listWrap);
				Ui::AddSkip(listWrap);
			}

			// Individual chats section
			Ui::AddSubsectionTitle(listWrap, rpl::single(Tr(u"Chats, Groups & Channels"_q, u"Чаты, группы и каналы"_q)));
			int shown = 0;
			if (const auto list = session->data().chatsList()) {
				for (const auto &row : list->indexed()->all()) {
					const auto history = row->history();
					if (!history) continue;
					const auto peer = history->peer;
					if (Config::IsPeerHidden(peer->id.value)) continue;
					if (!q.isEmpty()
						&& !peer->name().contains(q, Qt::CaseInsensitive)
						&& !peer->username().contains(q, Qt::CaseInsensitive)) {
						continue;
					}
					QString tag;
					if (peer->isForum()) tag = u"[Forum] "_q;
					else if (peer->isChannel()) tag = peer->isMegagroup() ? u"[Group] "_q : u"[Channel] "_q;
					else if (peer->isChat()) tag = u"[Group] "_q;
					const auto pid = peer->id.value;
					const auto btn = Settings::AddButtonWithIcon(
						listWrap,
						rpl::single(tag + peer->name()),
						st::settingsButtonNoIcon);
					btn->toggleOn(rpl::single(allowedPeers.contains(pid)));
					btn->toggledChanges(
					) | rpl::on_next([pid](bool v) {
						Config::Instance().setPeerMcpAllowed(pid, v);
					}, btn->lifetime());
					if (++shown >= 120) {
						break;
					}
				}
			}
			if (shown == 0) {
				listWrap->add(
					object_ptr<Ui::FlatLabel>(
						listWrap,
						rpl::single(Tr(u"No matching chats found."_q, u"Подходящие чаты не найдены."_q)),
						st::boxDividerLabel),
					st::boxRowPadding);
			}
		};

		searchField->changes() | rpl::on_next([=] {
			(*rebuild)();
		}, searchField->lifetime());
		(*rebuild)();

		box->addButton(rpl::single(Tr(u"Done"_q, u"Готово"_q)), [=] {
			box->closeBox();
		});
	}));
}

void ShowMcpAuditLogBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"MCP Server Audit Log"_q,
			u"Журнал обращений MCP"_q)));

		const auto content = box->verticalLayout();
		const auto entries = McpServer::Instance().auditLog();
		if (entries.empty()) {
			box->addRow(object_ptr<Ui::FlatLabel>(
				content,
				rpl::single(Tr(
					u"No MCP requests recorded yet."_q,
					u"Запросов от MCP-агентов пока не было."_q)),
				st::boxDividerLabel));
		} else {
			QStringList lines;
			for (const auto &e : entries) {
				const auto ts = QDateTime::fromSecsSinceEpoch(e.timestampSec).toString(u"HH:mm:ss"_q);
				lines.append(QString(u"[%1] %2 • %3%4"_q)
					.arg(ts, e.status, e.tool, e.summary.isEmpty() ? QString() : (u" ("_q + e.summary + u")"_q)));
			}
			const auto lbl = box->addRow(object_ptr<Ui::FlatLabel>(
				content,
				rpl::single(lines.join('\n')),
				st::boxLabel));
			lbl->setSelectable(true);
		}

		if (!entries.empty()) {
			box->addLeftButton(rpl::single(Tr(u"Clear"_q, u"Очистить"_q)), [=] {
				McpServer::Instance().clearAuditLog();
				controller->showToast(Tr(u"MCP log cleared"_q, u"Журнал MCP очищен"_q));
				box->closeBox();
			});
		}
		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

void ShowMcpConfigSnippetBox(not_null<Window::SessionController*> controller) {
	const auto jsonText = McpServer::Instance().buildClientConfigJson();
	const auto sseUrl = McpServer::Instance().sseEndpointUrl();
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"MCP Client Config (JSON)"_q,
			u"Конфиг MCP для агента (JSON)"_q)));

		const auto content = box->verticalLayout();
		box->addRow(object_ptr<Ui::FlatLabel>(
			content,
			rpl::single(Tr(
				u"Paste this into Antigravity, Cursor, Claude Code, or VS Code MCP config.\nLegacy SSE endpoint: %1"_q,
				u"Вставьте этот JSON в настройки MCP (Antigravity, Cursor, Claude Code, VS Code).\nРезервный SSE endpoint: %1"_q).arg(sseUrl)),
			st::boxDividerLabel));
		Ui::AddSkip(content);

		const auto lbl = box->addRow(object_ptr<Ui::FlatLabel>(
			content,
			rpl::single(jsonText),
			st::boxLabel));
		lbl->setSelectable(true);

		box->addLeftButton(rpl::single(Tr(u"Copy JSON"_q, u"Копировать JSON"_q)), [=] {
			QGuiApplication::clipboard()->setText(jsonText);
			controller->showToast(Tr(u"MCP config copied"_q, u"Конфиг MCP скопирован"_q));
		});
		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

} // namespace Helix
