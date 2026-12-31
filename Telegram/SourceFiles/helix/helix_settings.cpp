// HelixGram Desktop — native Settings sections for HelixGram+ Hub & 6 subsections.
#include "helix/helix_settings.h"

#include "helix/helix_ai.h"
#include "helix/helix_archive.h"
#include "helix/helix_backup.h"
#include "helix/helix_config.h"
#include "helix/helix_ghost.h"
#include "helix/helix_history_store.h"
#include "helix/helix_mcp.h"
#include "helix/helix_privacy.h"
#include "helix/helix_qol.h"
#include "helix/helix_updater.h"
#include "helix/helix_vault.h"
#include "helix/helix_version.h"
#include "helix/helix_voice_media.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "settings/settings_common_session.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QStandardPaths>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtWidgets/QFileDialog>

namespace Settings {
namespace {

using namespace Helix;

auto ConfigUpdates() {
	return rpl::single(rpl::empty) | rpl::then(Config::Instance().changes());
}

void AddToggle(
		not_null<Ui::VerticalLayout*> container,
		const QString &title,
		bool initial,
		Fn<void(bool)> onChanged) {
	const auto btn = AddButtonWithIcon(
		container,
		rpl::single(title),
		st::settingsButtonNoIcon);
	btn->toggleOn(rpl::single(initial));
	btn->toggledChanges(
	) | rpl::on_next(std::move(onChanged), btn->lifetime());
}

void AddReactiveToggle(
		not_null<Ui::VerticalLayout*> container,
		const QString &title,
		Fn<bool()> getter,
		Fn<void(bool)> onChanged) {
	const auto btn = AddButtonWithIcon(
		container,
		rpl::single(title),
		st::settingsButtonNoIcon);
	btn->toggleOn(
		ConfigUpdates()
		| rpl::map(getter)
		| rpl::distinct_until_changed());
	btn->toggledChanges(
	) | rpl::filter([getter](bool v) {
		return v != getter();
	}) | rpl::on_next(std::move(onChanged), btn->lifetime());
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

void ShowTranslateLangBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWidth);
		box->setTitle(rpl::single(Tr(
			u"AI Translate Target Language"_q,
			u"Целевой язык AI-перевода"_q)));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(Tr(
				u"ISO code (e.g. ru, en, de, es, uk) or leave empty to follow app language."_q,
				u"Код языка (напр. ru, en, de, es) или оставьте пустым для языка интерфейса."_q)),
			st::boxLabel));
		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr(u"Language code (auto if empty)"_q, u"Код языка (пусто = авто)"_q)),
			Config::AiLiveTranslateTargetLang()));
		box->addButton(rpl::single(Tr(u"Save"_q, u"Сохранить"_q)), [=] {
			const auto lang = field->getLastText().trimmed().toLower();
			Config::Instance().update([lang](ConfigData &d) {
				d.aiLiveTranslateTargetLang = lang;
			});
			controller->showToast(Tr(u"Target language saved"_q, u"Язык перевода сохранён"_q));
			box->closeBox();
		});
		box->addButton(rpl::single(Tr(u"Cancel"_q, u"Отмена"_q)), [=] {
			box->closeBox();
		});
	}));
}

// =========================================================================
// 1. HelixMain — Categorized Hub
// =========================================================================

class HelixMain final : public Section<HelixMain> {
public:
	HelixMain(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Section(parent, controller) {
		setupContent(controller);
	}

	[[nodiscard]] rpl::producer<QString> title() override {
		return rpl::single(u"HelixGram+"_q);
	}

private:
	void setupContent(not_null<Window::SessionController*> controller) {
		const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Quick Controls"_q,
			u"Быстрое управление"_q)));

		// Master Ghost Mode toggle right at the top.
		const auto ghostBtn = AddButtonWithIcon(
			content,
			rpl::single(Tr(
				u"Ghost Mode (Full Stealth)"_q,
				u"Режим призрака (Полный)"_q)),
			st::settingsButton,
			{ &st::menuIconStealth });
		ghostBtn->toggleOn(
			ConfigUpdates()
			| rpl::map([] { return Ghost::IsMasterActive(); })
			| rpl::distinct_until_changed());
		ghostBtn->toggledChanges(
		) | rpl::filter([](bool v) {
			return v != Ghost::IsMasterActive();
		}) | rpl::on_next([=](bool v) {
			Ghost::SetMasterEnabled(&controller->session(), v);
		}, ghostBtn->lifetime());

		// Metro Privacy Blur toggle.
		const auto blurBtn = AddButtonWithIcon(
			content,
			rpl::single(Tr(
				u"Privacy Blur (Ctrl+Shift+B)"_q,
				u"Режим метро / Размытие (Ctrl+Shift+B)"_q)),
			st::settingsButton,
			{ &st::menuIconLock });
		blurBtn->toggleOn(Privacy::BlurChanges());
		blurBtn->toggledChanges(
		) | rpl::filter([](bool v) {
			return v != Privacy::IsBlurActive();
		}) | rpl::on_next([](bool v) {
			Privacy::SetBlurActive(v);
		}, blurBtn->lifetime());

		Ui::AddSkip(content);
		Ui::AddDividerText(content, rpl::single(Tr(
			u"All HelixGram+ features are organized into 7 clean sections below."_q,
			u"Все функции HelixGram+ аккуратно разделены на 7 категорий ниже."_q)));
		Ui::AddSkip(content);

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Categories"_q,
			u"Разделы"_q)));

		// 1. Ghost & Privacy
		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Ghost Mode & Privacy"_q, u"Режим призрака и приватность"_q)),
			ConfigUpdates() | rpl::map([] { return Ghost::StatusBadgeText(); }),
			st::settingsButton,
			{ &st::menuIconStealth }
		)->setClickedCallback([=] {
			showOther(HelixGhostPrivacyId());
		});

		// 2. Filters & Guards
		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Filters & Anti-Misclick Guards"_q, u"Фильтры рекламы и защита"_q)),
			ConfigUpdates() | rpl::map([] {
				return Config::ChannelAdFilterEnabled()
					? Tr(u"Active (%1)"_q, u"Активно (%1)"_q).arg(Config::AdFilterRules().size())
					: Tr(u"Off"_q, u"Выкл"_q);
			}),
			st::settingsButton,
			{ &st::menuIconTagFilter }
		)->setClickedCallback([=] {
			showOther(HelixFiltersGuardsId());
		});

		// 3. Voice, Media & Freedom
		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Voice, Media & Content Freedom"_q, u"Голос, медиа и свобода контента"_q)),
			ConfigUpdates() | rpl::map([] {
				return (Config::WhisperTranscribeEnabled() && !Config::WhisperApiKey().isEmpty())
					? u"Whisper + 3.0x"_q
					: u"3.0x"_q;
			}),
			st::settingsButton,
			{ &st::menuIconVideoChat }
		)->setClickedCallback([=] {
			showOther(HelixVoiceMediaId());
		});

		// 4. AI Tools
		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"AI Suite (Summary, Digest, Translate)"_q, u"AI-инструменты (Выжимка, Дайджест, Перевод)"_q)),
			ConfigUpdates() | rpl::map([] { return Config::AiModel(); }),
			st::settingsButton,
			{ &st::menuIconTranslate }
		)->setClickedCallback([=] {
			showOther(HelixAiId());
		});

		// 5. Local MCP Server (AI Agents)
		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"MCP Server (AI Agents)"_q, u"MCP-сервер (AI-агенты)"_q)),
			rpl::merge(ConfigUpdates(), McpServer::Instance().stateChanges())
				| rpl::map([] { return McpServer::Instance().statusBadgeText(); }),
			st::settingsButton,
			{ &st::menuIconBot }
		)->setClickedCallback([=] {
			showOther(HelixMcpId());
		});

		// 6. Archives, Bookmarks & QoL
		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Archives, Bookmarks & QoL"_q, u"Архивы, закладки и инструменты"_q)),
			ConfigUpdates() | rpl::map([] {
				const auto s = Config::Instance().snapshot();
				return QString(u"%1 / %2"_q).arg(s.bookmarks.size()).arg(s.quickReplies.size());
			}),
			st::settingsButton,
			{ &st::menuIconExport }
		)->setClickedCallback([=] {
			showOther(HelixToolsId());
		});

		// 6. Backup & Updates
		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Encrypted Backup & Updates"_q, u"Бэкап (.helixbackup) и обновления"_q)),
			rpl::single(u"v"_q + QString::fromLatin1(kVersionStr)),
			st::settingsButton,
			{ &st::menuIconRestore }
		)->setClickedCallback([=] {
			showOther(HelixBackupUpdatesId());
		});

		Ui::AddSkip(content);
		Ui::AddDivider(content);
		Ui::AddSkip(content);

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Quick Tools"_q,
			u"Быстрые инструменты"_q)));

		if (!Privacy::IsDuressActive()) {
			AddButtonWithIcon(
				content,
				rpl::single(Tr(u"Deleted & Edited Messages Feed"_q, u"Лента удалённых и изменённых"_q)),
				st::settingsButton,
				{ &st::menuIconDelete }
			)->setClickedCallback([=] {
				ShowDeletedFeedBox(controller);
			});

			AddButtonWithIcon(
				content,
				rpl::single(Tr(u"Message Bookmarks"_q, u"Закладки сообщений"_q)),
				st::settingsButton,
				{ &st::menuIconSavedMessages }
			)->setClickedCallback([=] {
				ShowBookmarksBox(controller);
			});
		}

		AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Open ZIP / AES-256 Archive Viewer"_q, u"Открыть просмотрщик ZIP-архивов"_q)),
			st::settingsButton,
			{ &st::menuIconArchiveOpen }
		)->setClickedCallback([=] {
			ShowArchiveViewerBox(controller);
		});

		Ui::AddSkip(content);
		Ui::ResizeFitChild(this, content);
	}
};

// =========================================================================
// 2. Ghost Mode 2.0 & Privacy
// =========================================================================

class HelixGhostPrivacy final : public Section<HelixGhostPrivacy> {
public:
	HelixGhostPrivacy(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Section(parent, controller) {
		setupContent(controller);
	}

	[[nodiscard]] rpl::producer<QString> title() override {
		return rpl::single(Tr(
			u"Ghost Mode & Privacy"_q,
			u"Режим призрака и приватность"_q));
	}

private:
	void setupContent(not_null<Window::SessionController*> controller) {
		const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
		const auto snap = Config::Instance().snapshot();

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Ghost Mode 2.0 (Zero-Leak)"_q,
			u"Режим призрака 2.0 (без утечек)"_q)));

		AddReactiveToggle(
			content,
			Tr(u"Master Ghost Mode (all stealth rules)"_q, u"Главный тумблер «Режим призрака»"_q),
			[] { return Ghost::IsMasterActive(); },
			[=](bool v) { Ghost::SetMasterEnabled(&controller->session(), v); });

		AddReactiveToggle(
			content,
			Tr(u"Don't send read receipts (chats & topics)"_q, u"Не отправлять статус прочтения (чаты и ветки)"_q),
			[] { return Config::GhostReadReceipts(); },
			[](bool v) {
				Config::Instance().update([v](ConfigData &d) {
					d.ghostReadReceipts = v;
					if (!v) d.ghostMasterEnabled = false;
				});
			});

		AddReactiveToggle(
			content,
			Tr(u"Don't mark voice/round/mentions as played"_q, u"Скрыть прослушивание голосовых и кружков"_q),
			[] { return Config::GhostReadContents(); },
			[](bool v) { Config::Instance().update([v](ConfigData &d) { d.ghostReadContents = v; }); });

		AddReactiveToggle(
			content,
			Tr(u"Don't send typing / recording status"_q, u"Не отправлять статус набора и записи"_q),
			[] { return Config::GhostTyping(); },
			[](bool v) {
				Config::Instance().update([v](ConfigData &d) {
					d.ghostTyping = v;
					if (!v) d.ghostMasterEnabled = false;
				});
			});

		AddReactiveToggle(
			content,
			Tr(u"Hide Online status (always offline)"_q, u"Скрывать статус «В сети» (всегда оффлайн)"_q),
			[] { return Config::GhostOnline(); },
			[=](bool v) {
				Config::Instance().update([v](ConfigData &d) {
					d.ghostOnline = v;
					if (!v) d.ghostMasterEnabled = false;
				});
				if (v) {
					Ghost::SendImmediateOffline(&controller->session());
				}
			});

		AddReactiveToggle(
			content,
			Tr(u"Anonymous story views"_q, u"Анонимный просмотр историй"_q),
			[] { return Config::GhostStoryViews(); },
			[](bool v) {
				Config::Instance().update([v](ConfigData &d) {
					d.ghostStoryViews = v;
					if (!v) d.ghostMasterEnabled = false;
				});
			});

		AddReactiveToggle(
			content,
			Tr(u"Suppress channel post view counters"_q, u"Не отправлять просмотры постов в каналах"_q),
			[] { return Config::GhostHideChannelViews(); },
			[](bool v) { Config::Instance().update([v](ConfigData &d) { d.ghostHideChannelViews = v; }); });

		AddReactiveToggle(
			content,
			Tr(u"Go offline immediately after sending a message"_q, u"Мгновенно уходить в оффлайн после отправки"_q),
			[] { return Config::GhostOfflineAfterSend(); },
			[](bool v) { Config::Instance().update([v](ConfigData &d) { d.ghostOfflineAfterSend = v; }); });

		AddReactiveToggle(
			content,
			Tr(u"Mark chat as read automatically when replying"_q, u"Отмечать чат прочитанным при ответе"_q),
			[] { return Config::GhostMarkReadAfterSend(); },
			[](bool v) { Config::Instance().update([v](ConfigData &d) { d.ghostMarkReadAfterSend = v; }); });

		Ui::AddSkip(content);
		Ui::AddDividerText(content, rpl::single(Tr(
			u"Tip: Right-click any chat or open its menu to set Per-Chat Ghost overrides or manually \"Mark Read on Server (Ghost)\"."_q,
			u"Подсказка: в меню любого чата доступны точечные правила «Режим призрака для чата» и ручное «Отметить прочитанным (Ghost)»."_q)));
		Ui::AddSkip(content);

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Local Message History & Edit Diff"_q,
			u"Локальная история и дифф правок"_q)));

		AddToggle(content, Tr(u"Keep deleted messages locally"_q, u"Сохранять удалённые сообщения локально"_q),
			snap.saveDeletedMessages, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.saveDeletedMessages = v; });
			});
		AddToggle(content, Tr(u"Save edited message history"_q, u"Сохранять историю редактирования"_q),
			snap.saveEditedHistory, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.saveEditedHistory = v; });
			});
		AddToggle(content, Tr(u"Word-by-word Diff highlighting"_q, u"Пословная подсветка изменений (Diff)"_q),
			snap.enableEditDiff, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.enableEditDiff = v; });
			});

		if (!Privacy::IsDuressActive()) {
			AddButtonWithIcon(
				content,
				rpl::single(Tr(u"Open Deleted & Edited Feed"_q, u"Открыть ленту удалённых и изменённых"_q)),
				st::settingsButtonNoIcon
			)->setClickedCallback([=] {
				ShowDeletedFeedBox(controller);
			});
		}

		Ui::AddSkip(content);
		Ui::AddDivider(content);
		Ui::AddSkip(content);

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Vault, Duress PIN & Screen Privacy"_q,
			u"Сейф, Код принуждения и защита экрана"_q)));

		if (!Privacy::IsDuressActive()) {
			AddButtonWithLabel(
				content,
				rpl::single(Tr(u"Hidden Chats Vault PIN"_q, u"PIN Скрытого сейфа чатов"_q)),
				ConfigUpdates() | rpl::map([] {
					const auto s = Config::Instance().snapshot();
					return s.hiddenVaultPin.isEmpty()
						? Tr(u"Not set"_q, u"Не задан"_q)
						: Tr(u"%1 chats"_q, u"%1 чатов"_q).arg(s.hiddenPeerIds.size());
				}),
				st::settingsButtonNoIcon
			)->setClickedCallback([=] {
				ShowVaultPinBox(controller);
			});

			AddButtonWithLabel(
				content,
				rpl::single(Tr(u"Duress Passcode (Decoy Mode)"_q, u"Код принуждения (ложный вход)"_q)),
				ConfigUpdates() | rpl::map([] {
					return Privacy::HasDuressPin()
						? Tr(u"Configured"_q, u"Задан"_q)
						: Tr(u"Not set"_q, u"Не задан"_q);
				}),
				st::settingsButtonNoIcon
			)->setClickedCallback([=] {
				Privacy::ShowDuressSettingsBox(controller);
			});
		}

		AddToggle(content, Tr(u"Enable Privacy Blur by default on launch"_q, u"Включать Режим метро (блюр) при запуске"_q),
			snap.metroBlurDefault, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.metroBlurDefault = v; });
			});
		AddToggle(content, Tr(u"Strip EXIF/GPS metadata when sending photos"_q, u"Очищать EXIF/GPS при отправке фото"_q),
			snap.stripExifOnSend, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.stripExifOnSend = v; });
			});
		AddToggle(content, Tr(u"Clean tracking parameters (utm_*, fbclid…) in URLs"_q, u"Очищать трекеры (utm_*, fbclid…) в ссылках"_q),
			snap.cleanUrlTrackers, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.cleanUrlTrackers = v; });
			});

		Ui::AddSkip(content);
		Ui::ResizeFitChild(this, content);
	}
};

// =========================================================================
// 3. Filters & Anti-Misclick Guards
// =========================================================================

class HelixFiltersGuards final : public Section<HelixFiltersGuards> {
public:
	HelixFiltersGuards(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Section(parent, controller) {
		setupContent(controller);
	}

	[[nodiscard]] rpl::producer<QString> title() override {
		return rpl::single(Tr(
			u"Filters & Guards"_q,
			u"Фильтры и защита"_q));
	}

private:
	void setupContent(not_null<Window::SessionController*> controller) {
		const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
		const auto snap = Config::Instance().snapshot();

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Ad Blocking & Channel Keyword Filter"_q,
			u"Блокировка рекламы и фильтр каналов"_q)));

		AddToggle(content, Tr(u"Block all Telegram Sponsored Ads"_q, u"Полная блокировка рекламы Telegram"_q),
			snap.blockAllAds, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.blockAllAds = v; });
			});
		AddToggle(content, Tr(u"Filter ad posts in channels (keywords / Regex)"_q, u"Фильтр рекламных постов в каналах (слова / Regex)"_q),
			snap.channelAdFilterEnabled, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.channelAdFilterEnabled = v; });
			});

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Manage Filter Rules & Mode"_q, u"Правила фильтра и режим (Скрыть / Свернуть)"_q)),
			ConfigUpdates() | rpl::map([] {
				const auto mode = (Config::ChannelAdFilterMode() == 0)
					? Tr(u"Hide"_q, u"Скрыть"_q)
					: Tr(u"Collapse"_q, u"Свернуть"_q);
				return QString(u"%1 • %2"_q).arg(mode).arg(Config::AdFilterRules().size());
			}),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			Privacy::ShowAdFilterRulesBox(controller);
		});

		Ui::AddSkip(content);
		Ui::AddDividerText(content, rpl::single(Tr(
			u"Default rules catch erid:, #реклама, Реклама., ИНН, промокод. In Collapse mode, right-click any hidden post to reveal it."_q,
			u"Базовые правила ловят erid:, #реклама, Реклама., ИНН и промокод. В режиме «Свернуть» скрытый пост можно раскрыть через ПКМ."_q)));
		Ui::AddSkip(content);

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Anti-Misclick Guards"_q,
			u"Защита от случайных действий"_q)));

		AddToggle(content, Tr(u"Confirm before starting outgoing voice/video calls"_q, u"Подтверждать исходящие аудио/видеозвонки"_q),
			snap.guardConfirmCalls, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.guardConfirmCalls = v; });
			});
		AddToggle(content, Tr(u"Always confirm \"Mark All Read\" on folders/chats"_q, u"Всегда подтверждать «Отметить всё прочитанным»"_q),
			snap.guardConfirmMarkAllRead, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.guardConfirmMarkAllRead = v; });
			});
		AddToggle(content, Tr(u"Confirm before leaving private groups without @username"_q, u"Предупреждать при выходе из приватных групп без @username"_q),
			snap.guardConfirmLeaveGroup, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.guardConfirmLeaveGroup = v; });
			});

		Ui::AddSkip(content);
		Ui::ResizeFitChild(this, content);
	}
};

// =========================================================================
// 4. Voice, Media & Content Freedom
// =========================================================================

class HelixVoiceMedia final : public Section<HelixVoiceMedia> {
public:
	HelixVoiceMedia(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Section(parent, controller) {
		setupContent(controller);
	}

	[[nodiscard]] rpl::producer<QString> title() override {
		return rpl::single(Tr(
			u"Voice, Media & Freedom"_q,
			u"Голос, медиа и свобода"_q));
	}

private:
	void setupContent(not_null<Window::SessionController*> controller) {
		const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
		const auto snap = Config::Instance().snapshot();

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Voice Messages & Playback"_q,
			u"Голосовые сообщения и плеер"_q)));

		AddReactiveToggle(
			content,
			Tr(u"Whisper voice/round transcription (no Premium)"_q, u"Расшифровка голосовых/кружков Whisper (без Premium)"_q),
			[] { return Config::WhisperTranscribeEnabled(); },
			[](bool v) { Config::Instance().update([v](ConfigData &d) { d.whisperTranscribeEnabled = v; }); });

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Configure Whisper API (Groq / OpenAI / Custom)"_q, u"Настроить Whisper API (Groq / OpenAI / Свой)"_q)),
			ConfigUpdates() | rpl::map([] {
				return Config::WhisperApiKey().isEmpty()
					? Tr(u"No API key"_q, u"Нет ключа"_q)
					: Config::WhisperModel();
			}),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ShowWhisperSettingsBox(controller);
		});

		AddToggle(content, Tr(u"Skip Silence during voice/audio playback"_q, u"Пропускать тишину в голосовых и аудио (Skip Silence)"_q),
			snap.skipSilenceEnabled, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.skipSilenceEnabled = v; });
			});

		Ui::AddSkip(content);
		Ui::AddDividerText(content, rpl::single(Tr(
			u"Playback speeds up to 3.0x are unlocked in the audio/voice player. Use any chat menu or message right-click to convert audio to voice notes and videos to 1:1 round notes."_q,
			u"В плеере разблокированы скорости до 3.0x. В меню любого чата и ПКМ по файлу доступна конвертация аудио в голосовое и видео в кружок 1:1."_q)));
		Ui::AddSkip(content);

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Content Freedom"_q,
			u"Свобода контента («Без границ»)"_q)));

		AddToggle(content, Tr(u"Bypass copy, save & story download restrictions"_q, u"Обход запрета копирования, сохранения и скачивания историй"_q),
			snap.allowSaveRestricted, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.allowSaveRestricted = v; });
			});
		AddToggle(content, Tr(u"Smart Re-upload Forward from restricted chats"_q, u"Умная пересылка копией из закрытых чатов"_q),
			snap.smartReuploadForward, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.smartReuploadForward = v; });
			});
		AddToggle(content, Tr(u"Include source header on smart forward"_q, u"Добавлять шапку источника при умной пересылке"_q),
			snap.smartForwardIncludeSource, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.smartForwardIncludeSource = v; });
			});
		AddToggle(content, Tr(u"Allow screenshots & screen capture everywhere"_q, u"Разрешить скриншоты и захват экрана везде"_q),
			snap.allowScreenshotsEverywhere, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.allowScreenshotsEverywhere = v; });
			});
		AddToggle(content, Tr(u"Allow saving one-time (TTL) media"_q, u"Разрешить сохранение одноразовых TTL-медиа"_q),
			snap.allowSaveTtlMedia, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.allowSaveTtlMedia = v; });
			});
		AddToggle(content, Tr(u"Auto-save one-time (TTL) media on open"_q, u"Автосохранение TTL-медиа при открытии (в helix_data/ttl_saved)"_q),
			snap.autoSaveTtlMedia, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.autoSaveTtlMedia = v; });
			});

		Ui::AddSkip(content);
		Ui::ResizeFitChild(this, content);
	}
};

// =========================================================================
// 5. AI Suite
// =========================================================================

class HelixAi final : public Section<HelixAi> {
public:
	HelixAi(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Section(parent, controller) {
		setupContent(controller);
	}

	[[nodiscard]] rpl::producer<QString> title() override {
		return rpl::single(Tr(
			u"AI Tools"_q,
			u"AI-инструменты"_q));
	}

private:
	void setupContent(not_null<Window::SessionController*> controller) {
		const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
		const auto snap = Config::Instance().snapshot();

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"AI Provider"_q,
			u"AI-провайдер (OpenAI / Gemini / Ollama)"_q)));

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Configure API URL, Key & Model"_q, u"Настроить URL, API-ключ и модель"_q)),
			ConfigUpdates() | rpl::map([] {
				return Config::AiApiKey().isEmpty()
					? Tr(u"No API key"_q, u"Нет ключа"_q)
					: Config::AiModel();
			}),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ShowAiSettingsBox(controller);
		});

		Ui::AddSkip(content);
		Ui::AddDivider(content);
		Ui::AddSkip(content);

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"AI Features"_q,
			u"Функции AI"_q)));

		AddToggle(content, Tr(u"AI Chat & Selection Summary (with [#id] jumps)"_q, u"AI-выжимка чата и выделенного (со ссылками [#id])"_q),
			snap.aiSummaryEnabled, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.aiSummaryEnabled = v; });
			});
		AddToggle(content, Tr(u"AI Folder Digest (right-click any folder)"_q, u"AI-дайджест папок (ПКМ по любой папке)"_q),
			snap.aiFolderDigestEnabled, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.aiFolderDigestEnabled = v; });
			});
		AddToggle(content, Tr(u"AI Compose Assistant in chat input"_q, u"AI-редактор текста в поле ввода"_q),
			snap.aiComposeEnabled, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.aiComposeEnabled = v; });
			});
		AddToggle(content, Tr(u"AI Live Chat Translate (without Premium)"_q, u"AI Live-перевод чатов (без Telegram Premium)"_q),
			snap.aiLiveTranslateEnabled, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.aiLiveTranslateEnabled = v; });
			});

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Live Translate target language"_q, u"Целевой язык Live-перевода"_q)),
			ConfigUpdates() | rpl::map([] {
				const auto l = Config::AiLiveTranslateTargetLang();
				return l.isEmpty() ? Tr(u"Auto (UI)"_q, u"Авто (интерфейс)"_q) : l.toUpper();
			}),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ShowTranslateLangBox(controller);
		});

		AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Clear local translation cache"_q, u"Очистить локальный кэш переводов"_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ClearTranslateCache();
			controller->showToast(Tr(u"Translation cache cleared"_q, u"Кэш переводов очищен"_q));
		});

		Ui::AddSkip(content);
		Ui::ResizeFitChild(this, content);
	}
};

// =========================================================================
// 6. Archives, Bookmarks & Power Tools
// =========================================================================

class HelixTools final : public Section<HelixTools> {
public:
	HelixTools(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Section(parent, controller) {
		setupContent(controller);
	}

	[[nodiscard]] rpl::producer<QString> title() override {
		return rpl::single(Tr(
			u"Archives & Tools"_q,
			u"Архивы и инструменты"_q));
	}

private:
	void setupContent(not_null<Window::SessionController*> controller) {
		const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
		const auto snap = Config::Instance().snapshot();

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"HelixArchive v2 (ZIP & AES-256)"_q,
			u"HelixArchive v2 (ZIP и AES-256)"_q)));

		AddToggle(content, Tr(u"Include local deleted & edited history in ZIP"_q, u"Добавлять локальные удалённые и правки в ZIP"_q),
			snap.archiveIncludeDeleted, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.archiveIncludeDeleted = v; });
			});

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Max media file size in ZIP"_q, u"Макс. размер файла в ZIP"_q)),
			ConfigUpdates() | rpl::map([] {
				const auto mb = Config::ArchiveMaxFileMb();
				return mb <= 0
					? Tr(u"Unlimited"_q, u"Без лимита"_q)
					: (QString::number(mb) + u" MB"_q);
			}),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			const auto cur = Config::ArchiveMaxFileMb();
			const int next = (cur == 20) ? 50 : (cur == 50) ? 200 : (cur == 200) ? 0 : 20;
			Config::Instance().update([next](ConfigData &d) { d.archiveMaxFileMb = next; });
		});

		AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Open ZIP / AES-256 Archive Viewer"_q, u"Открыть просмотрщик ZIP-архивов"_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ShowArchiveViewerBox(controller);
		});

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Scheduled Auto-Archives"_q, u"Авто-архивация по расписанию"_q)),
			ConfigUpdates() | rpl::map([] {
				return QString::number(Config::Instance().snapshot().archiveSchedules.size());
			}),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ShowArchiveSchedulesBox(controller, nullptr);
		});

		Ui::AddSkip(content);
		Ui::AddDivider(content);
		Ui::AddSkip(content);

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Snippets, Bookmarks & Notes"_q,
			u"Шаблоны, закладки и заметки"_q)));

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Quick Reply Snippets (/cmd)"_q, u"Шаблоны быстрых ответов (/cmd)"_q)),
			ConfigUpdates() | rpl::map([] {
				return QString::number(Config::Instance().snapshot().quickReplies.size());
			}),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ShowQuickRepliesBox(controller);
		});

		if (!Privacy::IsDuressActive()) {
			AddButtonWithLabel(
				content,
				rpl::single(Tr(u"Message Bookmarks (#tags)"_q, u"Закладки сообщений (#теги)"_q)),
				ConfigUpdates() | rpl::map([] {
					return QString::number(Config::Instance().snapshot().bookmarks.size());
				}),
				st::settingsButtonNoIcon
			)->setClickedCallback([=] {
				ShowBookmarksBox(controller);
			});
		}

		AddToggle(content, Tr(u"Enable local contact & chat notes"_q, u"Локальные заметки о контактах и чатах"_q),
			snap.enableContactNotes, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.enableContactNotes = v; });
			});
		AddToggle(content, Tr(u"Record contact profile change history"_q, u"Записывать историю изменений профилей"_q),
			snap.enableProfileHistory, [](bool v) {
				Config::Instance().update([v](ConfigData &d) { d.enableProfileHistory = v; });
			});

		Ui::AddSkip(content);
		Ui::ResizeFitChild(this, content);
	}
};

// =========================================================================
// 7. Encrypted Backup & GitHub Updates
// =========================================================================

class HelixBackupUpdates final : public Section<HelixBackupUpdates> {
public:
	HelixBackupUpdates(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Section(parent, controller) {
		setupContent(controller);
	}

	[[nodiscard]] rpl::producer<QString> title() override {
		return rpl::single(Tr(
			u"Backup & Updates"_q,
			u"Бэкап и обновления"_q));
	}

private:
	void setupContent(not_null<Window::SessionController*> controller) {
		const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Cross-Platform Encrypted Backup"_q,
			u"Зашифрованный кроссплатформенный бэкап"_q)));

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Encrypted Backup (.helixbackup, AES-256-GCM)"_q, u"Зашифрованный бэкап (.helixbackup, AES-256-GCM)"_q)),
			rpl::single(u"Android ↔ Desktop"_q),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ShowEncryptedBackupBox(controller);
		});

		Ui::AddSkip(content);
		Ui::AddDividerText(content, rpl::single(Tr(
			u"Transfers settings, notes, vault, ad filters, per-chat ghost rules, quick replies, bookmarks and optional AI keys securely between Android and Desktop."_q,
			u"Безопасно переносит настройки, заметки, сейф, фильтры, правила призрака, шаблоны, закладки и (опционально) AI-ключи между Android и Desktop."_q)));
		Ui::AddSkip(content);

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Plain JSON Export / Import (Legacy)"_q,
			u"Обычный JSON экспорт / импорт"_q)));

		AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Export Settings & Notes (JSON)"_q, u"Экспорт настроек и заметок (JSON)"_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			const auto dl = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
			const auto path = QFileDialog::getSaveFileName(
				this,
				Tr(u"Export HelixGram Backup"_q, u"Экспорт бэкапа HelixGram"_q),
				QDir(dl.isEmpty() ? Config::DataDir() : dl).filePath(u"helixgram_backup.json"_q),
				u"JSON (*.json)"_q);
			if (path.isEmpty()) return;
			QFile f(path);
			if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				f.write(Config::Instance().exportBackupJson());
				f.close();
				controller->showToast(Tr(u"Backup exported"_q, u"Бэкап экспортирован"_q));
			}
		});

		AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Import Settings & Notes (JSON)"_q, u"Импорт настроек и заметок (JSON)"_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			const auto path = QFileDialog::getOpenFileName(
				this,
				Tr(u"Import HelixGram Backup"_q, u"Импорт бэкапа HelixGram"_q),
				QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
				u"JSON (*.json)"_q);
			if (path.isEmpty()) return;
			QFile f(path);
			if (f.open(QIODevice::ReadOnly) && Config::Instance().importBackupJson(f.readAll())) {
				controller->showToast(Tr(u"Backup imported"_q, u"Бэкап импортирован"_q));
			} else {
				controller->showToast(Tr(u"Invalid backup JSON"_q, u"Некорректный JSON бэкапа"_q));
			}
		});

		Ui::AddSkip(content);
		Ui::AddDivider(content);
		Ui::AddSkip(content);

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"GitHub Updates"_q,
			u"Обновления с GitHub"_q)));

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Update channel"_q, u"Канал обновлений"_q)),
			ConfigUpdates() | rpl::map([] { return ChannelName(Config::GetUpdateChannel()); }),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			const auto cur = static_cast<int>(Config::GetUpdateChannel());
			const auto next = static_cast<UpdateChannel>((cur + 1) % 3);
			Config::Instance().update([next](ConfigData &d) {
				d.updateChannel = static_cast<int>(next);
			});
		});

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Check for updates now"_q, u"Проверить обновления сейчас"_q)),
			rpl::single(u"v"_q + QString::fromLatin1(kVersionStr)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			GitHubUpdater::Instance().checkForUpdates(controller, true);
		});

		Ui::AddSkip(content);
		Ui::ResizeFitChild(this, content);
	}
};

// =========================================================================
// 7. HelixMcp — Built-in Local MCP Server (127.0.0.1)
// =========================================================================

class HelixMcp final : public Section<HelixMcp> {
public:
	HelixMcp(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: Section(parent, controller) {
		setupContent(controller);
	}

	[[nodiscard]] rpl::producer<QString> title() override {
		return rpl::single(Tr(u"MCP Server (AI Agents)"_q, u"MCP-сервер (AI-агенты)"_q));
	}

private:
	void setupContent(not_null<Window::SessionController*> controller) {
		const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);

		auto mcpUpdates = [] {
			return rpl::merge(ConfigUpdates(), McpServer::Instance().stateChanges());
		};

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Local MCP Server (127.0.0.1)"_q,
			u"Локальный MCP-сервер (127.0.0.1)"_q)));

		AddReactiveToggle(
			content,
			Tr(u"Enable local MCP server"_q, u"Включить локальный MCP-сервер"_q),
			[] { return Config::McpEnabled(); },
			[=](bool v) {
				if (v) {
					Config::Instance().ensureMcpToken();
				}
				Config::Instance().update([v](ConfigData &d) {
					d.mcpEnabled = v;
				});
				McpServer::Instance().syncRunningState();
				if (v && !McpServer::Instance().lastError().isEmpty()) {
					controller->showToast(Tr(
						u"MCP bind failed: %1"_q,
						u"Ошибка запуска MCP: %1"_q).arg(McpServer::Instance().lastError()));
				}
			});

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Status"_q, u"Статус"_q)),
			mcpUpdates() | rpl::map([] {
				const auto &srv = McpServer::Instance();
				if (!Config::McpEnabled()) {
					return Tr(u"Stopped"_q, u"Выключен"_q);
				}
				if (srv.isRunning()) {
					return Tr(u"Running (%1)"_q, u"Работает (%1)"_q).arg(srv.endpointUrl());
				}
				if (!srv.lastError().isEmpty()) {
					return Tr(u"Error: %1"_q, u"Ошибка: %1"_q).arg(srv.lastError());
				}
				return Tr(u"Waiting for session"_q, u"Ожидание сессии"_q);
			}),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			QGuiApplication::clipboard()->setText(McpServer::Instance().endpointUrl());
			controller->showToast(Tr(u"MCP endpoint URL copied"_q, u"Адрес MCP скопирован"_q));
		});

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Port (localhost only)"_q, u"Порт (только localhost)"_q)),
			ConfigUpdates() | rpl::map([] { return QString::number(Config::McpPort()); }),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				box->setWidth(st::boxWidth);
				box->setTitle(rpl::single(Tr(u"MCP Server Port"_q, u"Порт MCP-сервера"_q)));
				const auto field = box->addRow(object_ptr<Ui::InputField>(
					box,
					st::defaultInputField,
					rpl::single(u"1024 - 65535"_q),
					QString::number(Config::McpPort())));
				box->addButton(rpl::single(Tr(u"Save"_q, u"Сохранить"_q)), [=] {
					bool ok = false;
					const auto p = field->getLastText().trimmed().toInt(&ok);
					if (!ok || p < 1024 || p > 65535) {
						controller->showToast(Tr(
							u"Enter a port between 1024 and 65535"_q,
							u"Укажите порт от 1024 до 65535"_q));
						return;
					}
					Config::Instance().update([p](ConfigData &d) {
						d.mcpPort = p;
					});
					McpServer::Instance().syncRunningState();
					controller->showToast(Tr(u"MCP port updated"_q, u"Порт MCP обновлён"_q));
					box->closeBox();
				});
				box->addButton(rpl::single(Tr(u"Cancel"_q, u"Отмена"_q)), [=] {
					box->closeBox();
				});
			}));
		});

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Bearer Token (copy)"_q, u"Токен доступа (скопировать)"_q)),
			ConfigUpdates() | rpl::map([] {
				const auto t = Config::McpToken();
				if (t.isEmpty()) {
					return Tr(u"Not generated"_q, u"Не создан"_q);
				}
				return t.left(8) + u"…"_q + t.right(4);
			}),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			const auto token = Config::Instance().ensureMcpToken();
			QGuiApplication::clipboard()->setText(token);
			controller->showToast(Tr(u"Bearer token copied"_q, u"Токен MCP скопирован"_q));
		});

		AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Regenerate Bearer Token"_q, u"Перегенерировать токен"_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			Config::Instance().regenerateMcpToken();
			controller->showToast(Tr(u"New MCP token generated"_q, u"Сгенерирован новый токен MCP"_q));
		});

		AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Show / Copy MCP Client Config (JSON)"_q, u"Показать / скопировать конфиг MCP (JSON)"_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ShowMcpConfigSnippetBox(controller);
		});

		Ui::AddSkip(content);
		Ui::AddDividerText(content, rpl::single(Tr(
			u"Server binds strictly to 127.0.0.1 with Bearer token auth. Supports Streamable HTTP (POST /mcp) and SSE (GET /sse). Hidden Vault chats are never exposed."_q,
			u"Сервер слушает только 127.0.0.1 с авторизацией по Bearer-токену. Поддерживает Streamable HTTP (POST /mcp) и SSE (GET /sse). Чаты из Сейфа никогда не отдаются."_q)));
		Ui::AddSkip(content);

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Access Control"_q,
			u"Доступ к чатам и папкам"_q)));

		AddReactiveToggle(
			content,
			Tr(u"Allow all non-Vault chats"_q, u"Разрешить все чаты (кроме Сейфа)"_q),
			[] { return Config::McpAllowAllChats(); },
			[](bool v) {
				Config::Instance().update([v](ConfigData &d) {
					d.mcpAllowAllChats = v;
				});
			});

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Allowed Folders & Chats..."_q, u"Разрешённые папки и чаты..."_q)),
			ConfigUpdates() | rpl::map([] {
				if (Config::McpAllowAllChats()) {
					return Tr(u"All"_q, u"Все"_q);
				}
				const auto fc = Config::McpAllowedFolderIds().size();
				const auto pc = Config::McpAllowedPeerIds().size();
				return Tr(u"%1 folders, %2 chats"_q, u"%1 папок, %2 чатов"_q).arg(fc).arg(pc);
			}),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ShowMcpAllowlistBox(controller);
		});

		Ui::AddSkip(content);
		Ui::AddDivider(content);
		Ui::AddSkip(content);

		Ui::AddSubsectionTitle(content, rpl::single(Tr(
			u"Write Access & Monitoring"_q,
			u"Отправка сообщений и аудит"_q)));

		AddReactiveToggle(
			content,
			Tr(u"Allow AI to send messages (send_message)"_q, u"Разрешить AI отправку сообщений (send_message)"_q),
			[] { return Config::McpAllowWrite(); },
			[](bool v) {
				Config::Instance().update([v](ConfigData &d) {
					d.mcpAllowWrite = v;
				});
			});

		AddButtonWithLabel(
			content,
			rpl::single(Tr(u"MCP Audit Log"_q, u"Журнал обращений MCP"_q)),
			mcpUpdates() | rpl::map([] {
				return QString::number(McpServer::Instance().auditLog().size());
			}),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ShowMcpAuditLogBox(controller);
		});

		Ui::AddSkip(content);
		Ui::AddDividerText(content, rpl::single(Tr(
			u"Tip: You can also right-click any group or channel in the chat list to grant or revoke MCP access. Creating local drafts (create_draft) is always safe and never sends."_q,
			u"Подсказка: доступ для MCP также можно быстро выдать или забрать через ПКМ по нужной группе или каналу. Создание черновиков (create_draft) безопасно и не отправляет сообщения."_q)));
		Ui::AddSkip(content);
		Ui::ResizeFitChild(this, content);
	}
};

} // namespace

Type HelixMainId() { return HelixMain::Id(); }
Type HelixGhostPrivacyId() { return HelixGhostPrivacy::Id(); }
Type HelixFiltersGuardsId() { return HelixFiltersGuards::Id(); }
Type HelixVoiceMediaId() { return HelixVoiceMedia::Id(); }
Type HelixAiId() { return HelixAi::Id(); }
Type HelixMcpId() { return HelixMcp::Id(); }
Type HelixToolsId() { return HelixTools::Id(); }
Type HelixBackupUpdatesId() { return HelixBackupUpdates::Id(); }

} // namespace Settings

namespace Helix {

void ShowSettingsBox(not_null<Window::SessionController*> controller) {
	controller->showSettings(Settings::HelixMainId());
}

} // namespace Helix
