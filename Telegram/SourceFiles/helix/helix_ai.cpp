// HelixGram Desktop — AI Suite implementation (OpenAI-compatible / Gemini / Ollama).
#include "helix/helix_ai.h"

#include "data/data_peer.h"
#include "data/data_session.h"
#include "helix/helix_config.h"
#include "helix/helix_version.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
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
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <set>

namespace Helix {
namespace {

QString ExtractTextTranscript(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer,
		const std::vector<FullMsgId> &selectedIds,
		int maxMessages) {
	std::vector<not_null<HistoryItem*>> items;
	if (!selectedIds.empty()) {
		for (const auto &fid : selectedIds) {
			if (const auto item = controller->session().data().message(fid)) {
				if (item->isRegular()) {
					items.push_back(item);
				}
			}
		}
	} else if (const auto history = controller->session().data().historyLoaded(peer)) {
		for (auto it = history->blocks.rbegin(); it != history->blocks.rend(); ++it) {
			const auto &block = *it;
			for (auto mit = block->messages.rbegin(); mit != block->messages.rend(); ++mit) {
				const auto item = (*mit)->data();
				if (item->isRegular() && !item->originalText().text.trimmed().isEmpty()) {
					items.push_back(item);
					if (static_cast<int>(items.size()) >= maxMessages) {
						break;
					}
				}
			}
			if (static_cast<int>(items.size()) >= maxMessages) {
				break;
			}
		}
	}
	std::sort(items.begin(), items.end(), [](not_null<HistoryItem*> a, not_null<HistoryItem*> b) {
		return a->id < b->id;
	});
	QString out;
	for (const auto &item : items) {
		auto txt = item->originalText().text.trimmed();
		if (txt.isEmpty()) {
			continue;
		}
		if (txt.size() > 400) {
			txt = txt.left(400) + u"…"_q;
		}
		out += QString(u"[#%1] %2: %3\n"_q)
			.arg(item->id.bare)
			.arg(item->from()->name(), txt);
	}
	return out;
}

} // namespace

void CompleteAiAsync(
		const QString &systemPrompt,
		const QString &userPrompt,
		Fn<void(QString, QString)> callback) {
	if (!callback) {
		return;
	}
	const auto urlStr = Config::AiApiUrl().trimmed();
	const auto apiKey = Config::AiApiKey().trimmed();
	const auto model = Config::AiModel().trimmed();
	if (urlStr.isEmpty() || model.isEmpty()) {
		callback(QString(), Tr(
			u"Configure AI API URL and model in HelixGram+ settings first."_q,
			u"Сначала укажите AI API URL и модель в настройках HelixGram+."_q));
		return;
	}

	const bool isGemini = urlStr.contains(u"generativelanguage.googleapis.com"_q, Qt::CaseInsensitive);
	QString finalUrl = urlStr;
	QByteArray body;

	if (isGemini) {
		if (!finalUrl.contains(u":generateContent"_q)) {
			if (!finalUrl.endsWith('/')) {
				finalUrl += '/';
			}
			finalUrl += u"models/"_q + model + u":generateContent"_q;
		}
		if (!apiKey.isEmpty() && !finalUrl.contains(u"key="_q)) {
			finalUrl += (finalUrl.contains('?') ? u"&key="_q : u"?key="_q) + apiKey;
		}
		QJsonObject payload;
		if (!systemPrompt.isEmpty()) {
			QJsonObject sysPart;
			sysPart.insert(u"text"_q, systemPrompt);
			QJsonObject sysInst;
			sysInst.insert(u"parts"_q, QJsonArray{ sysPart });
			payload.insert(u"systemInstruction"_q, sysInst);
		}
		QJsonObject userPart;
		userPart.insert(u"text"_q, userPrompt);
		QJsonObject content;
		content.insert(u"role"_q, u"user"_q);
		content.insert(u"parts"_q, QJsonArray{ userPart });
		payload.insert(u"contents"_q, QJsonArray{ content });
		body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
	} else {
		QJsonArray messages;
		if (!systemPrompt.isEmpty()) {
			QJsonObject sys;
			sys.insert(u"role"_q, u"system"_q);
			sys.insert(u"content"_q, systemPrompt);
			messages.append(sys);
		}
		QJsonObject usr;
		usr.insert(u"role"_q, u"user"_q);
		usr.insert(u"content"_q, userPrompt);
		messages.append(usr);

		QJsonObject payload;
		payload.insert(u"model"_q, model);
		payload.insert(u"messages"_q, messages);
		payload.insert(u"temperature"_q, 0.3);
		body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
	}

	auto *nam = new QNetworkAccessManager();
	QNetworkRequest req((QUrl(finalUrl)));
	req.setHeader(QNetworkRequest::ContentTypeHeader, u"application/json"_q);
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	if (!isGemini && !apiKey.isEmpty()) {
		req.setRawHeader("Authorization", ("Bearer " + apiKey).toUtf8());
	}

	auto *reply = nam->post(req, body);
	QObject::connect(reply, &QNetworkReply::finished, [=] {
		const auto raw = reply->readAll();
		const auto err = reply->error();
		const auto errStr = reply->errorString();
		reply->deleteLater();
		nam->deleteLater();

		if (err != QNetworkReply::NoError) {
			const auto detail = raw.isEmpty() ? errStr : QString::fromUtf8(raw.left(300));
			callback(QString(), detail);
			return;
		}
		const auto doc = QJsonDocument::fromJson(raw);
		const auto root = doc.object();
		QString text;
		if (isGemini) {
			const auto cands = root.value(u"candidates"_q).toArray();
			if (!cands.isEmpty()) {
				const auto parts = cands.first().toObject()
					.value(u"content"_q).toObject()
					.value(u"parts"_q).toArray();
				for (const auto &p : parts) {
					text += p.toObject().value(u"text"_q).toString();
				}
			}
		} else {
			const auto choices = root.value(u"choices"_q).toArray();
			if (!choices.isEmpty()) {
				text = choices.first().toObject()
					.value(u"message"_q).toObject()
					.value(u"content"_q).toString();
			}
		}
		text = text.trimmed();
		if (text.isEmpty()) {
			callback(QString(), Tr(u"Empty AI response"_q, u"Пустой ответ от AI"_q));
		} else {
			callback(text, QString());
		}
	});
}

void ShowAiSettingsBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"HelixGram AI Provider"_q,
			u"Настройка AI-провайдера HelixGram"_q)));

		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(Tr(
				u"Works with OpenAI, DeepSeek, OpenRouter, Groq, local Ollama (http://localhost:11434/v1/chat/completions) or Google Gemini."_q,
				u"Поддерживает OpenAI, DeepSeek, OpenRouter, Groq, локальный Ollama (http://localhost:11434/v1/chat/completions) и Google Gemini."_q)),
			st::boxLabel));

		const auto urlField = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr(u"API Endpoint URL"_q, u"URL эндпоинта API"_q)),
			Config::AiApiUrl()));
		const auto modelField = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr(u"Model name (e.g. gpt-4o-mini)"_q, u"Модель (например gpt-4o-mini)"_q)),
			Config::AiModel()));
		const auto keyField = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(Tr(u"API Key (optional for local Ollama)"_q, u"API-ключ (необязательно для Ollama)"_q)),
			Config::AiApiKey()));

		box->addButton(rpl::single(Tr(u"Save"_q, u"Сохранить"_q)), [=] {
			Config::Instance().update([&](ConfigData &d) {
				d.aiApiUrl = urlField->getLastText().trimmed();
				d.aiModel = modelField->getLastText().trimmed();
				d.aiApiKey = keyField->getLastText().trimmed();
			});
			controller->showToast(Tr(u"AI settings saved"_q, u"Настройки AI сохранены"_q));
			box->closeBox();
		});
		box->addButton(rpl::single(Tr(u"Cancel"_q, u"Отмена"_q)), [=] {
			box->closeBox();
		});
	}));
}

void ShowAiSummaryBox(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer,
		std::vector<FullMsgId> selectedIds) {
	const auto transcript = ExtractTextTranscript(controller, peer, selectedIds, 80);
	if (transcript.trimmed().isEmpty()) {
		controller->showToast(Tr(
			u"No loaded text messages to summarize."_q,
			u"Нет загруженных текстовых сообщений для выжимки."_q));
		return;
	}
	const auto weakCtrl = base::make_weak(controller);

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"AI Chat Summary — "_q,
			u"AI-выжимка — "_q) + peer->name()));

		const auto resultLabel = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(Tr(u"Analyzing messages..."_q, u"Анализирую сообщения..."_q)),
			st::boxLabel));
		resultLabel->setSelectable(true);

		const auto jumpsContainer = box->addRow(
			object_ptr<Ui::VerticalLayout>(box),
			style::margins());

		const auto summaryText = box->lifetime().make_state<QString>();
		const auto weakBox = base::make_weak(box);

		const auto sysPrompt = IsRussianUi()
			? u"Ты ассистент Telegram. Сделай краткую структурированную выжимку переписки на русском (3-7 пунктов). Ссылайся на ключевые сообщения в точном формате [#id]."_q
			: u"You are a Telegram assistant. Provide a concise bulleted summary (3-7 bullets). Reference key messages using exact [#id] tags."_q;

		CompleteAiAsync(sysPrompt, transcript, [=](QString result, QString error) {
			const auto strongBox = weakBox.get();
			if (!strongBox) {
				return;
			}
			if (!error.isEmpty()) {
				resultLabel->setText(Tr(u"AI Error: "_q, u"Ошибка AI: "_q) + error);
				return;
			}
			*summaryText = result;
			resultLabel->setText(result);

			// Parse [#id] references and render one-click jump buttons.
			static const QRegularExpression idRe(u"\\[#(\\d+)\\]"_q);
			std::set<qint64> ids;
			auto it = idRe.globalMatch(result);
			while (it.hasNext() && ids.size() < 12) {
				ids.insert(it.next().captured(1).toLongLong());
			}
			if (!ids.empty()) {
				Ui::AddSkip(jumpsContainer);
				Ui::AddSubsectionTitle(
					jumpsContainer,
					rpl::single(Tr(u"Jump to referenced messages"_q, u"Перейти к упомянутым сообщениям"_q)));
				for (const auto msgId : ids) {
					const auto btn = Settings::AddButtonWithLabel(
						jumpsContainer,
						rpl::single(Tr(u"Open message"_q, u"Открыть сообщение"_q)),
						rpl::single(u"#"_q + QString::number(msgId)),
						st::settingsButtonNoIcon);
					btn->setClickedCallback([=] {
						if (const auto s = weakCtrl.get()) {
							s->showPeerHistory(
								peer,
								Window::SectionShow::Way::Forward,
								MsgId(msgId));
						}
						if (const auto b = weakBox.get()) {
							b->closeBox();
						}
					});
				}
			}
		});

		box->addLeftButton(rpl::single(Tr(u"Copy"_q, u"Копировать"_q)), [=] {
			if (!summaryText->isEmpty()) {
				QGuiApplication::clipboard()->setText(*summaryText);
				if (const auto s = weakCtrl.get()) {
					s->showToast(Tr(u"Summary copied"_q, u"Выжимка скопирована"_q));
				}
			}
		});
		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

void ShowAiComposeBox(
		not_null<Window::SessionController*> controller,
		const QString &initialText,
		Fn<void(const QString &)> applyText) {
	if (initialText.trimmed().isEmpty()) {
		controller->showToast(Tr(
			u"Type some text in the input field first."_q,
			u"Сначала введите текст в поле сообщения."_q));
		return;
	}
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"HelixGram AI Compose"_q,
			u"AI-редактор текста HelixGram"_q)));

		const auto preview = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			Ui::InputField::Mode::MultiLine,
			rpl::single(Tr(u"Result preview"_q, u"Предпросмотр результата"_q))));
		preview->setText(initialText);

		const auto status = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(Tr(u"Pick a rewrite mode below:"_q, u"Выберите режим обработки:"_q)),
			st::boxLabel));

		const auto weakBox = base::make_weak(box);
		struct Mode {
			QString titleEn;
			QString titleRu;
			QString prompt;
		};
		const std::vector<Mode> modes = {
			{ u"Fix grammar & typos"_q, u"Исправить ошибки и пунктуацию"_q,
			  u"Fix spelling, grammar and punctuation without changing meaning or language. Output only the corrected text."_q },
			{ u"Formal / Business"_q, u"Деловой стиль"_q,
			  u"Rewrite the message in a polite, concise professional tone in the same language. Output only the rewritten text."_q },
			{ u"Friendly / Casual"_q, u"Дружелюбный стиль"_q,
			  u"Rewrite the message in a warm, natural friendly tone in the same language. Output only the rewritten text."_q },
			{ u"Make shorter"_q, u"Сделать короче"_q,
			  u"Shorten this message while preserving all key points in the same language. Output only the shortened text."_q },
			{ u"Expand with details"_q, u"Раскрыть подробнее"_q,
			  u"Expand this message clearly and politely in the same language. Output only the expanded text."_q },
			{ u"Translate (RU ↔ EN)"_q, u"Перевести (RU ↔ EN)"_q,
			  u"If the text is in Russian translate it to natural English; otherwise translate it to natural Russian. Output only the translation."_q },
		};

		for (const auto &m : modes) {
			const auto btn = Settings::AddButtonWithIcon(
				box->verticalLayout(),
				rpl::single(Tr(m.titleEn, m.titleRu)),
				st::settingsButtonNoIcon);
			btn->setClickedCallback([=, prompt = m.prompt] {
				status->setText(Tr(u"Processing..."_q, u"Обрабатываю..."_q));
				CompleteAiAsync(prompt, preview->getLastText(), [=](QString res, QString err) {
					if (!weakBox.get()) {
						return;
					}
					if (!err.isEmpty()) {
						status->setText(Tr(u"Error: "_q, u"Ошибка: "_q) + err);
					} else {
						preview->setText(res);
						status->setText(Tr(u"Done! Review and click Apply."_q, u"Готово! Проверьте и нажмите «Применить»."_q));
					}
				});
			});
		}

		box->addButton(rpl::single(Tr(u"Apply"_q, u"Применить"_q)), [=] {
			if (applyText) {
				applyText(preview->getLastText());
			}
			box->closeBox();
		});
		box->addButton(rpl::single(Tr(u"Cancel"_q, u"Отмена"_q)), [=] {
			box->closeBox();
		});
	}));
}

} // namespace Helix
