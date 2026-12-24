// HelixGram Desktop — Channel Ad Filter, Duress PIN, Anti-Misclick Guards & Privacy Blur.
#include "helix/helix_privacy.h"

#include "boxes/abstract_box.h"
#include "data/data_channel.h"
#include "data/data_chat_filters.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "helix/helix_config.h"
#include "helix/helix_history_store.h"
#include "helix/helix_version.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_settings.h"

#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <rpl/event_stream.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

namespace Helix::Privacy {
namespace {

QMutex &StateMutex() {
	static QMutex m;
	return m;
}

QSet<QPair<quint64, qint64>> &RevealedAdSet() {
	static QSet<QPair<quint64, qint64>> s;
	return s;
}

bool &DuressActiveFlag() {
	static bool active = false;
	return active;
}

bool &BlurInitializedFlag() {
	static bool init = false;
	return init;
}

bool &BlurActiveFlag() {
	static bool active = false;
	return active;
}

rpl::event_stream<bool> &BlurStream() {
	static rpl::event_stream<bool> s;
	return s;
}

QByteArray ComputeSaltedSha256(
		const QByteArray &salt,
		const QByteArray &passcode) {
	QByteArray out(32, '\0');
	unsigned int outLen = 0;
	EVP_MD_CTX *ctx = EVP_MD_CTX_new();
	if (!ctx) {
		return {};
	}
	if (EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr) == 1) {
		EVP_DigestUpdate(ctx, salt.constData(), salt.size());
		EVP_DigestUpdate(ctx, passcode.constData(), passcode.size());
		EVP_DigestFinal_ex(
			ctx,
			reinterpret_cast<unsigned char*>(out.data()),
			&outLen);
	}
	EVP_MD_CTX_free(ctx);
	if (outLen != 32) {
		return {};
	}
	return out;
}

} // namespace

// =========================================================================
// Channel Ad & Keyword/Regex Filter
// =========================================================================

bool MatchesChannelAdFilter(not_null<const HistoryItem*> item) {
	if (!Config::ChannelAdFilterEnabled()) {
		return false;
	}
	if (!item->isRegular() || item->out()) {
		return false;
	}
	const auto channel = item->history()->peer->asChannel();
	if (!channel || !channel->isBroadcast()) {
		return false;
	}
	const auto text = item->originalText().text;
	if (text.isEmpty()) {
		return false;
	}
	const auto rules = Config::AdFilterRules();
	for (const auto &rule : rules) {
		if (!rule.enabled || rule.pattern.isEmpty()) {
			continue;
		}
		if (rule.isRegex) {
			const QRegularExpression re(
				rule.pattern,
				QRegularExpression::CaseInsensitiveOption
					| QRegularExpression::UseUnicodePropertiesOption);
			if (re.isValid() && re.match(text).hasMatch()) {
				return true;
			}
		} else {
			if (text.contains(rule.pattern, Qt::CaseInsensitive)) {
				return true;
			}
		}
	}
	return false;
}

bool ShouldHideAdMessage(not_null<const HistoryItem*> item) {
	if (Config::ChannelAdFilterMode() != 0) {
		return false;
	}
	return MatchesChannelAdFilter(item);
}

bool ShouldCollapseAdMessage(not_null<const HistoryItem*> item) {
	if (Config::ChannelAdFilterMode() != 1) {
		return false;
	}
	const auto fid = item->fullId();
	{
		QMutexLocker lock(&StateMutex());
		if (RevealedAdSet().contains({ fid.peer.value, fid.msg.bare })) {
			return false;
		}
	}
	return MatchesChannelAdFilter(item);
}

void RevealAdMessage(FullMsgId id) {
	QMutexLocker lock(&StateMutex());
	RevealedAdSet().insert({ id.peer.value, id.msg.bare });
}

void ClearRevealedAds() {
	QMutexLocker lock(&StateMutex());
	RevealedAdSet().clear();
}

void ShowAdFilterRulesBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"Channel Ad Filter Rules"_q,
			u"Правила фильтра рекламы в каналах"_q)));

		const auto content = box->verticalLayout();
		const auto snap = Config::Instance().snapshot();

		const auto modeLabels = box->lifetime().make_state<rpl::event_stream<QString>>();
		const auto modeText = [](int m) {
			return (m == 0)
				? Tr(u"Hide completely"_q, u"Скрывать полностью"_q)
				: Tr(u"Collapse into stub"_q, u"Сворачивать в заглушку"_q);
		};
		Settings::AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Filter mode"_q, u"Режим фильтра"_q)),
			modeLabels->events_starting_with(modeText(snap.channelAdFilterMode)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			const auto next = (Config::ChannelAdFilterMode() == 0) ? 1 : 0;
			Config::Instance().update([next](ConfigData &d) {
				d.channelAdFilterMode = next;
			});
			modeLabels->fire(modeText(next));
		});

		Ui::AddDivider(content);
		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Add New Rule"_q,
			u"Добавить правило"_q)));

		const auto patternField = box->addRow(object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(Tr(
				u"Keyword or Regex (e.g. erid:, промокод)"_q,
				u"Слово или Regex (напр. erid:, промокод)"_q)),
			QString()));
		const auto regexCb = box->addRow(object_ptr<Ui::Checkbox>(
			content,
			Tr(u"Regular expression (Regex)"_q, u"Регулярное выражение (Regex)"_q),
			false));

		const auto listWrap = content->add(object_ptr<Ui::VerticalLayout>(content));
		const auto rebuildList = std::make_shared<Fn<void()>>();
		*rebuildList = [=] {
			while (listWrap->count() > 0) {
				delete listWrap->widgetAt(0);
			}
			Ui::AddDivider(listWrap);
			Ui::AddSubsectionTitle(listWrap, rpl::single(Tr(
				u"Active Rules (click to remove)"_q,
				u"Активные правила (нажмите для удаления)"_q)));
			const auto rules = Config::AdFilterRules();
			if (rules.empty()) {
				listWrap->add(
					object_ptr<Ui::FlatLabel>(
						listWrap,
						rpl::single(Tr(u"No rules configured."_q, u"Нет правил."_q)),
						st::boxDividerLabel),
					st::boxRowPadding);
			} else {
				for (int i = 0; i < static_cast<int>(rules.size()); ++i) {
					const auto &r = rules[i];
					const auto tag = r.isRegex ? u" [Regex]"_q : QString();
					const auto btn = Settings::AddButtonWithLabel(
						listWrap,
						rpl::single(r.pattern + tag),
						rpl::single(Tr(u"Delete"_q, u"Удалить"_q)),
						st::settingsButtonNoIcon);
					btn->setClickedCallback([=] {
						Config::Instance().update([i](ConfigData &d) {
							if (i >= 0 && i < static_cast<int>(d.adFilterRules.size())) {
								d.adFilterRules.erase(d.adFilterRules.begin() + i);
							}
						});
						(*rebuildList)();
					});
				}
			}
		};

		Settings::AddButtonWithIcon(
			content,
			rpl::single(Tr(u"+ Add rule"_q, u"+ Добавить правило"_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			const auto pat = patternField->getLastText().trimmed();
			if (pat.isEmpty()) {
				return;
			}
			const auto isRe = regexCb->checked();
			if (isRe) {
				QRegularExpression test(pat);
				if (!test.isValid()) {
					controller->showToast(Tr(
						u"Invalid regular expression"_q,
						u"Некорректное регулярное выражение"_q));
					return;
				}
			}
			Config::Instance().update([pat, isRe](ConfigData &d) {
				d.adFilterRules.push_back({ pat, isRe, true });
			});
			patternField->setText(QString());
			(*rebuildList)();
		});

		(*rebuildList)();

		box->addLeftButton(
			rpl::single(Tr(u"Reset defaults"_q, u"Сбросить"_q)),
			[=] {
				Config::Instance().update([](ConfigData &d) {
					d.adFilterRules = Config::DefaultAdFilterRules();
				});
				(*rebuildList)();
			});
		box->addButton(
			rpl::single(Tr(u"Done"_q, u"Готово"_q)),
			[=] { box->closeBox(); });
	}));
}

// =========================================================================
// Duress Passcode
// =========================================================================

bool HasDuressPin() {
	const auto snap = Config::Instance().snapshot();
	return !snap.duressPinHash.isEmpty() && !snap.duressPinSalt.isEmpty();
}

bool VerifyDuressPin(const QByteArray &passcode) {
	if (passcode.isEmpty()) {
		return false;
	}
	const auto snap = Config::Instance().snapshot();
	if (snap.duressPinHash.isEmpty() || snap.duressPinSalt.isEmpty()) {
		return false;
	}
	const auto salt = QByteArray::fromBase64(snap.duressPinSalt.toLatin1());
	const auto expected = QByteArray::fromBase64(snap.duressPinHash.toLatin1());
	if (salt.isEmpty() || expected.size() != 32) {
		return false;
	}
	const auto actual = ComputeSaltedSha256(salt, passcode);
	if (actual.size() != 32) {
		return false;
	}
	return CRYPTO_memcmp(actual.constData(), expected.constData(), 32) == 0;
}

bool IsDuressActive() {
	QMutexLocker lock(&StateMutex());
	return DuressActiveFlag();
}

void ActivateDuressMode() {
	{
		QMutexLocker lock(&StateMutex());
		DuressActiveFlag() = true;
	}
	if (Config::Instance().snapshot().duressClearHistory) {
		HistoryStore::Instance().clearAll();
	}
}

void ResetDuressMode() {
	QMutexLocker lock(&StateMutex());
	DuressActiveFlag() = false;
}

bool IsFolderHiddenByDuress(int filterId) {
	if (!IsDuressActive() || filterId <= 0) {
		return false;
	}
	return Config::Instance().snapshot().duressHiddenFolderIds.contains(filterId);
}

void SetDuressPin(const QString &pin) {
	const auto utf8 = pin.toUtf8();
	if (utf8.isEmpty()) {
		ClearDuressPin();
		return;
	}
	QByteArray salt(16, '\0');
	RAND_bytes(reinterpret_cast<unsigned char*>(salt.data()), salt.size());
	const auto hash = ComputeSaltedSha256(salt, utf8);
	Config::Instance().update([&](ConfigData &d) {
		d.duressPinSalt = QString::fromLatin1(salt.toBase64());
		d.duressPinHash = QString::fromLatin1(hash.toBase64());
	});
}

void ClearDuressPin() {
	Config::Instance().update([](ConfigData &d) {
		d.duressPinHash.clear();
		d.duressPinSalt.clear();
	});
	ResetDuressMode();
}

void ShowDuressSettingsBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"Duress Passcode (Decoy Mode)"_q,
			u"Код принуждения (ложный вход)"_q)));

		const auto content = box->verticalLayout();
		const auto snap = Config::Instance().snapshot();

		box->addRow(object_ptr<Ui::FlatLabel>(
			content,
			rpl::single(Tr(
				u"Enter this passcode on the lock screen to unlock normally while silently hiding the Hidden Vault, Deleted/Edited feed, contact notes, bookmarks, and selected folders."_q,
				u"Введите этот пароль на экране локальной блокировки, чтобы войти внешне обычно, но скрыть Сейф чатов, ленту удалённых, заметки, закладки и выбранные папки."_q)),
			st::boxLabel));
		Ui::AddSkip(content);

		const auto pinField = box->addRow(object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(HasDuressPin()
				? Tr(u"New duress passcode (leave blank to keep)"_q, u"Новый код (оставьте пустым чтобы не менять)"_q)
				: Tr(u"Enter duress passcode (4+ chars)"_q, u"Введите код принуждения (от 4 символов)"_q)),
			QString()));

		const auto clearHistCb = box->addRow(object_ptr<Ui::Checkbox>(
			content,
			Tr(
				u"Wipe local deleted/edited history on duress unlock"_q,
				u"Очищать локальную историю удалённых при входе по коду"_q),
			snap.duressClearHistory));

		Ui::AddSkip(content);
		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Folders to hide in Duress Mode"_q,
			u"Папки, скрываемые в режиме принуждения"_q)));

		const auto selectedFolders = box->lifetime().make_state<QSet<int>>(
			snap.duressHiddenFolderIds);
		const auto &filters = controller->session().data().chatsFilters().list();
		bool anyFolder = false;
		for (const auto &f : filters) {
			if (f.id() == 0) {
				continue;
			}
			anyFolder = true;
			const auto fid = f.id();
			const auto title = f.title().text.text.isEmpty()
				? Tr(u"Folder #%1"_q, u"Папка #%1"_q).arg(fid)
				: f.title().text.text;
			const auto cb = box->addRow(object_ptr<Ui::Checkbox>(
				content,
				title,
				selectedFolders->contains(fid)));
			cb->checkedChanges() | rpl::on_next([=](bool checked) {
				if (checked) {
					selectedFolders->insert(fid);
				} else {
					selectedFolders->remove(fid);
				}
			}, cb->lifetime());
		}
		if (!anyFolder) {
			box->addRow(object_ptr<Ui::FlatLabel>(
				content,
				rpl::single(Tr(u"No custom chat folders yet."_q, u"Пользовательских папок пока нет."_q)),
				st::boxDividerLabel));
		}

		if (HasDuressPin()) {
			box->addLeftButton(
				rpl::single(Tr(u"Remove PIN"_q, u"Удалить код"_q)),
				[=] {
					ClearDuressPin();
					controller->showToast(Tr(
						u"Duress passcode removed"_q,
						u"Код принуждения удалён"_q));
					box->closeBox();
				});
		}

		box->addButton(
			rpl::single(Tr(u"Save"_q, u"Сохранить"_q)),
			[=] {
				const auto newPin = pinField->getLastText().trimmed();
				if (!newPin.isEmpty()) {
					if (newPin.size() < 4) {
						controller->showToast(Tr(
							u"Passcode must be at least 4 characters"_q,
							u"Код должен быть не короче 4 символов"_q));
						return;
					}
					SetDuressPin(newPin);
				}
				const auto clearH = clearHistCb->checked();
				const auto folders = *selectedFolders;
				Config::Instance().update([clearH, folders](ConfigData &d) {
					d.duressClearHistory = clearH;
					d.duressHiddenFolderIds = folders;
				});
				controller->showToast(Tr(
					u"Duress mode settings saved"_q,
					u"Настройки кода принуждения сохранены"_q));
				box->closeBox();
			});
		box->addButton(
			rpl::single(Tr(u"Cancel"_q, u"Отмена"_q)),
			[=] { box->closeBox(); });
	}));
}

// =========================================================================
// Anti-Misclick Guards
// =========================================================================

void ConfirmOutgoingCall(
		not_null<UserData*> user,
		bool video,
		Fn<void()> proceed) {
	if (!Config::GuardConfirmCalls()) {
		proceed();
		return;
	}
	const auto prompt = video
		? Tr(u"Start a video call with %1?"_q, u"Начать видеозвонок с %1?"_q).arg(user->name())
		: Tr(u"Start a voice call with %1?"_q, u"Позвонить %1?"_q).arg(user->name());
	Ui::show(Ui::MakeConfirmBox({
		.text = rpl::single(prompt),
		.confirmed = [proceed = std::move(proceed)](Fn<void()> close) {
			close();
			proceed();
		},
		.confirmText = rpl::single(Tr(u"Call"_q, u"Позвонить"_q)),
	}));
}

void ConfirmLeavePrivateChat(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer,
		Fn<void()> proceed) {
	if (!Config::GuardConfirmLeaveGroup() || peer->isUser()) {
		proceed();
		return;
	}
	if (!peer->username().isEmpty()) {
		proceed();
		return;
	}
	controller->show(Ui::MakeConfirmBox({
		.text = rpl::single(Tr(
			u"\"%1\" is a private group/channel without a public @username. You will only be able to rejoin with a new invite link. Continue?"_q,
			u"«%1» — приватный чат/канал без публичного @username. Вернуться можно будет только по новой ссылке-приглашению. Продолжить?"_q)
			.arg(peer->name())),
		.confirmed = [proceed = std::move(proceed)](Fn<void()> close) {
			close();
			proceed();
		},
		.confirmText = rpl::single(Tr(u"Leave anyway"_q, u"Всё равно выйти"_q)),
		.confirmStyle = &st::attentionBoxButton,
	}));
}

// =========================================================================
// Quick Privacy Blur ("Metro Mode")
// =========================================================================

bool IsBlurActive() {
	QMutexLocker lock(&StateMutex());
	if (!BlurInitializedFlag()) {
		BlurInitializedFlag() = true;
		BlurActiveFlag() = Config::MetroBlurDefault();
	}
	return BlurActiveFlag();
}

void SetBlurActive(bool active) {
	bool changed = false;
	{
		QMutexLocker lock(&StateMutex());
		if (!BlurInitializedFlag()) {
			BlurInitializedFlag() = true;
			BlurActiveFlag() = Config::MetroBlurDefault();
		}
		if (BlurActiveFlag() != active) {
			BlurActiveFlag() = active;
			changed = true;
		}
	}
	if (changed) {
		BlurStream().fire_copy(active);
	}
}

void ToggleBlur() {
	SetBlurActive(!IsBlurActive());
}

rpl::producer<bool> BlurChanges() {
	return BlurStream().events_starting_with(IsBlurActive());
}

} // namespace Helix::Privacy
