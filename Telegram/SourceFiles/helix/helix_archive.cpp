// HelixGram Desktop — HelixArchive ZIP chat/selection exporter implementation.
#include "helix/helix_archive.h"

#include "apiwrap.h"
#include "base/timer.h"
#include "data/data_document.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "helix/helix_config.h"
#include "helix/helix_history_store.h"
#include "helix/helix_version.h"
#include "helix/helix_zip_writer.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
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
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMap>
#include <QtCore/QStandardPaths>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QDesktopServices>
#include <QtGui/QGuiApplication>
#include <QtWidgets/QFileDialog>

#include <algorithm>

namespace Helix {
namespace {

struct ExportRecord {
	qint64 id = 0;
	qint64 date = 0;
	QString sender;
	bool outgoing = false;
	bool deletedLocally = false;
	QString text;
	QString mediaFile;
	QString mediaDiskPath;
	QStringList edits;
};

QString EscapeHtml(const QString &s) {
	QString out = s;
	out.replace('&', u"&amp;"_q);
	out.replace('<', u"&lt;"_q);
	out.replace('>', u"&gt;"_q);
	out.replace('"', u"&quot;"_q);
	out.replace('\n', u"<br>"_q);
	return out;
}

QString SanitizeName(const QString &name) {
	QString out;
	out.reserve(name.size());
	for (const auto ch : name) {
		if (ch.isLetterOrNumber() || ch == '_' || ch == '-' || ch == '.') {
			out.append(ch);
		} else if (ch.isSpace()) {
			out.append('_');
		}
	}
	if (out.isEmpty()) {
		return u"chat"_q;
	}
	return out.left(48);
}

QString SanitizeArchiveFileName(const QString &raw, const QString &fallback) {
	const auto trimmed = raw.trimmed();
	QString out;
	out.reserve(trimmed.size());
	for (const auto ch : trimmed) {
		if (ch.unicode() < 32
			|| ch == '/' || ch == '\\' || ch == ':' || ch == '*'
			|| ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') {
			out.append('_');
		} else {
			out.append(ch);
		}
	}
	while (out.endsWith('.') || out.endsWith(' ')) {
		out.chop(1);
	}
	if (out.endsWith(u".zip"_q, Qt::CaseInsensitive)) {
		out.chop(4);
		while (out.endsWith('.') || out.endsWith(' ')) {
			out.chop(1);
		}
	}
	out = out.trimmed().left(120);
	if (out.isEmpty()) {
		out = fallback;
	}
	return out + u".zip"_q;
}

QByteArray RenderJson(const QString &chatTitle, quint64 peerId, const std::vector<ExportRecord> &records) {
	QJsonObject root;
	root.insert(u"app"_q, u"HelixGram Desktop"_q);
	root.insert(u"version"_q, QString::fromLatin1(kVersionStr));
	root.insert(u"exported_at"_q, QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
	root.insert(u"chat_title"_q, chatTitle);
	root.insert(u"peer_id"_q, QString::number(peerId));
	root.insert(u"message_count"_q, static_cast<int>(records.size()));

	QJsonArray msgs;
	for (const auto &r : records) {
		QJsonObject o;
		o.insert(u"id"_q, static_cast<double>(r.id));
		o.insert(u"date"_q, QDateTime::fromSecsSinceEpoch(r.date).toString(Qt::ISODate));
		o.insert(u"sender"_q, r.sender);
		o.insert(u"outgoing"_q, r.outgoing);
		if (r.deletedLocally) {
			o.insert(u"deleted_locally"_q, true);
		}
		o.insert(u"text"_q, r.text);
		if (!r.mediaFile.isEmpty()) {
			o.insert(u"media"_q, r.mediaFile);
		}
		if (!r.edits.isEmpty()) {
			QJsonArray ed;
			for (const auto &e : r.edits) {
				ed.append(e);
			}
			o.insert(u"previous_edits"_q, ed);
		}
		msgs.append(o);
	}
	root.insert(u"messages"_q, msgs);
	return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

QByteArray RenderMarkdown(const QString &chatTitle, const std::vector<ExportRecord> &records) {
	QString md;
	md += u"# "_q + chatTitle + u"\n\n"_q;
	md += u"_Exported with HelixGram Desktop on "_q
		+ QDateTime::currentDateTime().toString(u"yyyy-MM-dd HH:mm"_q)
		+ u"_\n\n"_q;
	for (const auto &r : records) {
		const auto ts = QDateTime::fromSecsSinceEpoch(r.date).toString(u"yyyy-MM-dd HH:mm"_q);
		md += QString(u"### [%1] %2 (#%3)%4\n"_q).arg(
			ts,
			r.sender,
			QString::number(r.id),
			r.deletedLocally ? u" [DELETED]"_q : QString());
		if (!r.text.isEmpty()) {
			md += r.text + u"\n"_q;
		}
		if (!r.mediaFile.isEmpty()) {
			md += u"> Attachment: `"_q + r.mediaFile + u"`\n"_q;
		}
		for (const auto &e : r.edits) {
			md += u"> Previous edit: "_q + e + u"\n"_q;
		}
		md += u"\n"_q;
	}
	return md.toUtf8();
}

QByteArray RenderHtml(const QString &chatTitle, const std::vector<ExportRecord> &records) {
	QString html;
	html.reserve(records.size() * 256 + 4096);
	html += u"<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\">"
		"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
		"<title>"_q + EscapeHtml(chatTitle) + u" — HelixGram Archive</title>"
		"<style>"
		":root{--bg:#0f1419;--card:#18222d;--out:#2b5278;--fg:#e7edf3;--muted:#8b9bb0;--border:#263445;--del:#b83232}"
		"body.light{--bg:#f4f6f9;--card:#ffffff;--out:#e3f2fd;--fg:#161b22;--muted:#5c6b7a;--border:#d8e0ea;--del:#c62828}"
		"body{margin:0;background:var(--bg);color:var(--fg);font:14px/1.5 -apple-system,Segoe UI,Roboto,sans-serif}"
		"header{position:sticky;top:0;z-index:5;background:var(--card);border-bottom:1px solid var(--border);padding:12px 16px;display:flex;gap:12px;align-items:center;flex-wrap:wrap}"
		"header h1{margin:0;font-size:17px;flex:1}"
		"input{padding:7px 10px;border-radius:8px;border:1px solid var(--border);background:var(--bg);color:var(--fg);min-width:220px}"
		"button{padding:7px 12px;border-radius:8px;border:1px solid var(--border);background:var(--bg);color:var(--fg);cursor:pointer}"
		"main{max-width:900px;margin:16px auto;padding:0 12px 48px}"
		".msg{background:var(--card);border:1px solid var(--border);border-radius:12px;padding:10px 14px;margin:8px 0}"
		".msg.out{background:var(--out)}"
		".msg.del{border-left:4px solid var(--del)}"
		".meta{font-size:12px;color:var(--muted);margin-bottom:4px;display:flex;gap:8px;justify-content:space-between}"
		".sender{font-weight:600;color:var(--fg)}"
		".badge{color:#fff;background:var(--del);padding:1px 6px;border-radius:4px;font-size:11px}"
		".att{margin-top:6px;font-size:12px;color:var(--muted)}"
		".edit{margin-top:6px;padding:6px 8px;border-left:2px solid var(--muted);font-size:12px;color:var(--muted)}"
		"</style></head><body>"
		"<header><h1>"_q + EscapeHtml(chatTitle) + u" ("_q + QString::number(records.size()) + u")</h1>"
		"<input id=\"q\" placeholder=\"Search messages...\" oninput=\"flt()\">"
		"<button onclick=\"document.body.classList.toggle('light')\">Theme</button></header><main id=\"list\">"_q;

	for (const auto &r : records) {
		const auto ts = QDateTime::fromSecsSinceEpoch(r.date).toString(u"yyyy-MM-dd HH:mm"_q);
		QString cls = u"msg"_q;
		if (r.outgoing) {
			cls += u" out"_q;
		}
		if (r.deletedLocally) {
			cls += u" del"_q;
		}
		html += u"<div class=\""_q + cls + u"\" id=\"m"_q + QString::number(r.id) + u"\">"_q;
		html += u"<div class=\"meta\"><span class=\"sender\">"_q + EscapeHtml(r.sender) + u"</span><span>"_q;
		if (r.deletedLocally) {
			html += u"<span class=\"badge\">DELETED</span> "_q;
		}
		html += u"#"_q + QString::number(r.id) + u" • "_q + ts + u"</span></div>"_q;
		html += u"<div class=\"body\">"_q + EscapeHtml(r.text) + u"</div>"_q;
		if (!r.mediaFile.isEmpty()) {
			html += u"<div class=\"att\"><a href=\""_q + EscapeHtml(r.mediaFile) + u"\">"_q
				+ EscapeHtml(r.mediaFile) + u"</a></div>"_q;
		}
		for (const auto &e : r.edits) {
			html += u"<div class=\"edit\">Previous edit: "_q + EscapeHtml(e) + u"</div>"_q;
		}
		html += u"</div>"_q;
	}
	html += u"</main><script>function flt(){var q=document.getElementById('q').value.toLowerCase();"
		"for(var el of document.querySelectorAll('.msg')){el.style.display=el.innerText.toLowerCase().includes(q)?'':'none';}}"
		"</script></body></html>"_q;
	return html.toUtf8();
}

ExportRecord RecordFromItem(not_null<HistoryItem*> item, bool includeMedia, qint64 maxBytes) {
	ExportRecord r;
	r.id = item->id.bare;
	r.date = static_cast<qint64>(item->date());
	r.sender = item->from()->name();
	r.outgoing = item->out();
	r.deletedLocally = HistoryStore::Instance().isMarkedDeleted(item->fullId());
	r.text = item->originalText().text;

	if (includeMedia) {
		if (const auto media = item->media()) {
			if (const auto doc = media->document()) {
				const auto path = doc->filepath(true);
				if (!path.isEmpty()) {
					const QFileInfo fi(path);
					if (fi.exists() && fi.isFile() && (maxBytes <= 0 || fi.size() <= maxBytes)) {
						r.mediaDiskPath = path;
						r.mediaFile = u"media/"_q + QString::number(r.id) + u"_"_q + SanitizeName(fi.fileName());
					}
				}
			}
		}
	}
	if (r.text.isEmpty() && !r.mediaFile.isEmpty()) {
		r.text = u"[Attachment]"_q;
	}
	return r;
}

} // namespace

void CopyFormattedTranscript(
		not_null<Window::SessionController*> controller,
		const std::vector<not_null<HistoryItem*>> &items) {
	if (items.empty()) {
		return;
	}
	auto sorted = items;
	std::sort(sorted.begin(), sorted.end(), [](not_null<HistoryItem*> a, not_null<HistoryItem*> b) {
		return a->id < b->id;
	});
	QString out;
	for (const auto &item : sorted) {
		const auto ts = QDateTime::fromSecsSinceEpoch(static_cast<qint64>(item->date()))
			.toString(u"yyyy-MM-dd HH:mm"_q);
		auto body = item->originalText().text;
		if (body.isEmpty() && item->media() != nullptr) {
			body = u"[Media]"_q;
		}
		out += QString(u"[%1] %2: %3\n"_q).arg(ts, item->from()->name(), body);
	}
	QGuiApplication::clipboard()->setText(out.trimmed());
	controller->showToast(Tr(
		u"Transcript copied (%1 messages)"_q,
		u"Диалог скопирован (%1 сообщ.)"_q).arg(sorted.size()));
}

void ShowArchiveBox(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer,
		std::vector<FullMsgId> selectedIds,
		MsgId topicRootId,
		QString topicTitle) {
	const auto weakCtrl = base::make_weak(controller);
	const auto isSelection = !selectedIds.empty();
	const auto isTopic = (!isSelection && topicRootId != 0);
	const auto cleanTopicTitle = topicTitle.trimmed();
	const auto exportTitle = (isTopic && !cleanTopicTitle.isEmpty())
		? (peer->name() + u" — "_q + cleanTopicTitle)
		: peer->name();
	const auto defaultBaseName = isTopic
		? QString(u"HelixArchive_%1_%2_%3"_q)
			.arg(SanitizeName(peer->name()))
			.arg(SanitizeName(cleanTopicTitle.isEmpty()
				? QString(u"topic_%1"_q).arg(topicRootId.bare)
				: cleanTopicTitle))
			.arg(QDateTime::currentDateTime().toString(u"yyyyMMdd_HHmm"_q))
		: QString(u"HelixArchive_%1_%2"_q)
			.arg(SanitizeName(peer->name()))
			.arg(QDateTime::currentDateTime().toString(u"yyyyMMdd_HHmm"_q));

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"HelixArchive — ZIP Export"_q,
			u"HelixArchive — Экспорт в ZIP"_q)));

		const auto subtitle = isSelection
			? Tr(u"Exporting %1 selected messages from %2"_q, u"Экспорт %1 выделенных сообщений из %2"_q)
				.arg(selectedIds.size()).arg(peer->name())
			: isTopic
			? Tr(u"Export topic \"%1\" (%2) — works even with forwarding disabled"_q,
				u"Экспорт ветки «%1» (%2) — работает даже при запрете сохранения"_q)
				.arg(cleanTopicTitle.isEmpty()
					? QString(u"#%1"_q).arg(topicRootId.bare)
					: cleanTopicTitle,
					peer->name())
			: Tr(u"Export chat \"%1\" (works even with forwarding disabled)"_q,
				u"Экспорт чата «%1» (работает даже при запрете сохранения)"_q)
				.arg(peer->name());
		box->addRow(object_ptr<Ui::FlatLabel>(box, rpl::single(subtitle), st::boxLabel));

		const auto htmlCheck = box->addRow(object_ptr<Ui::Checkbox>(
			box, Tr(u"Interactive offline HTML viewer"_q, u"Интерактивный офлайн HTML"_q), true));
		const auto jsonCheck = box->addRow(object_ptr<Ui::Checkbox>(
			box, Tr(u"Structured JSON"_q, u"Структурированный JSON"_q), true));
		const auto mdCheck = box->addRow(object_ptr<Ui::Checkbox>(
			box, Tr(u"LLM-friendly Markdown (.md)"_q, u"Markdown (.md) для нейросетей"_q), true));
		const auto mediaCheck = box->addRow(object_ptr<Ui::Checkbox>(
			box, Tr(u"Include cached/downloaded media files"_q, u"Включать кэшированные медиафайлы"_q), true));
		const auto deletedCheck = box->addRow(object_ptr<Ui::Checkbox>(
			box, Tr(u"Merge local deleted & edited history"_q, u"Добавить локальную историю удалённых и правок"_q),
			Config::ArchiveIncludeDeleted()));

		const auto limitOptions = std::vector<int>{ 500, 2000, 10000, 0 };
		const auto limitIdx = box->lifetime().make_state<int>(1); // default 2000
		if (!isSelection) {
			const auto limitBtn = Settings::AddButtonWithLabel(
				box->verticalLayout(),
				rpl::single(Tr(u"Message limit"_q, u"Лимит сообщений"_q)),
				rpl::single(u"2000"_q),
				st::settingsButtonNoIcon);
			limitBtn->setClickedCallback([=] {
				*limitIdx = (*limitIdx + 1) % static_cast<int>(limitOptions.size());
				const auto lim = limitOptions[*limitIdx];
				const auto text = (lim <= 0)
					? Tr(u"Limit: All messages"_q, u"Лимит: Все сообщения"_q)
					: Tr(u"Limit: %1 messages"_q, u"Лимит: %1 сообщений"_q).arg(lim);
				controller->showToast(text);
			});
		}

		const auto archiveNameField = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr(
				u"Archive file name (.zip)"_q,
				u"Имя файла архива (.zip)"_q)),
			defaultBaseName));

		const auto passwordField = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr(
				u"Optional ZIP password (WinZip AES-256)"_q,
				u"Пароль архива (опционально, WinZip AES-256)"_q))));

		const auto statusLabel = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(QString()),
			st::boxLabel));

		struct ExportState {
			bool running = false;
			bool cancelled = false;
			mtpRequestId reqId = 0;
			QMap<qint64, ExportRecord> collected;
			QString outPath;
			QString password;
			bool wantHtml = true;
			bool wantJson = true;
			bool wantMd = true;
			bool wantMedia = true;
			bool wantDeleted = true;
			int maxMessages = 2000;
			qint64 maxMediaBytes = 50LL * 1024 * 1024;
			std::unique_ptr<base::Timer> delayTimer;
		};
		const auto state = box->lifetime().make_state<ExportState>();
		box->lifetime().add([=] {
			state->cancelled = true;
			if (state->delayTimer) {
				state->delayTimer->cancel();
			}
			if (state->reqId && weakCtrl.get()) {
				weakCtrl.get()->session().api().request(state->reqId).cancel();
				state->reqId = 0;
			}
		});

		const auto finalizeZip = [=] {
			if (state->cancelled) {
				return;
			}
			// Merge local deleted & edited events for this peer.
			if (state->wantDeleted) {
				const auto events = HistoryStore::Instance().forPeer(peer->id.value);
				for (const auto &ev : events) {
					if (isSelection || isTopic) {
						if (!state->collected.contains(ev.msgId)) {
							continue;
						}
					}
					if (ev.kind == HistoryEvent::Kind::Deleted) {
						if (!state->collected.contains(ev.msgId)) {
							ExportRecord dr;
							dr.id = ev.msgId;
							dr.date = ev.messageDate > 0 ? ev.messageDate : ev.eventDate;
							dr.sender = ev.senderName;
							dr.deletedLocally = true;
							dr.text = ev.text;
							state->collected.insert(dr.id, dr);
						} else {
							state->collected[ev.msgId].deletedLocally = true;
						}
					} else if (ev.kind == HistoryEvent::Kind::Edited) {
						if (state->collected.contains(ev.msgId)) {
							state->collected[ev.msgId].edits.append(ev.text);
						}
					}
				}
			}

			std::vector<ExportRecord> ordered;
			ordered.reserve(state->collected.size());
			for (auto it = state->collected.cbegin(); it != state->collected.cend(); ++it) {
				ordered.push_back(it.value());
			}
			std::sort(ordered.begin(), ordered.end(), [](const ExportRecord &a, const ExportRecord &b) {
				return a.id < b.id;
			});

			statusLabel->setText(Tr(
				u"Writing ZIP archive (%1 messages)..."_q,
				u"Запись ZIP-архива (%1 сообщений)..."_q).arg(ordered.size()));

			ZipWriter zip(state->outPath, state->password);
			bool ok = zip.open();
			if (ok && state->wantHtml) {
				ok = zip.addEntry(u"index.html"_q, RenderHtml(exportTitle, ordered));
			}
			if (ok && state->wantJson) {
				ok = zip.addEntry(u"messages.json"_q, RenderJson(exportTitle, peer->id.value, ordered));
			}
			if (ok && state->wantMd) {
				ok = zip.addEntry(u"messages.md"_q, RenderMarkdown(exportTitle, ordered));
			}
			if (ok && state->wantMedia) {
				for (const auto &r : ordered) {
					if (!r.mediaFile.isEmpty() && !r.mediaDiskPath.isEmpty()) {
						[[maybe_unused]] const auto added = zip.addFile(r.mediaFile, r.mediaDiskPath);
					}
				}
			}
			if (ok) {
				ok = zip.finish();
			}
			state->running = false;
			if (ok) {
				statusLabel->setText(Tr(
					u"Done! Saved %1 messages to %2"_q,
					u"Готово! Сохранено %1 сообщений в %2"_q)
					.arg(ordered.size()).arg(state->outPath));
				QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(state->outPath).absolutePath()));
				if (const auto s = weakCtrl.get()) {
					s->showToast(Tr(u"HelixArchive ZIP saved!"_q, u"Архив HelixArchive сохранён!"_q));
				}
			} else {
				statusLabel->setText(Tr(u"Failed to write ZIP archive."_q, u"Ошибка записи ZIP-архива."_q));
			}
		};

		const auto fetchNext = std::make_shared<Fn<void(MsgId)>>();
		*fetchNext = [=](MsgId offsetId) {
			const auto strong = weakCtrl.get();
			if (!strong || state->cancelled) {
				return;
			}
			statusLabel->setText(Tr(
				u"Fetching history: %1 messages..."_q,
				u"Загрузка истории: %1 сообщений..."_q).arg(state->collected.size()));

			auto onDone = [=](const MTPmessages_Messages &result) {
				state->reqId = 0;
				const auto s = weakCtrl.get();
				if (!s || state->cancelled) {
					return;
				}
				MsgId minId = offsetId;
				int batchCount = 0;

				auto processBatch = [&](
						const MTPVector<MTPMessage> &messages,
						const MTPVector<MTPChat> &chats,
						const MTPVector<MTPUser> &users) {
					s->session().data().processUsers(users);
					s->session().data().processChats(chats);
					for (const auto &m : messages.v) {
						++batchCount;
						if (const auto item = s->session().data().addNewMessage(
								m, MessageFlags(), NewMessageType::Existing)) {
							if (minId == 0 || item->id < minId) {
								minId = item->id;
							}
							state->collected.insert(
								item->id.bare,
								RecordFromItem(item, state->wantMedia, state->maxMediaBytes));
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

				const auto reachedLimit = (state->maxMessages > 0
					&& state->collected.size() >= state->maxMessages);
				if (batchCount == 0 || minId == offsetId || minId <= 1 || reachedLimit) {
					finalizeZip();
					return;
				}
				// Gentle 350ms pacing to avoid Telegram FLOOD_WAIT.
				state->delayTimer = std::make_unique<base::Timer>([=] {
					(*fetchNext)(minId);
				});
				state->delayTimer->callOnce(350);
			};

			auto onFail = [=](const MTP::Error &error) {
				state->reqId = 0;
				if (state->cancelled) {
					return;
				}
				statusLabel->setText(Tr(
					u"Stopped on API error (%1). Saving %2 fetched messages..."_q,
					u"Остановлено (%1). Сохраняю %2 загруженных сообщений..."_q)
					.arg(error.type()).arg(state->collected.size()));
				finalizeZip();
			};

			if (isTopic) {
				state->reqId = strong->session().api().request(MTPmessages_GetReplies(
					peer->input(),
					MTP_int(topicRootId),
					MTP_int(offsetId),
					MTP_int(0),
					MTP_int(0),
					MTP_int(100),
					MTP_int(0),
					MTP_int(0),
					MTP_long(0)
				)).done(std::move(onDone)).fail(std::move(onFail)).send();
			} else {
				state->reqId = strong->session().api().request(MTPmessages_GetHistory(
					peer->input(),
					MTP_int(offsetId),
					MTP_int(0),
					MTP_int(0),
					MTP_int(100),
					MTP_int(0),
					MTP_int(0),
					MTP_long(0)
				)).done(std::move(onDone)).fail(std::move(onFail)).send();
			}
		};

		box->addButton(rpl::single(Tr(u"Export ZIP"_q, u"Экспортировать ZIP"_q)), [=] {
			if (state->running) {
				return;
			}
			const auto dlDir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
			const auto desiredName = SanitizeArchiveFileName(
				archiveNameField->getLastText(),
				defaultBaseName);
			const auto savePath = QFileDialog::getSaveFileName(
				box,
				Tr(u"Save HelixArchive ZIP"_q, u"Сохранить архив HelixArchive"_q),
				QDir(dlDir.isEmpty() ? Config::DataDir() : dlDir).filePath(desiredName),
				u"ZIP Archive (*.zip)"_q);
			if (savePath.isEmpty()) {
				return;
			}

			state->running = true;
			state->cancelled = false;
			state->collected.clear();
			state->outPath = savePath;
			state->password = passwordField->getLastText();
			state->wantHtml = htmlCheck->checked();
			state->wantJson = jsonCheck->checked();
			state->wantMd = mdCheck->checked();
			state->wantMedia = mediaCheck->checked();
			state->wantDeleted = deletedCheck->checked();
			state->maxMessages = isSelection ? 0 : limitOptions[*limitIdx];
			const auto mb = Config::ArchiveMaxFileMb();
			state->maxMediaBytes = (mb > 0) ? (qint64(mb) * 1024 * 1024) : 0;

			if (isSelection) {
				for (const auto &fullId : selectedIds) {
					if (const auto item = controller->session().data().message(fullId)) {
						state->collected.insert(
							item->id.bare,
							RecordFromItem(item, state->wantMedia, state->maxMediaBytes));
					}
				}
				finalizeZip();
			} else {
				(*fetchNext)(MsgId(0));
			}
		});

		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

} // namespace Helix
