// HelixGram Desktop — Hidden Chats Vault implementation.
#include "helix/helix_vault.h"

#include "data/data_peer.h"
#include "data/data_session.h"
#include "helix/helix_config.h"
#include "helix/helix_privacy.h"
#include "helix/helix_version.h"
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

namespace Helix {

bool TryHandleSearchVaultPin(
		not_null<Window::SessionController*> controller,
		const QString &query) {
	if (Privacy::IsDuressActive()) {
		return false;
	}
	const auto pin = Config::HiddenVaultPin();
	if (pin.isEmpty()) {
		return false;
	}
	if (query.trimmed() != pin) {
		return false;
	}
	ShowVaultBox(controller);
	return true;
}

void ShowVaultBox(not_null<Window::SessionController*> controller) {
	if (Privacy::IsDuressActive()) {
		return;
	}
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"Hidden Chats Vault"_q,
			u"Скрытый сейф чатов"_q)));

		const auto list = box->addRow(
			object_ptr<Ui::VerticalLayout>(box),
			style::margins());

		const auto rebuild = std::make_shared<Fn<void()>>();
		*rebuild = [=] {
			while (list->count() > 0) {
				delete list->widgetAt(0);
			}
			const auto ids = Config::HiddenPeerIds();
			if (ids.isEmpty()) {
				list->add(
					object_ptr<Ui::FlatLabel>(
						list,
						rpl::single(Tr(
							u"No hidden chats yet. Right-click or open any chat menu → \"Hide in Vault\"."_q,
							u"Скрытых чатов пока нет. Откройте меню любого чата → «Скрыть в Сейф»."_q)),
						st::boxLabel),
					st::boxRowPadding);
				return;
			}
			for (const auto rawId : ids) {
				const auto peer = controller->session().data().peerLoaded(PeerId(rawId));
				const auto name = peer
					? peer->name()
					: (u"Chat #"_q + QString::number(rawId));
				const auto openBtn = Settings::AddButtonWithLabel(
					list,
					rpl::single(name),
					rpl::single(Tr(u"Open"_q, u"Открыть"_q)),
					st::settingsButtonNoIcon);
				openBtn->setClickedCallback([=] {
					if (peer) {
						controller->showPeerHistory(peer);
						box->closeBox();
					} else {
						controller->showToast(Tr(u"Chat is not loaded yet."_q, u"Чат ещё не загружен."_q));
					}
				});

				const auto unhideBtn = Settings::AddButtonWithIcon(
					list,
					rpl::single(Tr(u"Remove from Vault: "_q, u"Убрать из Сейфа: "_q) + name),
					st::settingsButtonNoIcon);
				unhideBtn->setClickedCallback([=] {
					Config::Instance().setPeerHidden(rawId, false);
					controller->showToast(Tr(u"Chat restored to list"_q, u"Чат возвращён в список"_q));
					(*rebuild)();
				});
				Ui::AddDivider(list);
			}
		};

		(*rebuild)();

		box->addLeftButton(rpl::single(Tr(u"Change PIN"_q, u"Изменить PIN"_q)), [=] {
			ShowVaultPinBox(controller);
		});
		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

void ShowVaultPinBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(Tr(
			u"Hidden Vault PIN"_q,
			u"PIN Скрытого сейфа"_q)));

		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(Tr(
				u"Enter a secret code. Typing this exact code in the main chat search bar unlocks the Hidden Chats Vault. Leave empty to disable hiding."_q,
				u"Задайте секретный код. Ввод этого кода в главном поиске откроет Скрытый сейф. Оставьте пустым, чтобы отключить скрытие."_q)),
			st::boxLabel));

		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr(u"Secret PIN (e.g. *1337#)"_q, u"Секретный PIN (например *1337#)"_q)),
			Config::HiddenVaultPin()));
		box->setFocusCallback([=] {
			field->setFocusFast();
		});

		box->addButton(rpl::single(Tr(u"Save"_q, u"Сохранить"_q)), [=] {
			const auto pin = field->getLastText().trimmed();
			Config::Instance().update([&](ConfigData &d) {
				d.hiddenVaultPin = pin;
			});
			controller->showToast(pin.isEmpty()
				? Tr(u"Vault PIN cleared"_q, u"PIN сейфа сброшен"_q)
				: Tr(u"Vault PIN saved"_q, u"PIN сейфа сохранён"_q));
			box->closeBox();
		});
		box->addButton(rpl::single(Tr(u"Cancel"_q, u"Отмена"_q)), [=] {
			box->closeBox();
		});
	}));
}

} // namespace Helix
