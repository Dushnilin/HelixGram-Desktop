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
#include "helix/helix_zip_reader.h"
#include "helix/helix_zip_writer.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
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

		const auto incKey = QString(u"%1_%2"_q).arg(peer->id.value).arg(topicRootId.bare);
		const auto lastExportedId = Config::ArchiveLastMsgId(incKey);
		Ui::Checkbox *incrementalCheck = nullptr;
		if (!isSelection && lastExportedId > 0) {
			incrementalCheck = box->addRow(object_ptr<Ui::Checkbox>(
				box,
				Tr(
					u"Incremental: only new messages since #%1"_q,
					u"Инкрементально: только новые после #%1"_q).arg(lastExportedId),
				true));
		}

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
			qint64 minMsgIdExclusive = 0;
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
				if (!isSelection && !ordered.empty()) {
					const auto newestId = ordered.back().id;
					if (newestId > Config::ArchiveLastMsgId(incKey)) {
						Config::Instance().setArchiveLastMsgId(incKey, newestId);
					}
				}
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
				bool hitIncrementalFloor = false;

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
							if (state->minMsgIdExclusive > 0
								&& item->id.bare <= state->minMsgIdExclusive) {
								hitIncrementalFloor = true;
								continue;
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
				if (batchCount == 0 || minId == offsetId || minId <= 1 || reachedLimit || hitIncrementalFloor) {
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
			state->minMsgIdExclusive = (incrementalCheck && incrementalCheck->checked())
				? lastExportedId
				: 0;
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

namespace {

void OpenArchiveRecordsViewer(
		not_null<Window::SessionController*> controller,
		const QString &zipPath,
		const QString &password,
		const ZipReader &reader) {
	QByteArray jsonBytes;
	QString err;
	const bool hasJson = reader.extractEntry(u"messages.json"_q, password, jsonBytes, err);

	struct ViewerMsg {
		qint64 id = 0;
		QString date;
		QString sender;
		QString text;
		bool deleted = false;
	};
	auto messages = std::make_shared<std::vector<ViewerMsg>>();
	QString chatTitle = QFileInfo(zipPath).fileName();

	if (hasJson) {
		const auto doc = QJsonDocument::fromJson(jsonBytes);
		if (doc.isObject()) {
			const auto root = doc.object();
			if (!root.value(u"chat_title"_q).toString().isEmpty()) {
				chatTitle = root.value(u"chat_title"_q).toString();
			}
			for (const auto &v : root.value(u"messages"_q).toArray()) {
				const auto mo = v.toObject();
				ViewerMsg vm;
				vm.id = static_cast<qint64>(mo.value(u"id"_q).toDouble(0));
				vm.date = mo.value(u"date"_q).toString();
				vm.sender = mo.value(u"sender"_q).toString();
				vm.text = mo.value(u"text"_q).toString();
				vm.deleted = mo.value(u"deleted_locally"_q).toBool(false);
				messages->push_back(std::move(vm));
			}
		}
	}

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(u"Archive Viewer: "_q, u"Просмотр архива: "_q) + chatTitle));

		const auto content = box->verticalLayout();
		box->addRow(object_ptr<Ui::FlatLabel>(
			content,
			rpl::single(Tr(
				u"%1 messages • %2 files inside ZIP"_q,
				u"%1 сообщений • %2 файлов в ZIP"_q)
				.arg(messages->size())
				.arg(reader.entries().size())),
			st::boxDividerLabel));

		const auto searchField = box->addRow(object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(Tr(u"Search inside archive..."_q, u"Поиск по архиву..."_q)),
			QString()));

		const auto listWrap = content->add(object_ptr<Ui::VerticalLayout>(content));
		const auto rebuild = [=] {
			while (listWrap->count() > 0) {
				delete listWrap->widgetAt(0);
			}
			const auto q = searchField->getLastText().trimmed();
			int shown = 0;
			for (auto it = messages->rbegin(); it != messages->rend() && shown < 120; ++it) {
				const auto &m = *it;
				if (!q.isEmpty()
					&& !m.text.contains(q, Qt::CaseInsensitive)
					&& !m.sender.contains(q, Qt::CaseInsensitive)) {
					continue;
				}
				++shown;
				const auto hdr = QString(u"%1 • %2 (#%3)%4"_q)
					.arg(m.sender, m.date.left(16), QString::number(m.id),
						m.deleted ? u" [DELETED]"_q : QString());
				const auto body = m.text.size() > 320 ? (m.text.left(320) + u"…"_q) : m.text;
				const auto lbl = listWrap->add(
					object_ptr<Ui::FlatLabel>(
						listWrap,
						rpl::single(hdr + u"\n"_q + body),
						st::boxLabel),
					style::margins(
						st::boxRowPadding.left(),
						st::defaultVerticalListSkip,
						st::boxRowPadding.right(),
						st::defaultVerticalListSkip));
				lbl->setSelectable(true);
				Ui::AddDivider(listWrap);
			}
			if (shown == 0) {
				listWrap->add(
					object_ptr<Ui::FlatLabel>(
						listWrap,
						rpl::single(Tr(u"No matching messages in archive."_q, u"Совпадений в архиве не найдено."_q)),
						st::boxDividerLabel),
					st::boxRowPadding);
			}
		};
		searchField->changes() | rpl::on_next(rebuild, searchField->lifetime());
		rebuild();

		box->addLeftButton(
			rpl::single(Tr(u"Open HTML in Browser"_q, u"Открыть HTML в браузере"_q)),
			[=] {
				const auto tmpRoot = QDir(QDir::tempPath()).filePath(
					u"helix_archive_view_"_q + QString::number(QDateTime::currentMSecsSinceEpoch()));
				ZipReader r;
				QString e;
				if (r.open(zipPath) && r.extractAllToDir(tmpRoot, password, e)) {
					const auto htmlPath = QDir(tmpRoot).filePath(u"index.html"_q);
					if (QFileInfo::exists(htmlPath)) {
						QDesktopServices::openUrl(QUrl::fromLocalFile(htmlPath));
					} else {
						QDesktopServices::openUrl(QUrl::fromLocalFile(tmpRoot));
					}
				} else {
					controller->showToast(Tr(u"Extract failed: "_q, u"Ошибка распаковки: "_q) + e);
				}
			});
		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

} // namespace

void ShowArchiveViewerBox(
		not_null<Window::SessionController*> controller,
		const QString &initialZipPath) {
	QString zipPath = initialZipPath;
	if (zipPath.isEmpty()) {
		const auto dl = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
		zipPath = QFileDialog::getOpenFileName(
			nullptr,
			Tr(u"Open HelixArchive ZIP"_q, u"Открыть архив HelixArchive (ZIP)"_q),
			dl.isEmpty() ? Config::DataDir() : dl,
			u"ZIP Archive (*.zip)"_q);
		if (zipPath.isEmpty()) {
			return;
		}
	}

	ZipReader reader;
	if (!reader.open(zipPath)) {
		controller->showToast(Tr(u"Cannot read ZIP archive"_q, u"Не удалось прочитать ZIP-архив"_q));
		return;
	}

	if (!reader.isEncrypted()) {
		OpenArchiveRecordsViewer(controller, zipPath, QString(), reader);
		return;
	}

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWidth);
		box->setTitle(rpl::single(Tr(
			u"Encrypted Archive Password"_q,
			u"Пароль зашифрованного архива"_q)));
		const auto pwdField = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr(u"Enter AES-256 ZIP password"_q, u"Введите пароль AES-256 архива"_q)),
			QString()));
		box->addButton(rpl::single(Tr(u"Unlock"_q, u"Открыть"_q)), [=] {
			const auto pwd = pwdField->getLastText();
			ZipReader r;
			if (!r.open(zipPath)) {
				controller->showToast(Tr(u"Cannot open ZIP"_q, u"Ошибка открытия ZIP"_q));
				return;
			}
			QByteArray test;
			QString err;
			const auto firstEntry = r.entries().front().name;
			if (!r.extractEntry(firstEntry, pwd, test, err)) {
				controller->showToast(Tr(u"Wrong password: "_q, u"Неверный пароль: "_q) + err);
				return;
			}
			box->closeBox();
			OpenArchiveRecordsViewer(controller, zipPath, pwd, r);
		});
		box->addButton(rpl::single(Tr(u"Cancel"_q, u"Отмена"_q)), [=] {
			box->closeBox();
		});
	}));
}

void ShowArchiveSchedulesBox(
		not_null<Window::SessionController*> controller,
		PeerData *preselectPeer) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"Scheduled Auto-Archives"_q,
			u"Авто-архивация по расписанию"_q)));

		const auto content = box->verticalLayout();
		const auto daysOpts = std::vector<int>{ 1, 3, 7, 30 };
		const auto daysIdx = box->lifetime().make_state<int>(2); // 7 days

		if (preselectPeer) {
			Ui::AddSubsectionTitle(content, rpl::single(
				Tr(u"Schedule for: "_q, u"Запланировать для: "_q) + preselectPeer->name()));
			const auto periodLabels = box->lifetime().make_state<rpl::event_stream<QString>>();
			const auto periodStr = [](int d) {
				if (d == 1) return Tr(u"Daily"_q, u"Ежедневно"_q);
				if (d == 3) return Tr(u"Every 3 days"_q, u"Каждые 3 дня"_q);
				if (d == 7) return Tr(u"Weekly"_q, u"Раз в неделю"_q);
				return Tr(u"Monthly"_q, u"Раз в месяц"_q);
			};
			Settings::AddButtonWithLabel(
				content,
				rpl::single(Tr(u"Interval"_q, u"Периодичность"_q)),
				periodLabels->events_starting_with(periodStr(daysOpts[*daysIdx])),
				st::settingsButtonNoIcon
			)->setClickedCallback([=] {
				*daysIdx = (*daysIdx + 1) % static_cast<int>(daysOpts.size());
				periodLabels->fire(periodStr(daysOpts[*daysIdx]));
			});
			const auto incCb = box->addRow(object_ptr<Ui::Checkbox>(
				content,
				Tr(u"Incremental (new messages only)"_q, u"Инкрементально (только новые сообщения)"_q),
				true));
			Settings::AddButtonWithIcon(
				content,
				rpl::single(Tr(u"+ Add / Update schedule"_q, u"+ Добавить / Обновить расписание"_q)),
				st::settingsButtonNoIcon
			)->setClickedCallback([=] {
				ArchiveSchedule sc;
				sc.peerId = preselectPeer->id.value;
				sc.peerTitle = preselectPeer->name();
				sc.intervalDays = daysOpts[*daysIdx];
				sc.incremental = incCb->checked();
				sc.targetDir = QDir(Config::DataDir()).filePath(u"auto_archives"_q);
				QDir().mkpath(sc.targetDir);
				Config::Instance().update([sc](ConfigData &d) {
					for (auto &ex : d.archiveSchedules) {
						if (ex.peerId == sc.peerId) {
							ex = sc;
							return;
						}
					}
					d.archiveSchedules.push_back(sc);
				});
				controller->showToast(Tr(u"Schedule saved"_q, u"Расписание сохранено"_q));
				box->closeBox();
			});
			Ui::AddDivider(content);
		}

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Active Auto-Archive Jobs"_q,
			u"Активные расписания авто-архивации"_q)));
		const auto listWrap = content->add(object_ptr<Ui::VerticalLayout>(content));
		const auto rebuild = std::make_shared<Fn<void()>>();
		*rebuild = [=] {
			while (listWrap->count() > 0) {
				delete listWrap->widgetAt(0);
			}
			const auto jobs = Config::Instance().snapshot().archiveSchedules;
			if (jobs.empty()) {
				listWrap->add(
					object_ptr<Ui::FlatLabel>(
						listWrap,
						rpl::single(Tr(
							u"No scheduled chats yet. Open any chat menu → \"Schedule Auto-Archive\"."_q,
							u"Расписаний пока нет. Откройте меню любого чата → «Авто-архив по расписанию»."_q)),
						st::boxDividerLabel),
					st::boxRowPadding);
			} else {
				for (int i = 0; i < static_cast<int>(jobs.size()); ++i) {
					const auto &j = jobs[i];
					const auto lastTxt = j.lastRunSec > 0
						? QDateTime::fromSecsSinceEpoch(j.lastRunSec).toString(u"dd.MM HH:mm"_q)
						: Tr(u"Never"_q, u"Ещё не запускался"_q);
					const auto title = QString(u"%1 • %2d (%3)"_q)
						.arg(j.peerTitle)
						.arg(j.intervalDays)
						.arg(lastTxt);
					Settings::AddButtonWithLabel(
						listWrap,
						rpl::single(title),
						rpl::single(Tr(u"Remove"_q, u"Удалить"_q)),
						st::settingsButtonNoIcon
					)->setClickedCallback([=] {
						Config::Instance().update([i](ConfigData &d) {
							if (i >= 0 && i < static_cast<int>(d.archiveSchedules.size())) {
								d.archiveSchedules.erase(d.archiveSchedules.begin() + i);
							}
						});
						(*rebuild)();
					});
				}
			}
		};
		(*rebuild)();

		box->addLeftButton(
			rpl::single(Tr(u"Run due now"_q, u"Запустить сейчас"_q)),
			[=] {
				RunDueArchiveSchedules(controller);
				controller->showToast(Tr(u"Checked scheduled archives"_q, u"Проверка расписания выполнена"_q));
			});
		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

void RunDueArchiveSchedules(not_null<Window::SessionController*> controller) {
	const auto nowSec = QDateTime::currentSecsSinceEpoch();
	const auto jobs = Config::Instance().snapshot().archiveSchedules;
	for (const auto &job : jobs) {
		const auto dueSec = job.lastRunSec + qint64(job.intervalDays) * 86400;
		if (job.lastRunSec > 0 && nowSec < dueSec) {
			continue;
		}
		const auto peer = controller->session().data().peerLoaded(PeerId(job.peerId));
		const auto history = peer ? controller->session().data().historyLoaded(peer) : nullptr;
		if (!peer || !history) {
			continue;
		}
		const auto incKey = QString(u"%1_0"_q).arg(job.peerId);
		const auto minId = job.incremental ? Config::ArchiveLastMsgId(incKey) : 0;

		std::vector<ExportRecord> records;
		qint64 newestId = minId;
		for (const auto &block : history->blocks) {
			for (const auto &el : block->messages) {
				const auto item = el->data();
				if (!item->isRegular() || item->id.bare <= minId) {
					continue;
				}
				records.push_back(RecordFromItem(item, false, 0));
				newestId = std::max<qint64>(newestId, item->id.bare);
			}
		}
		if (records.empty()) {
			continue;
		}
		std::sort(records.begin(), records.end(), [](const ExportRecord &a, const ExportRecord &b) {
			return a.id < b.id;
		});
		const auto dirPath = job.targetDir.isEmpty()
			? QDir(Config::DataDir()).filePath(u"auto_archives"_q)
			: job.targetDir;
		QDir().mkpath(dirPath);
		const auto stamp = QDateTime::currentDateTime().toString(u"yyyyMMdd_HHmm"_q);
		const auto zipPath = QDir(dirPath).filePath(
			QString(u"%1_%2.zip"_q).arg(SanitizeName(peer->name()), stamp));
		ZipWriter zip(zipPath, QString());
		if (zip.open()) {
			[[maybe_unused]] const auto h = zip.addEntry(u"index.html"_q, RenderHtml(peer->name(), records));
			[[maybe_unused]] const auto j = zip.addEntry(u"messages.json"_q, RenderJson(peer->name(), peer->id.value, records));
			[[maybe_unused]] const auto m = zip.addEntry(u"messages.md"_q, RenderMarkdown(peer->name(), records));
			if (zip.finish()) {
				if (newestId > minId) {
					Config::Instance().setArchiveLastMsgId(incKey, newestId);
				}
				const auto pid = job.peerId;
				Config::Instance().update([pid, nowSec](ConfigData &d) {
					for (auto &sc : d.archiveSchedules) {
						if (sc.peerId == pid) {
							sc.lastRunSec = nowSec;
						}
					}
				});
			}
		}
	}
}

} // namespace Helix
