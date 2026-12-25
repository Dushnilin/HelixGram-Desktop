// HelixGram Desktop — Word-by-Word Edit Diff, Quick Reply Snippets & Local Message Bookmarks.
#include "helix/helix_qol.h"

#include "data/data_chat_filters.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "dialogs/dialogs_common.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_key.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "helix/helix_config.h"
#include "helix/helix_ghost.h"
#include "helix/helix_history_store.h"
#include "helix/helix_privacy.h"
#include "helix/helix_version.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/text/text_utilities.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_settings.h"

#include <QtCore/QDateTime>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
#include <QtCore/QStringList>

#include <algorithm>
#include <vector>

namespace Helix {
namespace {

QStringList TokenizeWords(const QString &text) {
	QStringList out;
	static const QRegularExpression re(u"(\\S+|\\s+)"_q);
	auto it = re.globalMatch(text);
	while (it.hasNext()) {
		out.append(it.next().captured(1));
	}
	return out;
}

} // namespace

// =========================================================================
// Word-by-Word LCS Edit Diff
// =========================================================================

TextWithEntities BuildWordDiff(
		const QString &oldText,
		const QString &newText) {
	auto a = TokenizeWords(oldText);
	auto b = TokenizeWords(newText);

	// Guard against pathological inputs: fall back to line-based comparison if huge.
	constexpr int kMaxTokens = 320;
	if (a.size() > kMaxTokens || b.size() > kMaxTokens) {
		TextWithEntities fallback;
		fallback.append(Ui::Text::Wrapped(
			TextWithEntities{ u"[- "_q + oldText + u" -]\n"_q },
			EntityType::StrikeOut));
		fallback.append(Ui::Text::Wrapped(
			TextWithEntities{ u"[+ "_q + newText + u" +]"_q },
			EntityType::Bold));
		return fallback;
	}

	const int n = static_cast<int>(a.size());
	const int m = static_cast<int>(b.size());
	std::vector<int> dp((n + 1) * (m + 1), 0);
	const auto at = [m](int i, int j) { return i * (m + 1) + j; };

	for (int i = n - 1; i >= 0; --i) {
		for (int j = m - 1; j >= 0; --j) {
			if (a[i] == b[j]) {
				dp[at(i, j)] = dp[at(i + 1, j + 1)] + 1;
			} else {
				dp[at(i, j)] = std::max(dp[at(i + 1, j)], dp[at(i, j + 1)]);
			}
		}
	}

	TextWithEntities result;
	int i = 0;
	int j = 0;
	while (i < n || j < m) {
		if (i < n && j < m && a[i] == b[j]) {
			result.append(a[i]);
			++i;
			++j;
		} else if (j < m && (i == n || dp[at(i, j + 1)] >= dp[at(i + 1, j)])) {
			if (!b[j].trimmed().isEmpty()) {
				result.append(Ui::Text::Wrapped(
					TextWithEntities{ u"+"_q + b[j] },
					EntityType::Bold));
			} else {
				result.append(b[j]);
			}
			++j;
		} else if (i < n) {
			if (!a[i].trimmed().isEmpty()) {
				result.append(Ui::Text::Wrapped(
					TextWithEntities{ a[i] },
					EntityType::StrikeOut));
			} else {
				result.append(a[i]);
			}
			++i;
		}
	}
	return result;
}

void ShowMessageEditDiffBox(
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item) {
	if (Privacy::IsDuressActive()) {
		controller->showToast(Tr(u"No edit history saved"_q, u"История правок отсутствует"_q));
		return;
	}
	const auto peerId = item->history()->peer->id.value;
	const auto msgId = item->id.bare;
	const auto events = HistoryStore::Instance().forPeer(peerId);

	std::vector<HistoryEvent> edits;
	for (const auto &ev : events) {
		if (ev.kind == HistoryEvent::Kind::Edited && ev.msgId == msgId) {
			edits.push_back(ev);
		}
	}
	if (edits.empty()) {
		controller->showToast(Tr(
			u"No previous edits recorded for this message yet"_q,
			u"Для этого сообщения ещё не записано предыдущих версий"_q));
		return;
	}

	const auto currentText = item->originalText().text;
	controller->show(Box([=, edits = std::move(edits)](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"Edit History Diff"_q,
			u"История правок (Diff)"_q)));

		const auto content = box->verticalLayout();
		for (size_t idx = 0; idx < edits.size(); ++idx) {
			const auto &prev = edits[idx];
			const auto &nextText = (idx + 1 < edits.size())
				? edits[idx + 1].text
				: currentText;
			const auto ts = QDateTime::fromSecsSinceEpoch(prev.eventDate)
				.toString(u"dd.MM.yyyy HH:mm"_q);

			Ui::AddSubsectionTitle(content, rpl::single(
				Tr(u"Revision #%1 (%2)"_q, u"Правка #%1 (%2)"_q)
					.arg(idx + 1)
					.arg(ts)));
			const auto diff = BuildWordDiff(prev.text, nextText);
			const auto lbl = box->addRow(object_ptr<Ui::FlatLabel>(
				content,
				rpl::single(diff),
				st::boxLabel));
			lbl->setSelectable(true);
			Ui::AddDivider(content);
		}

		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

// =========================================================================
// Quick Reply Snippets (/cmd)
// =========================================================================

QString ExpandQuickReplyTemplate(
		const QString &tpl,
		PeerData *peer,
		UserData *self) {
	QString out = tpl;
	const auto now = QDateTime::currentDateTime();
	out.replace(u"{date}"_q, now.toString(u"dd.MM.yyyy"_q));
	out.replace(u"{time}"_q, now.toString(u"HH:mm"_q));
	out.replace(u"{name}"_q, peer ? peer->shortName() : QString());
	out.replace(u"{chat}"_q, peer ? peer->name() : QString());
	out.replace(u"{me}"_q, self ? self->name() : QString());
	return out;
}

QString ResolveQuickReplyCommand(
		const QString &commandWithSlash,
		PeerData *peer,
		UserData *self) {
	if (!commandWithSlash.startsWith('/')) {
		return {};
	}
	auto cmd = commandWithSlash.mid(1).trimmed();
	const auto atPos = cmd.indexOf('@');
	if (atPos > 0) {
		cmd = cmd.left(atPos);
	}
	const auto snap = Config::Instance().snapshot();
	for (const auto &item : snap.quickReplies) {
		if (item.command.compare(cmd, Qt::CaseInsensitive) == 0) {
			return ExpandQuickReplyTemplate(item.text, peer, self);
		}
	}
	return {};
}

void ShowQuickRepliesBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"Quick Reply Snippets (/cmd)"_q,
			u"Шаблоны быстрых ответов (/cmd)"_q)));

		const auto content = box->verticalLayout();
		box->addRow(object_ptr<Ui::FlatLabel>(
			content,
			rpl::single(Tr(
				u"Type /command in any chat input to expand locally (no Premium required). Variables: {date}, {time}, {name}, {chat}, {me}."_q,
				u"Введите /команду в любом чате для автоподстановки (без Premium). Переменные: {date}, {time}, {name}, {chat}, {me}."_q)),
			st::boxLabel));
		Ui::AddSkip(content);

		const auto cmdField = box->addRow(object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(Tr(u"Command (without /, e.g. card)"_q, u"Команда (без /, напр. card)"_q)),
			QString()));
		const auto textField = box->addRow(object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			Ui::InputField::Mode::MultiLine,
			rpl::single(Tr(u"Expanded text..."_q, u"Текст шаблона..."_q)),
			QString()));

		const auto listWrap = content->add(object_ptr<Ui::VerticalLayout>(content));
		const auto rebuild = std::make_shared<Fn<void()>>();
		*rebuild = [=] {
			while (listWrap->count() > 0) {
				delete listWrap->widgetAt(0);
			}
			Ui::AddDivider(listWrap);
			Ui::AddSubsectionTitle(listWrap, rpl::single(Tr(
				u"Saved Snippets (click to remove)"_q,
				u"Сохранённые шаблоны (нажмите чтобы удалить)"_q)));
			const auto items = Config::Instance().snapshot().quickReplies;
			if (items.empty()) {
				listWrap->add(
					object_ptr<Ui::FlatLabel>(
						listWrap,
						rpl::single(Tr(u"No snippets yet."_q, u"Шаблонов пока нет."_q)),
						st::boxDividerLabel),
					st::boxRowPadding);
			} else {
				for (int i = 0; i < static_cast<int>(items.size()); ++i) {
					const auto &it = items[i];
					auto preview = it.text;
					preview.replace('\n', ' ');
					if (preview.size() > 42) {
						preview = preview.left(42) + u"…"_q;
					}
					const auto btn = Settings::AddButtonWithLabel(
						listWrap,
						rpl::single(u"/"_q + it.command + u" — "_q + preview),
						rpl::single(Tr(u"Delete"_q, u"Удалить"_q)),
						st::settingsButtonNoIcon);
					btn->setClickedCallback([=] {
						Config::Instance().update([i](ConfigData &d) {
							if (i >= 0 && i < static_cast<int>(d.quickReplies.size())) {
								d.quickReplies.erase(d.quickReplies.begin() + i);
							}
						});
						(*rebuild)();
					});
				}
			}
		};

		Settings::AddButtonWithIcon(
			content,
			rpl::single(Tr(u"+ Save snippet"_q, u"+ Сохранить шаблон"_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			auto cmd = cmdField->getLastText().trimmed();
			while (cmd.startsWith('/')) {
				cmd.remove(0, 1);
			}
			cmd.replace(' ', '_');
			const auto body = textField->getLastText().trimmed();
			if (cmd.isEmpty() || body.isEmpty()) {
				controller->showToast(Tr(
					u"Fill in both command and text"_q,
					u"Заполните команду и текст шаблона"_q));
				return;
			}
			Config::Instance().update([cmd, body](ConfigData &d) {
				for (auto &existing : d.quickReplies) {
					if (existing.command.compare(cmd, Qt::CaseInsensitive) == 0) {
						existing.text = body;
						return;
					}
				}
				d.quickReplies.push_back({ cmd, body });
			});
			cmdField->setText(QString());
			textField->setText(QString());
			(*rebuild)();
		});

		(*rebuild)();

		box->addButton(rpl::single(Tr(u"Done"_q, u"Готово"_q)), [=] {
			box->closeBox();
		});
	}));
}

// =========================================================================
// Local Message Bookmarks with #tags
// =========================================================================

void ShowAddBookmarkBox(
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item) {
	if (Privacy::IsDuressActive()) {
		return;
	}
	const auto peer = item->history()->peer;
	const auto peerId = peer->id.value;
	const auto msgId = item->id.bare;
	const auto peerTitle = peer->name();
	const auto sender = item->from()->name();
	auto preview = item->originalText().text.trimmed();
	if (preview.isEmpty() && item->media()) {
		preview = u"[Media]"_q;
	}
	if (preview.size() > 300) {
		preview = preview.left(300) + u"…"_q;
	}

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWidth);
		box->setTitle(rpl::single(Tr(
			u"Bookmark Message"_q,
			u"Добавить в закладки"_q)));

		const auto content = box->verticalLayout();
		box->addRow(object_ptr<Ui::FlatLabel>(
			content,
			rpl::single(QString(u"%1 • %2\n%3"_q).arg(peerTitle, sender, preview.left(140))),
			st::boxDividerLabel));
		Ui::AddSkip(content);

		const auto tagsField = box->addRow(object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(Tr(u"Tags (e.g. #work #important)"_q, u"Теги (напр. #работа #важное)"_q)),
			QString()));
		const auto noteField = box->addRow(object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			Ui::InputField::Mode::MultiLine,
			rpl::single(Tr(u"Optional personal note..."_q, u"Личная заметка (необязательно)..."_q)),
			QString()));

		box->addButton(rpl::single(Tr(u"Save"_q, u"Сохранить"_q)), [=] {
			QStringList tags;
			const auto rawTags = tagsField->getLastText()
				.split(QRegularExpression(u"[\\s,;]+"_q), Qt::SkipEmptyParts);
			for (auto t : rawTags) {
				if (!t.startsWith('#')) {
					t.prepend('#');
				}
				if (t.size() > 1 && !tags.contains(t, Qt::CaseInsensitive)) {
					tags.append(t.toLower());
				}
			}
			BookmarkItem bm;
			bm.peerId = peerId;
			bm.msgId = msgId;
			bm.peerTitle = peerTitle;
			bm.sender = sender;
			bm.text = preview;
			bm.note = noteField->getLastText().trimmed();
			bm.tags = tags;
			bm.createdAt = QDateTime::currentSecsSinceEpoch();

			Config::Instance().update([bm](ConfigData &d) {
				d.bookmarks.erase(
					std::remove_if(d.bookmarks.begin(), d.bookmarks.end(), [&](const BookmarkItem &x) {
						return x.peerId == bm.peerId && x.msgId == bm.msgId;
					}),
					d.bookmarks.end());
				d.bookmarks.insert(d.bookmarks.begin(), bm);
			});
			controller->showToast(Tr(u"Bookmark saved"_q, u"Закладка сохранена"_q));
			box->closeBox();
		});
		box->addButton(rpl::single(Tr(u"Cancel"_q, u"Отмена"_q)), [=] {
			box->closeBox();
		});
	}));
}

void ShowBookmarksBox(not_null<Window::SessionController*> controller) {
	if (Privacy::IsDuressActive()) {
		controller->showToast(Tr(u"No bookmarks saved"_q, u"Закладок пока нет"_q));
		return;
	}
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"Message Bookmarks"_q,
			u"Закладки сообщений"_q)));

		const auto content = box->verticalLayout();
		const auto searchField = box->addRow(object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(Tr(u"Search by text, chat, note or #tag..."_q, u"Поиск по тексту, чату, заметке или #тегу..."_q)),
			QString()));

		const auto listWrap = content->add(object_ptr<Ui::VerticalLayout>(content));
		const auto weakBox = base::make_weak(box);
		const auto weakCtrl = base::make_weak(controller);

		const auto rebuild = std::make_shared<Fn<void()>>();
		*rebuild = [=] {
			while (listWrap->count() > 0) {
				delete listWrap->widgetAt(0);
			}
			const auto query = searchField->getLastText().trimmed();
			const auto all = Config::Instance().snapshot().bookmarks;
			int shown = 0;
			for (size_t i = 0; i < all.size(); ++i) {
				const auto &bm = all[i];
				if (!query.isEmpty()) {
					const auto tagsJoined = bm.tags.join(' ');
					if (!bm.text.contains(query, Qt::CaseInsensitive)
						&& !bm.note.contains(query, Qt::CaseInsensitive)
						&& !bm.peerTitle.contains(query, Qt::CaseInsensitive)
						&& !tagsJoined.contains(query, Qt::CaseInsensitive)) {
						continue;
					}
				}
				++shown;
				const auto title = QString(u"%1 — %2"_q)
					.arg(bm.peerTitle, bm.tags.isEmpty() ? bm.sender : bm.tags.join(' '));
				auto body = bm.text;
				if (!bm.note.isEmpty()) {
					body += u"\n📝 "_q + bm.note;
				}
				const auto btn = Settings::AddButtonWithLabel(
					listWrap,
					rpl::single(title),
					rpl::single(Tr(u"Jump"_q, u"Перейти"_q)),
					st::settingsButtonNoIcon);
				btn->setClickedCallback([=, pid = bm.peerId, mid = bm.msgId] {
					if (const auto c = weakCtrl.get()) {
						c->showPeerHistory(
							PeerId(pid),
							Window::SectionShow::Way::Forward,
							MsgId(mid));
					}
					if (const auto b = weakBox.get()) {
						b->closeBox();
					}
				});
				const auto desc = listWrap->add(
					object_ptr<Ui::FlatLabel>(listWrap, rpl::single(body), st::boxDividerLabel),
					st::boxRowPadding);
				desc->setSelectable(true);
				Settings::AddButtonWithIcon(
					listWrap,
					rpl::single(Tr(u"Remove bookmark"_q, u"Удалить закладку"_q)),
					st::settingsButtonNoIcon
				)->setClickedCallback([=, pid = bm.peerId, mid = bm.msgId] {
					Config::Instance().update([pid, mid](ConfigData &d) {
						d.bookmarks.erase(
							std::remove_if(d.bookmarks.begin(), d.bookmarks.end(), [&](const BookmarkItem &x) {
								return x.peerId == pid && x.msgId == mid;
							}),
							d.bookmarks.end());
					});
					(*rebuild)();
				});
				Ui::AddDivider(listWrap);
			}
			if (shown == 0) {
				listWrap->add(
					object_ptr<Ui::FlatLabel>(
						listWrap,
						rpl::single(Tr(
							u"No bookmarks found. Right-click any message → \"Bookmark with #tags\"."_q,
							u"Закладок нет. Нажмите ПКМ по любому сообщению → «В закладки с #тегами»."_q)),
						st::boxDividerLabel),
					st::boxRowPadding);
			}
		};

		searchField->changes() | rpl::on_next([=] {
			(*rebuild)();
		}, searchField->lifetime());

		(*rebuild)();

		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

// =========================================================================
// Unread Navigator & Quick Jump for Folders
// =========================================================================

namespace {

struct UnreadChatEntry {
	not_null<History*> history;
	not_null<PeerData*> peer;
	QString title;
	QString preview;
	int unreadCount = 0;
	bool unreadMark = false;
	bool muted = false;
	bool hasMention = false;
	bool hasReaction = false;
	bool hasPoll = false;
};

QString ResolveFolderDisplayTitle(
		not_null<Window::SessionController*> controller,
		int filterId,
		const QString &hint) {
	if (!hint.isEmpty()) {
		return hint;
	}
	if (filterId <= 0) {
		return Tr(u"All Chats"_q, u"Все чаты"_q);
	}
	const auto &list = controller->session().data().chatsFilters().list();
	for (const auto &f : list) {
		if (f.id() == filterId) {
			const auto t = f.title().text.text;
			if (!t.isEmpty()) {
				return t;
			}
		}
	}
	return Tr(u"Folder #%1"_q, u"Папка #%1"_q).arg(filterId);
}

std::vector<UnreadChatEntry> CollectUnreadChatsInFolder(
		not_null<Window::SessionController*> controller,
		int filterId) {
	std::vector<UnreadChatEntry> out;
	auto &data = controller->session().data();
	const auto list = (filterId > 0)
		? data.chatsFilters().chatsList(FilterId(filterId))
		: data.chatsList();
	if (!list) {
		return out;
	}
	for (const auto &row : list->indexed()->all()) {
		const auto history = row->history();
		if (!history) {
			continue;
		}
		const auto peer = history->peer;
		if (Config::IsPeerHidden(peer->id.value)) {
			continue;
		}
		const auto badges = history->chatListBadgesState();
		if (!badges.unread && !badges.mention && !badges.reaction && !badges.poll) {
			continue;
		}
		UnreadChatEntry entry{
			.history = history,
			.peer = peer,
			.title = peer->name(),
			.unreadCount = badges.unreadCounter,
			.unreadMark = badges.unread && (badges.unreadCounter == 0),
			.muted = badges.unreadMuted,
			.hasMention = badges.mention,
			.hasReaction = badges.reaction,
			.hasPoll = badges.poll,
		};
		if (const auto last = history->chatListPreviewMessage()) {
			auto txt = last->originalText().text.trimmed();
			txt.replace('\n', ' ');
			if (txt.isEmpty() && last->media()) {
				txt = Tr(u"[Media]"_q, u"[Медиа]"_q);
			}
			if (txt.size() > 110) {
				txt = txt.left(110) + u"…"_q;
			}
			entry.preview = txt;
		}
		out.push_back(std::move(entry));
	}
	return out;
}

} // namespace

void JumpToNextUnreadInFolder(
		not_null<Window::SessionController*> controller,
		int filterId) {
	const auto unread = CollectUnreadChatsInFolder(controller, filterId);
	if (unread.empty()) {
		controller->showToast(Tr(
			u"No unread chats in this folder"_q,
			u"В этой папке нет непрочитанных чатов"_q));
		return;
	}
	const auto activeKey = controller->activeChatCurrent();
	const auto activePeer = activeKey.peer();

	size_t nextIdx = 0;
	if (activePeer) {
		for (size_t i = 0; i < unread.size(); ++i) {
			if (unread[i].peer == activePeer) {
				nextIdx = (i + 1) % unread.size();
				break;
			}
		}
	}
	const auto &target = unread[nextIdx];
	controller->showPeerHistory(
		target.peer,
		Window::SectionShow::Way::ClearStack,
		ShowAtUnreadMsgId);
	controller->showToast(Tr(
		u"Unread %1/%2: %3"_q,
		u"Непрочитанный %1/%2: %3"_q)
		.arg(nextIdx + 1)
		.arg(unread.size())
		.arg(target.title));
}

void ShowUnreadNavigatorBox(
		not_null<Window::SessionController*> controller,
		int filterId,
		const QString &folderTitle) {
	const auto resolvedTitle = ResolveFolderDisplayTitle(
		controller,
		filterId,
		folderTitle);

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"Unread Chats — %1"_q,
			u"Непрочитанные — %1"_q).arg(resolvedTitle)));

		const auto content = box->verticalLayout();
		const auto searchField = box->addRow(object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(Tr(
				u"Filter unread chats by name or message..."_q,
				u"Поиск непрочитанного чата по имени или тексту..."_q)),
			QString()));

		const auto filterMode = box->lifetime().make_state<int>(0); // 0=all, 1=unmuted, 2=@/heart
		const auto modeLabels = box->lifetime().make_state<rpl::event_stream<QString>>();
		const auto modeName = [](int m) {
			if (m == 1) return Tr(u"Unmuted only"_q, u"Только со звуком"_q);
			if (m == 2) return Tr(u"@Mentions & Reactions"_q, u"Только с @ и реакциями"_q);
			return Tr(u"All unread"_q, u"Все непрочитанные"_q);
		};
		const auto modeBtn = Settings::AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Show"_q, u"Показать"_q)),
			modeLabels->events_starting_with(modeName(0)),
			st::settingsButtonNoIcon);

		const auto summaryLabel = box->addRow(object_ptr<Ui::FlatLabel>(
			content,
			rpl::single(QString()),
			st::boxDividerLabel));

		Ui::AddDivider(content);
		const auto listWrap = content->add(object_ptr<Ui::VerticalLayout>(content));
		const auto weakBox = base::make_weak(box);
		const auto weakCtrl = base::make_weak(controller);

		const auto rebuild = std::make_shared<Fn<void()>>();
		*rebuild = [=] {
			while (listWrap->count() > 0) {
				delete listWrap->widgetAt(0);
			}
			const auto all = CollectUnreadChatsInFolder(controller, filterId);
			const auto q = searchField->getLastText().trimmed();
			const int mode = *filterMode;

			int shownChats = 0;
			int totalMsgs = 0;
			for (const auto &entry : all) {
				if (mode == 1 && entry.muted && !entry.hasMention) {
					continue;
				}
				if (mode == 2 && !entry.hasMention && !entry.hasReaction && !entry.hasPoll) {
					continue;
				}
				if (!q.isEmpty()
					&& !entry.title.contains(q, Qt::CaseInsensitive)
					&& !entry.preview.contains(q, Qt::CaseInsensitive)) {
					continue;
				}
				++shownChats;
				totalMsgs += entry.unreadCount;

				QStringList tags;
				if (entry.unreadCount > 0) {
					tags.append(QString::number(entry.unreadCount));
				} else if (entry.unreadMark) {
					tags.append(Tr(u"mark"_q, u"метка"_q));
				}
				if (entry.hasMention) tags.append(u"@"_q);
				if (entry.hasReaction) tags.append(u"♥"_q);
				if (entry.hasPoll) tags.append(u"📊"_q);
				if (entry.muted) tags.append(u"🔇"_q);

				const auto btn = Settings::AddButtonWithLabel(
					listWrap,
					rpl::single(entry.title),
					rpl::single(tags.join(u" · "_q)),
					st::settingsButtonNoIcon);
				btn->setClickedCallback([=, peer = entry.peer] {
					if (const auto c = weakCtrl.get()) {
						c->showPeerHistory(
							peer,
							Window::SectionShow::Way::ClearStack,
							ShowAtUnreadMsgId);
					}
					if (const auto b = weakBox.get()) {
						b->closeBox();
					}
				});
				if (!entry.preview.isEmpty()) {
					listWrap->add(
						object_ptr<Ui::FlatLabel>(
							listWrap,
							rpl::single(entry.preview),
							st::boxDividerLabel),
						style::margins(
							st::boxRowPadding.left(),
							0,
							st::boxRowPadding.right(),
							st::defaultVerticalListSkip));
				}
				Ui::AddDivider(listWrap);
				if (shownChats >= 150) {
					break;
				}
			}

			summaryLabel->setText(Tr(
				u"%1 unread chats (%2 messages) in \"%3\""_q,
				u"Непрочитанных чатов: %1 (сообщений: %2) в «%3»"_q)
				.arg(shownChats)
				.arg(totalMsgs)
				.arg(resolvedTitle));

			if (shownChats == 0) {
				listWrap->add(
					object_ptr<Ui::FlatLabel>(
						listWrap,
						rpl::single(Tr(
							u"No matching unread chats."_q,
							u"Подходящих непрочитанных чатов нет."_q)),
						st::boxDividerLabel),
					st::boxRowPadding);
			}
		};

		modeBtn->setClickedCallback([=] {
			*filterMode = (*filterMode + 1) % 3;
			modeLabels->fire(modeName(*filterMode));
			(*rebuild)();
		});
		searchField->changes() | rpl::on_next([=] {
			(*rebuild)();
		}, searchField->lifetime());

		(*rebuild)();

		box->addLeftButton(
			rpl::single(Tr(u"Next unread"_q, u"К следующему"_q)),
			[=] {
				JumpToNextUnreadInFolder(controller, filterId);
				box->closeBox();
			});
		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

} // namespace Helix
