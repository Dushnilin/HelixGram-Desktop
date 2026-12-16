// HelixGram Desktop — built-in GitHub Releases Auto-Updater implementation.
#include "helix/helix_updater.h"

#include "core/file_utilities.h"
#include "helix/helix_config.h"
#include "helix/helix_version.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "window/window_session_controller.h"

#include "styles/style_layers.h"
#include "styles/style_settings.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>
#include <QtCore/QUrl>
#include <QtGui/QDesktopServices>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace Helix {
namespace {

constexpr auto kAutoCheckIntervalMs = qint64(6) * 60 * 60 * 1000;
constexpr auto kRemindLaterMs = qint64(24) * 60 * 60 * 1000;

QString PlatformAssetSuffix() {
#if defined(Q_OS_WIN)
	return u"win64-portable.zip"_q;
#elif defined(Q_OS_MAC)
	return u"macos-arm64.zip"_q;
#else
	return u"linux-x64.tar.xz"_q;
#endif
}

QString FormatBytes(qint64 bytes) {
	if (bytes <= 0) {
		return u"0 B"_q;
	}
	if (bytes < 1024 * 1024) {
		return QString::number(bytes / 1024.0, 'f', 1) + u" KB"_q;
	}
	return QString::number(bytes / (1024.0 * 1024.0), 'f', 1) + u" MB"_q;
}

QString CleanChangelog(const QString &raw) {
	auto text = raw.trimmed();
	const auto shaIdx = text.indexOf(u"### SHA-256"_q);
	if (shaIdx > 0) {
		text = text.left(shaIdx).trimmed();
	}
	text.replace(u"\r\n"_q, u"\n"_q);
	text.replace(u"**"_q, QString());
	text.replace(u"`"_q, QString());
	return text;
}

std::optional<GitHubReleaseInfo> ParseReleaseObject(const QJsonObject &obj) {
	if (obj.isEmpty() || obj.value(u"draft"_q).toBool(false)) {
		return std::nullopt;
	}
	const auto assets = obj.value(u"assets"_q).toArray();
	if (assets.isEmpty()) {
		return std::nullopt;
	}
	const auto suffix = PlatformAssetSuffix();
	QJsonObject chosen;
	QString checksumsUrl;
	for (const auto &v : assets) {
		const auto a = v.toObject();
		const auto name = a.value(u"name"_q).toString();
		const auto url = a.value(u"browser_download_url"_q).toString();
		if (name.isEmpty() || url.isEmpty()) {
			continue;
		}
		if (name.compare(u"SHA256SUMS.txt"_q, Qt::CaseInsensitive) == 0) {
			checksumsUrl = url;
		} else if (name.endsWith(suffix, Qt::CaseInsensitive)) {
			chosen = a;
		}
	}
	if (chosen.isEmpty()) {
		return std::nullopt;
	}
	GitHubReleaseInfo info;
	info.tagName = obj.value(u"tag_name"_q).toString().trimmed();
	info.title = obj.value(u"name"_q).toString(info.tagName).trimmed();
	info.changelog = CleanChangelog(obj.value(u"body"_q).toString());
	info.htmlUrl = obj.value(u"html_url"_q).toString(
		QString(u"https://github.com/%1/%2/releases"_q)
			.arg(QString::fromLatin1(kRepoOwner), QString::fromLatin1(kRepoName)));
	info.prerelease = obj.value(u"prerelease"_q).toBool(false);
	info.assetName = chosen.value(u"name"_q).toString();
	info.assetUrl = chosen.value(u"browser_download_url"_q).toString();
	info.assetSize = static_cast<qint64>(chosen.value(u"size"_q).toDouble(0));
	info.checksumsUrl = checksumsUrl;
	const auto digest = chosen.value(u"digest"_q).toString();
	if (digest.startsWith(u"sha256:"_q, Qt::CaseInsensitive)) {
		const auto hex = digest.mid(7).trimmed().toLower();
		if (hex.size() == 64) {
			info.expectedSha256 = hex;
		}
	}
	return info;
}

QNetworkRequest MakeGitHubRequest(const QString &url, const QString &etag, bool isApi) {
	QNetworkRequest req((QUrl(url)));
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	req.setHeader(QNetworkRequest::UserAgentHeader,
		QString(u"HelixGram-Desktop/%1"_q).arg(QString::fromLatin1(kVersionStr)));
	if (isApi) {
		req.setRawHeader("Accept", "application/vnd.github+json");
		req.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
		if (!etag.isEmpty()) {
			req.setRawHeader("If-None-Match", etag.toUtf8());
		}
	}
	return req;
}

QString ParseSha256FromSums(const QByteArray &content, const QString &fileName) {
	const auto lines = QString::fromUtf8(content).split('\n');
	for (const auto &line : lines) {
		const auto parts = line.trimmed().split(
			QRegularExpression(u"\\s+"_q),
			Qt::SkipEmptyParts);
		if (parts.size() >= 2) {
			auto fname = parts.last();
			fname.remove('*');
			if (fname == fileName && parts.first().size() == 64) {
				return parts.first().toLower();
			}
		}
	}
	return QString();
}

} // namespace

GitHubUpdater &GitHubUpdater::Instance() {
	static GitHubUpdater instance;
	return instance;
}

bool GitHubUpdater::IsVersionNewer(
		const QString &remoteTag,
		const QString &localVersion) {
	static const QRegularExpression re(u"\\d+"_q);
	auto extract = [&](const QString &s) {
		std::vector<int> out;
		auto it = re.globalMatch(s);
		while (it.hasNext() && out.size() < 6) {
			out.push_back(it.next().captured(0).toInt());
		}
		return out;
	};
	const auto r = extract(remoteTag);
	const auto l = extract(localVersion);
	const auto n = std::max(r.size(), l.size());
	for (size_t i = 0; i < n; ++i) {
		const int rv = (i < r.size()) ? r[i] : 0;
		const int lv = (i < l.size()) ? l[i] : 0;
		if (rv != lv) {
			return rv > lv;
		}
	}
	return false;
}

void GitHubUpdater::checkForUpdates(
		Window::SessionController *controller,
		bool force) {
	if (!controller) {
		return;
	}
	const auto snap = Config::Instance().snapshot();
	const auto channel = static_cast<UpdateChannel>(snap.updateChannel);
	if (!force && channel == UpdateChannel::Off) {
		return;
	}
	const auto nowMs = QDateTime::currentMSecsSinceEpoch();
	if (!force && std::abs(nowMs - snap.lastUpdateCheckMs) < kAutoCheckIntervalMs) {
		return;
	}
	if (_checking) {
		return;
	}
	_checking = true;

	const auto includeBeta = (channel == UpdateChannel::Beta);
	const auto apiUrl = includeBeta
		? QString(u"https://api.github.com/repos/%1/%2/releases?per_page=10"_q)
			.arg(QString::fromLatin1(kRepoOwner), QString::fromLatin1(kRepoName))
		: QString(u"https://api.github.com/repos/%1/%2/releases/latest"_q)
			.arg(QString::fromLatin1(kRepoOwner), QString::fromLatin1(kRepoName));

	const auto cachedEtag = includeBeta ? snap.cachedEtagBeta : snap.cachedEtagRelease;
	const auto cachedJson = includeBeta ? snap.cachedJsonBeta : snap.cachedJsonRelease;

	const auto weakController = base::make_weak(controller);
	auto *nam = new QNetworkAccessManager();
	auto *reply = nam->get(MakeGitHubRequest(apiUrl, cachedEtag, true));
	QObject::connect(reply, &QNetworkReply::finished, [=, this] {
		_checking = false;
		const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const auto etag = QString::fromUtf8(reply->rawHeader("ETag"));
		QByteArray payload;
		QString errorStr;

		if (status == 304 && !cachedJson.isEmpty()) {
			payload = cachedJson.toUtf8();
		} else if (status == 403 && !cachedJson.isEmpty()) {
			payload = cachedJson.toUtf8();
		} else if (reply->error() == QNetworkReply::NoError && status >= 200 && status < 300) {
			payload = reply->readAll();
			const auto payloadStr = QString::fromUtf8(payload);
			Config::Instance().update([&](ConfigData &d) {
				d.lastUpdateCheckMs = QDateTime::currentMSecsSinceEpoch();
				if (includeBeta) {
					d.cachedEtagBeta = etag;
					d.cachedJsonBeta = payloadStr;
				} else {
					d.cachedEtagRelease = etag;
					d.cachedJsonRelease = payloadStr;
				}
			});
		} else if (status == 404) {
			// No releases published yet.
		} else {
			errorStr = reply->errorString();
		}
		reply->deleteLater();
		nam->deleteLater();

		const auto strong = weakController.get();
		if (!strong) {
			return;
		}

		std::optional<GitHubReleaseInfo> release;
		if (!payload.isEmpty()) {
			const auto doc = QJsonDocument::fromJson(payload);
			if (doc.isObject()) {
				release = ParseReleaseObject(doc.object());
			} else if (doc.isArray()) {
				for (const auto &v : doc.array()) {
					if (auto parsed = ParseReleaseObject(v.toObject())) {
						if (includeBeta || !parsed->prerelease) {
							release = std::move(parsed);
							break;
						}
					}
				}
			}
		}

		if (release && IsVersionNewer(release->tagName, QString::fromLatin1(kVersionStr))) {
			const auto cur = Config::Instance().snapshot();
			if (!force
				&& cur.dismissedUpdateTag == release->tagName
				&& std::abs(QDateTime::currentMSecsSinceEpoch() - cur.dismissedUpdateTimeMs) < kRemindLaterMs) {
				return;
			}
			ShowUpdateDialog(strong, *release);
			return;
		}

		if (force) {
			if (!errorStr.isEmpty()) {
				strong->showToast(Tr(
					u"Update check failed: "_q,
					u"Ошибка проверки обновлений: "_q) + errorStr);
			} else {
				strong->showToast(Tr(
					u"HelixGram Desktop is up to date (v"_q,
					u"У вас последняя версия HelixGram Desktop (v"_q)
					+ QString::fromLatin1(kVersionStr) + u")"_q);
			}
		}
	});
}

void ShowUpdateDialog(
		not_null<Window::SessionController*> controller,
		const GitHubReleaseInfo &info) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"HelixGram Desktop Update"_q,
			u"Обновление HelixGram Desktop"_q)));

		const auto meta = QString(u"%1 • %2%3"_q).arg(
			info.tagName,
			FormatBytes(info.assetSize),
			info.prerelease ? u" • Beta"_q : QString());
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(meta),
			st::boxLabel));

		Ui::AddSkip(box->verticalLayout());
		const auto notes = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(info.changelog.isEmpty()
				? Tr(u"New improvements and fixes."_q, u"Новые исправления и улучшения."_q)
				: info.changelog),
			st::boxLabel));
		notes->setSelectable(true);

		Ui::AddSkip(box->verticalLayout());
		const auto statusLabel = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			rpl::single(QString()),
			st::boxLabel));

		struct State {
			QNetworkAccessManager *nam = nullptr;
			QNetworkReply *reply = nullptr;
			QString downloadedPath;
			bool downloading = false;
		};
		const auto state = box->lifetime().make_state<State>();
		box->lifetime().add([=] {
			if (state->reply) {
				state->reply->abort();
				state->reply->deleteLater();
				state->reply = nullptr;
			}
			if (state->nam) {
				state->nam->deleteLater();
				state->nam = nullptr;
			}
		});

		auto startDownload = [=](const QString &expectedSha) {
			const auto dlDir = QStandardPaths::writableLocation(
				QStandardPaths::DownloadLocation);
			const auto dir = dlDir.isEmpty() ? Config::DataDir() : dlDir;
			QDir().mkpath(dir);
			const auto targetPath = QDir(dir).filePath(info.assetName);
			const auto partPath = targetPath + u".part"_q;

			auto *file = new QFile(partPath);
			if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				delete file;
				state->downloading = false;
				statusLabel->setText(Tr(u"Cannot write download file."_q, u"Не удалось создать файл."_q));
				return;
			}

			auto *hasher = new QCryptographicHash(QCryptographicHash::Sha256);
			auto *reply = state->nam->get(MakeGitHubRequest(info.assetUrl, QString(), false));
			state->reply = reply;

			QObject::connect(reply, &QNetworkReply::readyRead, [=] {
				const auto chunk = reply->readAll();
				if (!chunk.isEmpty()) {
					file->write(chunk);
					hasher->addData(chunk);
				}
			});
			QObject::connect(reply, &QNetworkReply::downloadProgress, [=](qint64 rec, qint64 tot) {
				const auto total = (tot > 0) ? tot : info.assetSize;
				const auto pct = (total > 0) ? int((rec * 100) / total) : 0;
				statusLabel->setText(Tr(
					u"Downloading: %1% (%2 / %3)"_q,
					u"Загрузка: %1% (%2 / %3)"_q)
					.arg(pct)
					.arg(FormatBytes(rec), FormatBytes(total)));
			});
			QObject::connect(reply, &QNetworkReply::finished, [=] {
				state->downloading = false;
				state->reply = nullptr;
				const auto rem = reply->readAll();
				if (!rem.isEmpty()) {
					file->write(rem);
					hasher->addData(rem);
				}
				file->flush();
				file->close();
				const auto ok = (reply->error() == QNetworkReply::NoError);
				const auto err = reply->errorString();
				const auto actualSha = QString::fromLatin1(hasher->result().toHex()).toLower();
				delete hasher;
				delete file;
				reply->deleteLater();

				if (!ok) {
					QFile::remove(partPath);
					statusLabel->setText(Tr(u"Download failed: "_q, u"Ошибка загрузки: "_q) + err);
					return;
				}
				if (!expectedSha.isEmpty() && actualSha != expectedSha.toLower()) {
					QFile::remove(partPath);
					statusLabel->setText(Tr(
						u"SHA-256 verification failed! File removed."_q,
						u"Ошибка проверки SHA-256! Файл удалён."_q));
					return;
				}
				QFile::remove(targetPath);
				QFile::rename(partPath, targetPath);
				state->downloadedPath = targetPath;
				statusLabel->setText(Tr(
					u"Verified (SHA-256) and saved to: "_q,
					u"Проверено (SHA-256) и сохранено в: "_q) + targetPath);
				QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(targetPath).absolutePath()));
			});
		};

		box->addButton(rpl::single(Tr(u"Download & Verify"_q, u"Скачать и проверить"_q)), [=] {
			if (!state->downloadedPath.isEmpty()) {
				QDesktopServices::openUrl(
					QUrl::fromLocalFile(QFileInfo(state->downloadedPath).absolutePath()));
				return;
			}
			if (state->downloading) {
				return;
			}
			state->downloading = true;
			if (!state->nam) {
				state->nam = new QNetworkAccessManager();
			}
			statusLabel->setText(Tr(u"Starting download..."_q, u"Начинаю загрузку..."_q));
			if (!info.expectedSha256.isEmpty() || info.checksumsUrl.isEmpty()) {
				startDownload(info.expectedSha256);
				return;
			}
			auto *sumReply = state->nam->get(MakeGitHubRequest(info.checksumsUrl, QString(), false));
			QObject::connect(sumReply, &QNetworkReply::finished, [=] {
				QString expected;
				if (sumReply->error() == QNetworkReply::NoError) {
					expected = ParseSha256FromSums(sumReply->readAll(), info.assetName);
				}
				sumReply->deleteLater();
				startDownload(expected);
			});
		});

		box->addLeftButton(rpl::single(Tr(u"Open GitHub"_q, u"Открыть GitHub"_q)), [=] {
			File::OpenUrl(info.htmlUrl);
		});

		box->addButton(rpl::single(Tr(u"Later"_q, u"Позже"_q)), [=] {
			Config::Instance().update([&](ConfigData &d) {
				d.dismissedUpdateTag = info.tagName;
				d.dismissedUpdateTimeMs = QDateTime::currentMSecsSinceEpoch();
			});
			box->closeBox();
		});
	}));
}

} // namespace Helix
