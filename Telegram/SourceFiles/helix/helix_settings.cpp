// HelixGram Desktop — unified HelixGram+ Settings Hub implementation.
#include "helix/helix_settings.h"

#include "helix/helix_ai.h"
#include "helix/helix_config.h"
#include "helix/helix_history_store.h"
#include "helix/helix_updater.h"
#include "helix/helix_vault.h"
#include "helix/helix_version.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_settings.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QStandardPaths>
#include <QtWidgets/QFileDialog>

namespace Helix {
namespace {

void AddToggle(
		not_null<Ui::VerticalLayout*> container,
		const QString &title,
		bool initial,
		Fn<void(bool)> onChanged) {
	const auto btn = Settings::AddButtonWithIcon(
		container,
		rpl::single(title),
		st::settingsButtonNoIcon);
	btn->toggleOn(rpl::single(initial));
	btn->toggledChanges(
	) | rpl::on_next(std::move(onChanged), btn->lifetime());
}

QString ChannelName(UpdateChannel ch) {
	switch (ch) {
	case UpdateChannel::Off:
		return Tr(u"Off"_q, u"Выкл"_q);
	case UpdateChannel::Beta:
		return Tr(u"Beta"_q, u"Бета"_q);
	case UpdateChannel::Release:
	default:
		return Tr(u"Release"_q, u"Релиз"_q);
	}
}

} // namespace

void ShowSettingsBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(u"HelixGram+"_q));

		const auto content = box->verticalLayout();
		const auto snap = Config::Instance().snapshot();

		// --- Ghost Mode & Local History ---
		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Ghost Mode & Message History"_q,
			u"Призрачный режим и история сообщений"_q)));
		AddToggle(content, Tr(u"Don't send read receipts"_q, u"Не отправлять статус прочтения"_q),
			snap.ghostReadReceipts, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.ghostReadReceipts = v; });
			});
		AddToggle(content, Tr(u"Don't send typing / recording status"_q, u"Не отправлять статус набора текста"_q),
			snap.ghostTyping, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.ghostTyping = v; });
			});
		AddToggle(content, Tr(u"Don't send Online status"_q, u"Скрыть статус «В сети»"_q),
			snap.ghostOnline, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.ghostOnline = v; });
			});
		AddToggle(content, Tr(u"Anonymous story views"_q, u"Анонимный просмотр историй"_q),
			snap.ghostStoryViews, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.ghostStoryViews = v; });
			});
		AddToggle(content, Tr(u"Keep deleted messages locally"_q, u"Сохранять удалённые сообщения локально"_q),
			snap.saveDeletedMessages, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.saveDeletedMessages = v; });
			});
		AddToggle(content, Tr(u"Save edited message history"_q, u"Сохранять историю редактирования"_q),
			snap.saveEditedHistory, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.saveEditedHistory = v; });
			});
		Settings::AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Open Deleted & Edited Feed"_q, u"Открыть ленту удалённых и изменённых"_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ShowDeletedFeedBox(controller);
		});

		Ui::AddDivider(content);

		// --- Block 1: Content Freedom ---
		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Content Freedom"_q,
			u"Свобода контента («Без границ»)"_q)));
		AddToggle(content, Tr(u"Bypass copy & save restrictions (noforwards)"_q, u"Обход запрета копирования и сохранения"_q),
			snap.allowSaveRestricted, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.allowSaveRestricted = v; });
			});
		AddToggle(content, Tr(u"Smart Re-upload Forward from restricted chats"_q, u"Умная пересылка копией из закрытых чатов"_q),
			snap.smartReuploadForward, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.smartReuploadForward = v; });
			});
		AddToggle(content, Tr(u"Include source header on smart forward"_q, u"Добавлять шапку источника при пересылке"_q),
			snap.smartForwardIncludeSource, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.smartForwardIncludeSource = v; });
			});
		AddToggle(content, Tr(u"Allow screenshots & capture everywhere"_q, u"Разрешить скриншоты и захват везде"_q),
			snap.allowScreenshotsEverywhere, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.allowScreenshotsEverywhere = v; });
			});
		AddToggle(content, Tr(u"Allow saving one-time (TTL) media"_q, u"Сохранять одноразовые TTL-медиа"_q),
			snap.allowSaveTtlMedia, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.allowSaveTtlMedia = v; });
			});
		AddToggle(content, Tr(u"Block all ads & sponsored messages"_q, u"Полная блокировка рекламы"_q),
			snap.blockAllAds, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.blockAllAds = v; });
			});

		Ui::AddDivider(content);

		// --- Block 2: HelixArchive ---
		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"HelixArchive (ZIP Export)"_q,
			u"HelixArchive (ZIP-архивация)"_q)));
		AddToggle(content, Tr(u"Include local deleted/edited messages in ZIP"_q, u"Добавлять удалённые и правки в ZIP"_q),
			snap.archiveIncludeDeleted, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.archiveIncludeDeleted = v; });
			});
		const auto maxMbBtn = Settings::AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Max media size in ZIP"_q, u"Макс. размер файла в ZIP"_q)),
			rpl::single(snap.archiveMaxFileMb <= 0
				? Tr(u"Unlimited"_q, u"Без лимита"_q)
				: (QString::number(snap.archiveMaxFileMb) + u" MB"_q)),
			st::settingsButtonNoIcon);
		maxMbBtn->setClickedCallback([=] {
			const auto cur = Config::ArchiveMaxFileMb();
			const int next = (cur == 20) ? 50 : (cur == 50) ? 200 : (cur == 200) ? 0 : 20;
			Config::Instance().update([next](ConfigData &d) { d.archiveMaxFileMb = next; });
			controller->showToast(next <= 0
				? Tr(u"Archive media limit: Unlimited"_q, u"Лимит медиа в архиве: Без лимита"_q)
				: Tr(u"Archive media limit: %1 MB"_q, u"Лимит медиа в архиве: %1 МБ"_q).arg(next));
		});

		Ui::AddDivider(content);

		// --- Block 3: AI Suite ---
		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"AI Tools"_q,
			u"AI-инструменты"_q)));
		AddToggle(content, Tr(u"AI Chat Summary (chat menu)"_q, u"AI-выжимка чата (в меню чата)"_q),
			snap.aiSummaryEnabled, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.aiSummaryEnabled = v; });
			});
		AddToggle(content, Tr(u"AI Compose Assistant"_q, u"AI-редактор текста"_q),
			snap.aiComposeEnabled, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.aiComposeEnabled = v; });
			});
		Settings::AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Configure AI Provider (URL / Key / Model)"_q, u"Настроить AI-провайдер (URL / ключ / модель)"_q)),
			rpl::single(snap.aiModel),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ShowAiSettingsBox(controller);
		});

		Ui::AddDivider(content);

		// --- Block 4 & 5: Privacy, Vault, Notes & Sync ---
		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Privacy, Vault & Power User QoL"_q,
			u"Приватность, Сейф и заметки"_q)));
		Settings::AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Hidden Chats Vault PIN"_q, u"PIN Скрытого сейфа чатов"_q)),
			rpl::single(snap.hiddenVaultPin.isEmpty()
				? Tr(u"Not set"_q, u"Не задан"_q)
				: QString::number(snap.hiddenPeerIds.size())),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ShowVaultPinBox(controller);
		});
		AddToggle(content, Tr(u"Strip EXIF/GPS metadata when sending images"_q, u"Очищать EXIF/GPS при отправке фото"_q),
			snap.stripExifOnSend, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.stripExifOnSend = v; });
			});
		AddToggle(content, Tr(u"Clean tracking parameters from URLs"_q, u"Очищать трекеры (utm_*, fbclid…) в ссылках"_q),
			snap.cleanUrlTrackers, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.cleanUrlTrackers = v; });
			});
		AddToggle(content, Tr(u"Enable local contact & chat notes"_q, u"Локальные заметки о контактах и чатах"_q),
			snap.enableContactNotes, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.enableContactNotes = v; });
			});
		AddToggle(content, Tr(u"Record contact profile change history"_q, u"История изменений профиля контактов"_q),
			snap.enableProfileHistory, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.enableProfileHistory = v; });
			});

		Settings::AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Export Settings & Notes (JSON)"_q, u"Экспорт настроек и заметок (JSON)"_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			const auto dl = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
			const auto path = QFileDialog::getSaveFileName(
				box,
				Tr(u"Export HelixGram Backup"_q, u"Экспорт бэкапа HelixGram"_q),
				QDir(dl.isEmpty() ? Config::DataDir() : dl).filePath(u"helixgram_backup.json"_q),
				u"JSON (*.json)"_q);
			if (path.isEmpty()) {
				return;
			}
			QFile f(path);
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				f.write(Config::Instance().exportBackupJson());
				f.close();
				controller->showToast(Tr(u"Backup exported"_q, u"Бэкап экспортирован"_q));
			}
		});
		Settings::AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Import Settings & Notes (JSON)"_q, u"Импорт настроек и заметок (JSON)"_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			const auto path = QFileDialog::getOpenFileName(
				box,
				Tr(u"Import HelixGram Backup"_q, u"Импорт бэкапа HelixGram"_q),
				QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
				u"JSON (*.json)"_q);
			if (path.isEmpty()) {
				return;
			}
			QFile f(path);
			if (f.open(QIODevice::ReadOnly) && Config::Instance().importBackupJson(f.readAll())) {
				controller->showToast(Tr(u"Backup imported"_q, u"Бэкап импортирован"_q));
				box->closeBox();
			} else {
				controller->showToast(Tr(u"Invalid backup file"_q, u"Некорректный файл бэкапа"_q));
			}
		});

		Ui::AddDivider(content);

		// --- Updates (GitHub Releases) ---
		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Updates (GitHub Releases)"_q,
			u"Обновления (GitHub Releases)"_q)));
		Settings::AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Check for Updates"_q, u"Проверить обновления"_q)),
			rpl::single(u"v"_q + QString::fromLatin1(kVersionStr)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			controller->showToast(Tr(u"Checking GitHub Releases..."_q, u"Проверка релизов на GitHub..."_q));
			GitHubUpdater::Instance().checkForUpdates(controller, true);
		});
		Settings::AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Update Channel"_q, u"Канал обновлений"_q)),
			rpl::single(ChannelName(static_cast<UpdateChannel>(snap.updateChannel))),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			const auto cur = Config::GetUpdateChannel();
			const auto next = (cur == UpdateChannel::Off)
				? UpdateChannel::Release
				: (cur == UpdateChannel::Release)
				? UpdateChannel::Beta
				: UpdateChannel::Off;
			Config::Instance().update([next](ConfigData &d) {
				d.updateChannel = static_cast<int>(next);
			});
			controller->showToast(Tr(u"Update channel: "_q, u"Канал обновлений: "_q) + ChannelName(next));
		});

		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

} // namespace Helix
