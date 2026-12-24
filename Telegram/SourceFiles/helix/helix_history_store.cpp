// HelixGram Desktop — local deleted & edited message history store implementation.
#include "helix/helix_history_store.h"

#include "data/data_peer.h"
#include "data/data_session.h"
#include "helix/helix_config.h"
#include "helix/helix_privacy.h"
#include "helix/helix_qol.h"
#include "helix/helix_version.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_settings.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMutexLocker>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

namespace Helix {
namespace {

constexpr auto kMaxInMemoryEvents = 20000;

QString FormatEventTime(qint64 unixSec) {
	if (unixSec <= 0) {
		return QString();
	}
	return QDateTime::fromSecsSinceEpoch(unixSec).toString(u"dd.MM.yyyy HH:mm"_q);
}

} // namespace

HistoryStore &HistoryStore::Instance() {
	static HistoryStore instance;
	return instance;
}

QString HistoryStore::StorePath() {
	return QDir(Config::DataDir()).filePath(u"message_history.jsonl"_q);
}

void HistoryStore::ensureLoadedLocked() {
	if (_loaded) {
		return;
	}
	_loaded = true;
	QFile file(StorePath());
	if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
		return;
	}
	while (!file.atEnd()) {
		const auto line = file.readLine().trimmed();
		if (line.isEmpty()) {
			continue;
		}
		const auto doc = QJsonDocument::fromJson(line);
		if (!doc.isObject()) {
			continue;
		}
		const auto o = doc.object();
		HistoryEvent ev;
		ev.kind = (o.value(u"k"_q).toInt(0) == 1)
			? HistoryEvent::Kind::Edited
			: HistoryEvent::Kind::Deleted;
		ev.peerId = o.value(u"p"_q).toString().toULongLong();
		ev.msgId = o.value(u"m"_q).toString().toLongLong();
		ev.peerTitle = o.value(u"pt"_q).toString();
		ev.senderName = o.value(u"sn"_q).toString();
		ev.messageDate = static_cast<qint64>(o.value(u"md"_q).toDouble(0));
		ev.eventDate = static_cast<qint64>(o.value(u"ed"_q).toDouble(0));
		ev.text = o.value(u"t"_q).toString();
		if (ev.peerId == 0) {
			continue;
		}
		if (ev.kind == HistoryEvent::Kind::Deleted) {
			_deletedSet.insert({ ev.peerId, ev.msgId });
		}
		_events.push_back(std::move(ev));
	}
	if (static_cast<int>(_events.size()) > kMaxInMemoryEvents) {
		_events.erase(
			_events.begin(),
			_events.end() - kMaxInMemoryEvents);
	}
}

void HistoryStore::appendToDiskLocked(const HistoryEvent &ev) const {
	QJsonObject o;
	o.insert(u"k"_q, static_cast<int>(ev.kind));
	o.insert(u"p"_q, QString::number(ev.peerId));
	o.insert(u"m"_q, QString::number(ev.msgId));
	o.insert(u"pt"_q, ev.peerTitle);
	o.insert(u"sn"_q, ev.senderName);
	o.insert(u"md"_q, static_cast<double>(ev.messageDate));
	o.insert(u"ed"_q, static_cast<double>(ev.eventDate));
	o.insert(u"t"_q, ev.text);

	QFile file(StorePath());
	if (file.open(QIODevice::WriteOnly | QIODevice::Append)) {
		file.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
		file.write("\n");
	}
}

void HistoryStore::recordDeleted(not_null<HistoryItem*> item) {
	if (!Config::SaveDeletedMessages() || !item->isRegular()) {
		return;
	}
	const auto peer = item->history()->peer;
	const auto peerId = peer->id.value;
	const auto msgId = item->id.bare;

	QMutexLocker lock(&_mutex);
	ensureLoadedLocked();
	if (_deletedSet.contains({ peerId, msgId })) {
		return;
	}
	HistoryEvent ev;
	ev.kind = HistoryEvent::Kind::Deleted;
	ev.peerId = peerId;
	ev.msgId = msgId;
	ev.peerTitle = peer->name();
	ev.senderName = item->from()->name();
	ev.messageDate = static_cast<qint64>(item->date());
	ev.eventDate = QDateTime::currentSecsSinceEpoch();
	ev.text = item->originalText().text;
	if (ev.text.isEmpty() && item->media() != nullptr) {
		ev.text = u"[Media]"_q;
	}
	_deletedSet.insert({ peerId, msgId });
	_events.push_back(ev);
	appendToDiskLocked(ev);
}

void HistoryStore::recordEdited(
		not_null<HistoryItem*> item,
		const QString &previousText,
		TimeId editDate) {
	if (!Config::SaveEditedHistory() || !item->isRegular()) {
		return;
	}
	const auto trimmed = previousText.trimmed();
	if (trimmed.isEmpty()) {
		return;
	}
	const auto peer = item->history()->peer;
	HistoryEvent ev;
	ev.kind = HistoryEvent::Kind::Edited;
	ev.peerId = peer->id.value;
	ev.msgId = item->id.bare;
	ev.peerTitle = peer->name();
	ev.senderName = item->from()->name();
	ev.messageDate = static_cast<qint64>(item->date());
	ev.eventDate = (editDate > 0)
		? static_cast<qint64>(editDate)
		: QDateTime::currentSecsSinceEpoch();
	ev.text = previousText;

	QMutexLocker lock(&_mutex);
	ensureLoadedLocked();
	_events.push_back(ev);
	appendToDiskLocked(ev);
}

bool HistoryStore::isMarkedDeleted(FullMsgId id) const {
	QMutexLocker lock(&_mutex);
	const_cast<HistoryStore*>(this)->ensureLoadedLocked();
	return _deletedSet.contains({ id.peer.value, id.msg.bare });
}

std::vector<HistoryEvent> HistoryStore::query(
		int filterKind,
		const QString &searchQuery,
		quint64 filterPeerId,
		int limit) const {
	QMutexLocker lock(&_mutex);
	const_cast<HistoryStore*>(this)->ensureLoadedLocked();
	std::vector<HistoryEvent> out;
	const auto needle = searchQuery.trimmed();
	for (auto it = _events.rbegin(); it != _events.rend(); ++it) {
		if (filterKind >= 0 && static_cast<int>(it->kind) != filterKind) {
			continue;
		}
		if (filterPeerId != 0 && it->peerId != filterPeerId) {
			continue;
		}
		if (!needle.isEmpty()
			&& !it->text.contains(needle, Qt::CaseInsensitive)
			&& !it->peerTitle.contains(needle, Qt::CaseInsensitive)
			&& !it->senderName.contains(needle, Qt::CaseInsensitive)) {
			continue;
		}
		out.push_back(*it);
		if (limit > 0 && static_cast<int>(out.size()) >= limit) {
			break;
		}
	}
	return out;
}

std::vector<HistoryEvent> HistoryStore::forPeer(quint64 peerId) const {
	return query(-1, QString(), peerId, 0);
}

void HistoryStore::clearAll() {
	QMutexLocker lock(&_mutex);
	_events.clear();
	_deletedSet.clear();
	_loaded = true;
	QFile::remove(StorePath());
}

void ShowDeletedFeedBox(not_null<Window::SessionController*> controller) {
	if (Privacy::IsDuressActive()) {
		controller->showToast(Tr(
			u"No deleted or edited messages recorded yet."_q,
			u"Удалённых или изменённых сообщений пока не зафиксировано."_q));
		return;
	}
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"Deleted & Edited Feed"_q,
			u"Лента удалённых и изменённых"_q)));

		const auto searchField = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr(
				u"Search by chat, sender or text..."_q,
				u"Поиск по чату, автору или тексту..."_q))));

		const auto filterState = box->lifetime().make_state<int>(-1);
		const auto filterBtn = Settings::AddButtonWithLabel(
			box->verticalLayout(),
			rpl::single(Tr(u"Filter"_q, u"Фильтр"_q)),
			rpl::single(Tr(u"All"_q, u"Все"_q)),
			st::settingsButtonNoIcon);

		Ui::AddDivider(box->verticalLayout());
		const auto listContainer = box->addRow(
			object_ptr<Ui::VerticalLayout>(box),
			style::margins());

		const auto rebuild = [=] {
			while (listContainer->count() > 0) {
				delete listContainer->widgetAt(0);
			}
			const auto items = HistoryStore::Instance().query(
				*filterState,
				searchField->getLastText(),
				0,
				150);
			if (items.empty()) {
				listContainer->add(
					object_ptr<Ui::FlatLabel>(
						listContainer,
						rpl::single(Tr(
							u"No deleted or edited messages recorded yet."_q,
							u"Удалённых или изменённых сообщений пока не зафиксировано."_q)),
						st::boxLabel),
					st::boxRowPadding);
				return;
			}
			for (const auto &ev : items) {
				const auto badge = (ev.kind == HistoryEvent::Kind::Deleted)
					? Tr(u"[DELETED]"_q, u"[УДАЛЕНО]"_q)
					: Tr(u"[EDITED]"_q, u"[ИЗМЕНЕНО]"_q);
				const auto header = QString(u"%1 %2 — %3 (%4)"_q)
					.arg(badge, ev.peerTitle, ev.senderName, FormatEventTime(ev.eventDate));
				TextWithEntities richBody;
				richBody.append(header + u"\n"_q);
				if (ev.kind == HistoryEvent::Kind::Edited && Config::EnableEditDiff()) {
					if (const auto live = controller->session().data().message(
							FullMsgId(PeerId(ev.peerId), MsgId(ev.msgId)))) {
						richBody.append(BuildWordDiff(ev.text, live->originalText().text));
					} else {
						richBody.append(ev.text.size() > 280 ? (ev.text.left(280) + u"…"_q) : ev.text);
					}
				} else {
					richBody.append(ev.text.size() > 280 ? (ev.text.left(280) + u"…"_q) : ev.text);
				}
				const auto row = listContainer->add(
					object_ptr<Ui::FlatLabel>(
						listContainer,
						rpl::single(richBody),
						st::boxLabel),
					style::margins(
						st::boxRowPadding.left(),
						st::defaultVerticalListSkip,
						st::boxRowPadding.right(),
						st::defaultVerticalListSkip));
				row->setSelectable(true);

				const auto actions = Settings::AddButtonWithLabel(
					listContainer,
					rpl::single(Tr(u"Open chat / Copy text"_q, u"Открыть чат / Копировать"_q)),
					rpl::single(u"#"_q + QString::number(ev.msgId)),
					st::settingsButtonNoIcon);
				actions->setClickedCallback([=, peerIdVal = ev.peerId, msgIdVal = ev.msgId, fullText = ev.text] {
					if (const auto peer = controller->session().data().peerLoaded(PeerId(peerIdVal))) {
						controller->showPeerHistory(
							peer,
							Window::SectionShow::Way::Forward,
							MsgId(msgIdVal));
						box->closeBox();
					} else {
						QGuiApplication::clipboard()->setText(fullText);
						controller->showToast(Tr(u"Copied to clipboard"_q, u"Скопировано в буфер"_q));
					}
				});
				Ui::AddDivider(listContainer);
			}
		};

		filterBtn->setClickedCallback([=] {
			*filterState = (*filterState == -1) ? 0 : (*filterState == 0 ? 1 : -1);
			const auto label = (*filterState == -1)
				? Tr(u"All"_q, u"Все"_q)
				: (*filterState == 0)
				? Tr(u"Deleted only"_q, u"Только удалённые"_q)
				: Tr(u"Edited only"_q, u"Только изменённые"_q);
			controller->showToast(label);
			rebuild();
		});

		searchField->changes(
		) | rpl::on_next(rebuild, searchField->lifetime());

		rebuild();

		box->addLeftButton(rpl::single(Tr(u"Clear"_q, u"Очистить"_q)), [=] {
			HistoryStore::Instance().clearAll();
			rebuild();
			controller->showToast(Tr(u"History cleared"_q, u"История очищена"_q));
		});
		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

} // namespace Helix
