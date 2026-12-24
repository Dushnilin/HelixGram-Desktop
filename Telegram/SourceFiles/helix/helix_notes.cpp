// HelixGram Desktop — local contact/chat notes & profile change history implementation.
#include "helix/helix_notes.h"

#include "data/data_peer.h"
#include "helix/helix_config.h"
#include "helix/helix_privacy.h"
#include "helix/helix_version.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMutexLocker>
#include <QtCore/QSaveFile>

namespace Helix {
namespace {

QString FieldLabel(const QString &field) {
	if (field == u"name"_q) {
		return Tr(u"Name"_q, u"Имя"_q);
	}
	if (field == u"username"_q) {
		return Tr(u"Username"_q, u"Юзернейм"_q);
	}
	if (field == u"bio"_q) {
		return Tr(u"Bio"_q, u"О себе"_q);
	}
	if (field == u"photo"_q) {
		return Tr(u"Photo"_q, u"Фото"_q);
	}
	return field;
}

} // namespace

ProfileHistoryStore &ProfileHistoryStore::Instance() {
	static ProfileHistoryStore instance;
	return instance;
}

QString ProfileHistoryStore::StorePath() {
	return QDir(Config::DataDir()).filePath(u"profile_history.jsonl"_q);
}

void ProfileHistoryStore::ensureLoadedLocked() {
	if (_loaded) {
		return;
	}
	_loaded = true;
	QFile f(StorePath());
	if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
		return;
	}
	while (!f.atEnd()) {
		const auto line = f.readLine().trimmed();
		if (line.isEmpty()) {
			continue;
		}
		const auto doc = QJsonDocument::fromJson(line);
		if (!doc.isObject()) {
			continue;
		}
		const auto o = doc.object();
		ProfileChangeRecord r;
		r.peerId = o.value(u"p"_q).toString().toULongLong();
		r.field = o.value(u"f"_q).toString();
		r.oldValue = o.value(u"o"_q).toString();
		r.newValue = o.value(u"n"_q).toString();
		r.timestamp = static_cast<qint64>(o.value(u"t"_q).toDouble(0));
		if (r.peerId != 0 && !r.field.isEmpty()) {
			_records.push_back(std::move(r));
		}
	}
}

void ProfileHistoryStore::appendDiskLocked(const ProfileChangeRecord &rec) const {
	QJsonObject o;
	o.insert(u"p"_q, QString::number(rec.peerId));
	o.insert(u"f"_q, rec.field);
	o.insert(u"o"_q, rec.oldValue);
	o.insert(u"n"_q, rec.newValue);
	o.insert(u"t"_q, static_cast<double>(rec.timestamp));
	QFile f(StorePath());
	if (f.open(QIODevice::WriteOnly | QIODevice::Append)) {
		f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
		f.write("\n");
	}
}

void ProfileHistoryStore::rewriteDiskLocked() const {
	QSaveFile f(StorePath());
	if (!f.open(QIODevice::WriteOnly)) {
		return;
	}
	for (const auto &rec : _records) {
		QJsonObject o;
		o.insert(u"p"_q, QString::number(rec.peerId));
		o.insert(u"f"_q, rec.field);
		o.insert(u"o"_q, rec.oldValue);
		o.insert(u"n"_q, rec.newValue);
		o.insert(u"t"_q, static_cast<double>(rec.timestamp));
		f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
		f.write("\n");
	}
	f.commit();
}

void ProfileHistoryStore::recordChange(
		quint64 peerId,
		const QString &field,
		const QString &oldValue,
		const QString &newValue) {
	if (!Config::EnableProfileHistory() || peerId == 0) {
		return;
	}
	const auto oldTrim = oldValue.trimmed();
	const auto newTrim = newValue.trimmed();
	if (oldTrim.isEmpty() || oldTrim == newTrim) {
		return;
	}
	QMutexLocker lock(&_mutex);
	ensureLoadedLocked();
	// Avoid duplicating consecutive identical transition.
	for (auto it = _records.rbegin(); it != _records.rend(); ++it) {
		if (it->peerId == peerId && it->field == field) {
			if (it->oldValue == oldTrim && it->newValue == newTrim) {
				return;
			}
			break;
		}
	}
	ProfileChangeRecord rec;
	rec.peerId = peerId;
	rec.field = field;
	rec.oldValue = oldTrim;
	rec.newValue = newTrim;
	rec.timestamp = QDateTime::currentSecsSinceEpoch();
	_records.push_back(rec);
	appendDiskLocked(rec);
}

std::vector<ProfileChangeRecord> ProfileHistoryStore::forPeer(quint64 peerId) const {
	QMutexLocker lock(&_mutex);
	const_cast<ProfileHistoryStore*>(this)->ensureLoadedLocked();
	std::vector<ProfileChangeRecord> out;
	for (auto it = _records.rbegin(); it != _records.rend(); ++it) {
		if (it->peerId == peerId) {
			out.push_back(*it);
		}
	}
	return out;
}

void ProfileHistoryStore::clearForPeer(quint64 peerId) {
	QMutexLocker lock(&_mutex);
	ensureLoadedLocked();
	std::erase_if(_records, [&](const ProfileChangeRecord &r) {
		return r.peerId == peerId;
	});
	rewriteDiskLocked();
}

void ShowContactNoteBox(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	if (Privacy::IsDuressActive()) {
		return;
	}
	const auto peerId = peer->id.value;
	const auto current = Config::ContactNote(peerId);
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(Tr(
			u"Local Note — "_q,
			u"Личная заметка — "_q) + peer->name()));

		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(Tr(
				u"Stored locally in HelixGram (included in JSON backup sync)."_q,
				u"Хранится локально в HelixGram (входит в JSON-синхронизацию)."_q)),
			st::boxLabel));

		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			Ui::InputField::Mode::MultiLine,
			rpl::single(Tr(
				u"Write your private note about this contact or chat..."_q,
				u"Напишите личную заметку об этом контакте или чате..."_q))));
		field->setText(current);
		field->setMaxLength(2000);
		box->setFocusCallback([=] {
			field->setFocusFast();
		});

		box->addButton(rpl::single(Tr(u"Save"_q, u"Сохранить"_q)), [=] {
			const auto text = field->getLastText().trimmed();
			Config::Instance().setContactNote(peerId, text);
			controller->showToast(text.isEmpty()
				? Tr(u"Note cleared"_q, u"Заметка очищена"_q)
				: Tr(u"Note saved"_q, u"Заметка сохранена"_q));
			box->closeBox();
		});
		box->addButton(rpl::single(Tr(u"Cancel"_q, u"Отмена"_q)), [=] {
			box->closeBox();
		});
	}));
}

void ShowProfileHistoryBox(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	const auto peerId = peer->id.value;
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"Profile History — "_q,
			u"История профиля — "_q) + peer->name()));

		const auto list = ProfileHistoryStore::Instance().forPeer(peerId);
		if (list.empty()) {
			box->addRow(object_ptr<Ui::FlatLabel>(
				box,
				rpl::single(Tr(
					u"No profile changes recorded yet for this contact."_q,
					u"Изменений профиля для этого контакта пока не зафиксировано."_q)),
				st::boxLabel));
		} else {
			for (const auto &r : list) {
				const auto dt = QDateTime::fromSecsSinceEpoch(r.timestamp)
					.toString(u"dd.MM.yyyy HH:mm"_q);
				const auto line = QString(u"%1 • %2\n%3 → %4"_q)
					.arg(dt, FieldLabel(r.field), r.oldValue, r.newValue);
				const auto label = box->addRow(object_ptr<Ui::FlatLabel>(
					box,
					rpl::single(line),
					st::boxLabel));
				label->setSelectable(true);
				Ui::AddDivider(box->verticalLayout());
			}
			box->addLeftButton(rpl::single(Tr(u"Clear"_q, u"Очистить"_q)), [=] {
				ProfileHistoryStore::Instance().clearForPeer(peerId);
				controller->showToast(Tr(u"Profile history cleared"_q, u"История профиля очищена"_q));
				box->closeBox();
			});
		}
		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

} // namespace Helix
