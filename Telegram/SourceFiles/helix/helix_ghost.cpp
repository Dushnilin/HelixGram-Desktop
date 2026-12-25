// HelixGram Desktop — Ghost Mode 2.0 implementation.
#include "helix/helix_ghost.h"

#include "api/api_updates.h"
#include "apiwrap.h"
#include "data/data_channel.h"
#include "data/data_forum.h"
#include "data/data_forum_topic.h"
#include "data/data_histories.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "helix/helix_config.h"
#include "helix/helix_version.h"
#include "history/history.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_settings.h"

#include <QtCore/QDateTime>
#include <QtCore/QHash>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>

namespace Helix::Ghost {
namespace {

QMutex &BypassMutex() {
	static QMutex m;
	return m;
}

QHash<quint64, qint64> &ReadBypassUntilMs() {
	static QHash<quint64, qint64> map;
	return map;
}

bool IsReadBypassed(PeerId peerId) {
	if (!peerId) {
		return false;
	}
	const auto now = QDateTime::currentMSecsSinceEpoch();
	QMutexLocker lock(&BypassMutex());
	const auto it = ReadBypassUntilMs().find(peerId.value);
	if (it == ReadBypassUntilMs().end()) {
		return false;
	}
	if (it.value() < now) {
		ReadBypassUntilMs().erase(it);
		return false;
	}
	return true;
}

bool ResolveRule(int perChatMode, bool globalEnabled) {
	if (perChatMode == 1) {
		return true; // Always Ghost
	}
	if (perChatMode == 2) {
		return false; // Always Normal
	}
	return globalEnabled;
}

QString RuleLabel(int mode) {
	if (mode == 1) {
		return Tr(u"Always Ghost"_q, u"Всегда Призрак"_q);
	}
	if (mode == 2) {
		return Tr(u"Always Normal"_q, u"Всегда Обычный"_q);
	}
	return Tr(u"Default"_q, u"По умолчанию"_q);
}

int NextRuleMode(int mode) {
	return (mode + 1) % 3;
}

} // namespace

bool IsMasterActive() {
	const auto snap = Config::Instance().snapshot();
	return snap.ghostMasterEnabled
		|| (snap.ghostReadReceipts
			&& snap.ghostTyping
			&& snap.ghostOnline
			&& snap.ghostStoryViews);
}

void SendImmediateOffline(not_null<Main::Session*> session) {
	session->api().request(
		MTPaccount_UpdateStatus(MTP_bool(true))
	).send();
}

void SetMasterEnabled(not_null<Main::Session*> session, bool enabled) {
	Config::Instance().update([enabled](ConfigData &d) {
		d.ghostMasterEnabled = enabled;
		d.ghostReadReceipts = enabled;
		d.ghostTyping = enabled;
		d.ghostOnline = enabled;
		d.ghostStoryViews = enabled;
		if (enabled) {
			d.ghostHideChannelViews = true;
			d.ghostReadContents = true;
			d.ghostOfflineAfterSend = true;
		}
	});
	if (enabled) {
		SendImmediateOffline(session);
	} else {
		session->updates().updateOnline();
	}
}

bool ShouldBlockOnline() {
	return Config::GhostMasterEnabled() || Config::GhostOnline();
}

bool ShouldBlockRead(PeerId peerId) {
	if (IsReadBypassed(peerId)) {
		return false;
	}
	const auto globalOn = Config::GhostMasterEnabled()
		|| Config::GhostReadReceipts();
	if (!peerId) {
		return globalOn;
	}
	const auto rule = Config::PerChatGhost(peerId.value);
	return ResolveRule(rule.read, globalOn);
}

bool ShouldBlockReadContents(PeerId peerId) {
	if (IsReadBypassed(peerId)) {
		return false;
	}
	if (!Config::GhostReadContents()) {
		return false;
	}
	return ShouldBlockRead(peerId);
}

bool ShouldBlockTyping(PeerId peerId) {
	const auto globalOn = Config::GhostMasterEnabled()
		|| Config::GhostTyping();
	if (!peerId) {
		return globalOn;
	}
	const auto rule = Config::PerChatGhost(peerId.value);
	return ResolveRule(rule.typing, globalOn);
}

bool ShouldBlockStories(PeerId peerId) {
	const auto globalOn = Config::GhostMasterEnabled()
		|| Config::GhostStoryViews();
	if (!peerId) {
		return globalOn;
	}
	const auto rule = Config::PerChatGhost(peerId.value);
	return ResolveRule(rule.stories, globalOn);
}

bool ShouldBlockChannelViews(PeerId peerId) {
	if (!Config::GhostHideChannelViews()) {
		return false;
	}
	return ShouldBlockRead(peerId);
}

void AllowReadTemporarily(PeerId peerId, int durationMs) {
	if (!peerId) {
		return;
	}
	QMutexLocker lock(&BypassMutex());
	ReadBypassUntilMs().insert(
		peerId.value,
		QDateTime::currentMSecsSinceEpoch() + durationMs);
}

void ClearReadBypass(PeerId peerId) {
	if (!peerId) {
		return;
	}
	QMutexLocker lock(&BypassMutex());
	ReadBypassUntilMs().remove(peerId.value);
}

void MarkPeerReadOnServer(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	AllowReadTemporarily(peer->id, 6000);
	const auto history = peer->owner().history(peer);
	history->owner().histories().readInbox(history);
	if (const auto migrated = history->migrateSibling()) {
		AllowReadTemporarily(migrated->peer->id, 6000);
		migrated->owner().histories().readInbox(migrated);
	}
	if (const auto forum = peer->forum()) {
		forum->enumerateTopics([=](not_null<Data::ForumTopic*> topic) {
			topic->readTillEnd();
		});
	}
	// Also clear unread mentions (@), reactions (heart), and poll votes on server + locally.
	auto &api = peer->session().api();
	api.request(MTPmessages_ReadMentions(
		MTP_flags(MTPmessages_ReadMentions::Flags(0)),
		peer->input(),
		MTP_int(0)
	)).done([=](const MTPmessages_AffectedHistory &result) {
		peer->session().api().applyAffectedHistory(peer, result);
		peer->owner().history(peer)->clearUnreadMentionsFor(0);
	}).send();
	api.request(MTPmessages_ReadReactions(
		MTP_flags(MTPmessages_ReadReactions::Flags(0)),
		peer->input(),
		MTP_int(0),
		MTPInputPeer()
	)).done([=](const MTPmessages_AffectedHistory &result) {
		peer->session().api().applyAffectedHistory(peer, result);
		peer->owner().history(peer)->clearUnreadReactionsFor(0, nullptr);
	}).send();
	api.request(MTPmessages_ReadPollVotes(
		MTP_flags(MTPmessages_ReadPollVotes::Flags(0)),
		peer->input(),
		MTP_int(0)
	)).done([=](const MTPmessages_AffectedHistory &result) {
		peer->session().api().applyAffectedHistory(peer, result);
		peer->owner().history(peer)->clearUnreadPollVotesFor(0);
	}).send();
	history->clearUnreadMentionsFor(0);
	history->clearUnreadReactionsFor(0, nullptr);
	history->clearUnreadPollVotesFor(0);

	controller->showToast(Tr(
		u"Marked read on server (incl. @mentions & reactions)"_q,
		u"Отмечено прочитанным на сервере (включая @ и реакции)"_q));
}

void OnOutgoingMessageSent(
		not_null<Main::Session*> session,
		not_null<History*> history) {
	if (ShouldBlockOnline() && Config::GhostOfflineAfterSend()) {
		SendImmediateOffline(session);
	}
	if (Config::GhostMarkReadAfterSend() && ShouldBlockRead(history->peer->id)) {
		AllowReadTemporarily(history->peer->id, 4000);
		history->owner().histories().readInbox(history);
	}
}

void ShowPerChatGhostBox(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	const auto peerId = peer->id.value;
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWidth);
		box->setTitle(rpl::single(Tr(
			u"Per-Chat Ghost Mode"_q,
			u"Режим призрака для чата"_q)));

		const auto content = box->verticalLayout();
		box->addRow(object_ptr<Ui::FlatLabel>(
			content,
			rpl::single(peer->name() + u"\n"_q + Tr(
				u"Override global Ghost Mode settings specifically for this chat."_q,
				u"Переопределите глобальные настройки Режима призрака только для этого чата."_q)),
			st::boxLabel));
		Ui::AddSkip(content);

		const auto state = box->lifetime().make_state<PerChatGhostRule>(
			Config::PerChatGhost(peerId));
		const auto readLabels = box->lifetime().make_state<rpl::event_stream<QString>>();
		const auto typingLabels = box->lifetime().make_state<rpl::event_stream<QString>>();
		const auto storiesLabels = box->lifetime().make_state<rpl::event_stream<QString>>();

		const auto saveAndRefresh = [=] {
			Config::Instance().setPerChatGhost(peerId, *state);
			readLabels->fire(RuleLabel(state->read));
			typingLabels->fire(RuleLabel(state->typing));
			storiesLabels->fire(RuleLabel(state->stories));
		};

		Settings::AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Read receipts & views"_q, u"Прочтение и просмотры"_q)),
			readLabels->events_starting_with(RuleLabel(state->read)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			state->read = NextRuleMode(state->read);
			saveAndRefresh();
		});

		Settings::AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Typing / recording status"_q, u"Статус набора / записи"_q)),
			typingLabels->events_starting_with(RuleLabel(state->typing)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			state->typing = NextRuleMode(state->typing);
			saveAndRefresh();
		});

		Settings::AddButtonWithLabel(
			content,
			rpl::single(Tr(u"Story views"_q, u"Просмотр историй"_q)),
			storiesLabels->events_starting_with(RuleLabel(state->stories)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			state->stories = NextRuleMode(state->stories);
			saveAndRefresh();
		});

		box->addLeftButton(
			rpl::single(Tr(u"Reset"_q, u"Сбросить"_q)),
			[=] {
				*state = PerChatGhostRule{};
				saveAndRefresh();
				controller->showToast(Tr(
					u"Chat Ghost rules reset to Default"_q,
					u"Правила призрака сброшены на «По умолчанию»"_q));
			});
		box->addButton(
			rpl::single(Tr(u"Done"_q, u"Готово"_q)),
			[=] { box->closeBox(); });
	}));
}

QString StatusBadgeText() {
	const auto snap = Config::Instance().snapshot();
	if (snap.ghostMasterEnabled
		|| (snap.ghostReadReceipts && snap.ghostTyping && snap.ghostOnline && snap.ghostStoryViews)) {
		return Tr(u"Full Ghost"_q, u"Полный"_q);
	}
	int count = 0;
	if (snap.ghostReadReceipts) ++count;
	if (snap.ghostTyping) ++count;
	if (snap.ghostOnline) ++count;
	if (snap.ghostStoryViews) ++count;
	if (count > 0) {
		return Tr(u"Custom (%1/4)"_q, u"Частично (%1/4)"_q).arg(count);
	}
	return Tr(u"Off"_q, u"Выкл"_q);
}

} // namespace Helix::Ghost
