// HelixGram Desktop — native GitHub Releases Auto-Updater implementation.
#include "helix/helix_updater.h"

#include "core/application.h"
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

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QUrl>
#include <QtGui/QDesktopServices>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <rpl/variable.h>

#include <algorithm>

#if defined(Q_OS_WIN)
#include <windows.h>
#include <shellapi.h>
#endif // Q_OS_WIN

namespace Helix {
namespace {

constexpr auto kAutoCheckIntervalMs = qint64(6) * 60 * 60 * 1000;

QString PlatformAssetSuffix() {
#if defined(Q_OS_WIN)
	return u"win64-portable.zip"_q;
#elif defined(Q_OS_MAC)
	return u"macos-arm64.zip"_q;
#else
	return u"linux-x64.tar.xz"_q;
#endif
}

QString UpdatesDirPath() {
	const auto dir = QDir(Config::DataDir()).filePath(u"updates"_q);
	[[maybe_unused]] const auto made = QDir().mkpath(dir);
	return dir;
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

std::optional<GitHubReleaseInfo> ParseReleasePayload(
		const QByteArray &payload,
		bool includeBeta) {
	if (payload.isEmpty()) {
		return std::nullopt;
	}
	const auto doc = QJsonDocument::fromJson(payload);
	if (doc.isObject()) {
		auto parsed = ParseReleaseObject(doc.object());
		if (parsed && (includeBeta || !parsed->prerelease)) {
			return parsed;
		}
	} else if (doc.isArray()) {
		for (const auto &v : doc.array()) {
			if (auto parsed = ParseReleaseObject(v.toObject())) {
				if (includeBeta || !parsed->prerelease) {
					return parsed;
				}
			}
		}
	}
	return std::nullopt;
}

QNetworkRequest MakeGitHubRequest(const QString &url, const QString &etag, bool isApi) {
	QNetworkRequest req((QUrl(url)));
	req.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::NoLessSafeRedirectPolicy);
	req.setHeader(
		QNetworkRequest::UserAgentHeader,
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

QString ComputeFileSha256(const QString &filePath) {
	QFile f(filePath);
	if (!f.open(QIODevice::ReadOnly)) {
		return QString();
	}
	QCryptographicHash hasher(QCryptographicHash::Sha256);
	if (!hasher.addData(&f)) {
		return QString();
	}
	return QString::fromLatin1(hasher.result().toHex()).toLower();
}

#if defined(Q_OS_WIN)
bool CanWriteDirectory(const QString &dirPath) {
	const auto probe = QDir(dirPath).filePath(
		QString(u".helix_upd_probe_%1"_q).arg(QCoreApplication::applicationPid()));
	QFile f(probe);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		return false;
	}
	f.close();
	QFile::remove(probe);
	return true;
}

QString QuoteWinArg(const QString &arg) {
	auto out = arg;
	out.replace('"', u"\\\""_q);
	return u"\""_q + out + u"\""_q;
}
#endif // Q_OS_WIN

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

void GitHubUpdater::setState(UpdateState state) {
	_state = state;
	_stateChanged.fire({});
}

void GitHubUpdater::cleanupDownloadResources() {
	if (_dlReply) {
		_dlReply->disconnect();
		_dlReply->abort();
		_dlReply->deleteLater();
		_dlReply = nullptr;
	}
	if (_dlFile) {
		_dlFile->close();
		delete _dlFile;
		_dlFile = nullptr;
	}
	if (_dlHasher) {
		delete _dlHasher;
		_dlHasher = nullptr;
	}
	if (_dlNam) {
		_dlNam->deleteLater();
		_dlNam = nullptr;
	}
}

void GitHubUpdater::cleanupOldArchives(const QString &dir, const QString &keepFileName) {
	const QDir d(dir);
	const auto entries = d.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
	for (const auto &fi : entries) {
		if (fi.fileName() != keepFileName) {
			QFile::remove(fi.absoluteFilePath());
		}
	}
}

bool GitHubUpdater::tryUseCachedArchive(
		const GitHubReleaseInfo &info,
		const QString &expectedSha) {
	const auto targetPath = QDir(UpdatesDirPath()).filePath(info.assetName);
	const QFileInfo fi(targetPath);
	if (!fi.exists() || !fi.isFile() || fi.size() <= 0) {
		return false;
	}
	if (info.assetSize > 0 && fi.size() != info.assetSize) {
		return false;
	}
	if (!expectedSha.isEmpty()) {
		const auto actualSha = ComputeFileSha256(targetPath);
		if (actualSha != expectedSha.toLower()) {
			QFile::remove(targetPath);
			return false;
		}
	}
	_readyArchivePath = targetPath;
	_readyTag = info.tagName;
	_downloadedBytes = fi.size();
	_totalBytes = fi.size();
	_downloadPercent = 100;
	_lastError.clear();
	setState(UpdateState::Ready);
	return true;
}

void GitHubUpdater::restoreCachedRelease(bool includeBeta, bool allowAutoDownload) {
	const auto snap = Config::Instance().snapshot();
	const auto cachedJson = includeBeta ? snap.cachedJsonBeta : snap.cachedJsonRelease;
	const auto parsed = ParseReleasePayload(cachedJson.toUtf8(), includeBeta);
	if (!parsed || !IsVersionNewer(parsed->tagName, QString::fromLatin1(kVersionStr))) {
		return;
	}
	_latest = *parsed;
	if (_state == UpdateState::Downloading || _state == UpdateState::Verifying) {
		return;
	}
	if (tryUseCachedArchive(*parsed, parsed->expectedSha256)) {
		return;
	}
	setState(UpdateState::Available);
	if (allowAutoDownload) {
		startBackgroundDownload(nullptr);
	}
}

void GitHubUpdater::checkForUpdates(
		Window::SessionController *controller,
		bool force) {
	const auto snap = Config::Instance().snapshot();
	const auto channel = static_cast<UpdateChannel>(snap.updateChannel);
	const auto includeBeta = (channel == UpdateChannel::Beta);

	if (!force && channel == UpdateChannel::Off) {
		return;
	}
	if (_state == UpdateState::Checking) {
		return;
	}
	if (_state == UpdateState::Downloading || _state == UpdateState::Verifying) {
		if (force && controller && _latest) {
			ShowUpdateDialog(controller, *_latest);
		}
		return;
	}
	if (_state == UpdateState::Ready && _latest && QFileInfo::exists(_readyArchivePath)) {
		if (force && controller) {
			ShowUpdateDialog(controller, *_latest);
		}
		return;
	}

	const auto nowMs = QDateTime::currentMSecsSinceEpoch();
	if (!force && std::abs(nowMs - snap.lastUpdateCheckMs) < kAutoCheckIntervalMs) {
		restoreCachedRelease(includeBeta, channel != UpdateChannel::Off);
		return;
	}

	_lastError.clear();
	setState(UpdateState::Checking);

	const auto apiUrl = includeBeta
		? QString(u"https://api.github.com/repos/%1/%2/releases?per_page=10"_q)
			.arg(QString::fromLatin1(kRepoOwner), QString::fromLatin1(kRepoName))
		: QString(u"https://api.github.com/repos/%1/%2/releases/latest"_q)
			.arg(QString::fromLatin1(kRepoOwner), QString::fromLatin1(kRepoName));

	const auto cachedEtag = includeBeta ? snap.cachedEtagBeta : snap.cachedEtagRelease;
	const auto cachedJson = includeBeta ? snap.cachedJsonBeta : snap.cachedJsonRelease;

	const auto weakController = controller
		? base::make_weak(controller)
		: base::weak_ptr<Window::SessionController>();
	auto *nam = new QNetworkAccessManager();
	auto *reply = nam->get(MakeGitHubRequest(apiUrl, cachedEtag, true));
	QObject::connect(reply, &QNetworkReply::finished, [=, this] {
		const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const auto etag = QString::fromUtf8(reply->rawHeader("ETag"));
		QByteArray payload;
		QString errorStr;

		if (status == 304 && !cachedJson.isEmpty()) {
			payload = cachedJson.toUtf8();
			Config::Instance().update([](ConfigData &d) {
				d.lastUpdateCheckMs = QDateTime::currentMSecsSinceEpoch();
			});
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

		const auto release = ParseReleasePayload(payload, includeBeta);
		const auto strong = weakController.get();

		if (release && IsVersionNewer(release->tagName, QString::fromLatin1(kVersionStr))) {
			_latest = *release;
			if (_readyTag != release->tagName) {
				_readyArchivePath.clear();
				_readyTag.clear();
			}
			if (tryUseCachedArchive(*release, release->expectedSha256)) {
				if (force && strong) {
					ShowUpdateDialog(strong, *release);
				}
				return;
			}
			setState(UpdateState::Available);
			if (Config::GetUpdateChannel() != UpdateChannel::Off) {
				startBackgroundDownload(strong);
			}
			if (force && strong) {
				ShowUpdateDialog(strong, *release);
			}
			return;
		}

		if (!errorStr.isEmpty()) {
			_lastError = errorStr;
			setState(UpdateState::Failed);
			if (force && strong) {
				strong->showToast(Tr(
					u"Update check failed: "_q,
					u"Ошибка проверки обновлений: "_q) + errorStr);
			}
		} else {
			_latest = std::nullopt;
			_readyArchivePath.clear();
			_readyTag.clear();
			setState(UpdateState::Idle);
			if (force && strong) {
				strong->showToast(Tr(
					u"HelixGram Desktop is up to date (v"_q,
					u"У вас последняя версия HelixGram Desktop (v"_q)
					+ QString::fromLatin1(kVersionStr) + u")"_q);
			}
		}
	});
}

void GitHubUpdater::startBackgroundDownload(Window::SessionController *controller) {
	Q_UNUSED(controller);
	if (!_latest) {
		return;
	}
	if (_state == UpdateState::Downloading || _state == UpdateState::Verifying) {
		return;
	}
	const auto info = *_latest;
	if (_state == UpdateState::Ready
		&& _readyTag == info.tagName
		&& QFileInfo::exists(_readyArchivePath)) {
		return;
	}

	cleanupDownloadResources();
	_downloadedBytes = 0;
	_totalBytes = info.assetSize;
	_downloadPercent = 0;
	_lastError.clear();
	setState(UpdateState::Downloading);

	_dlNam = new QNetworkAccessManager();
	if (!info.expectedSha256.isEmpty() || info.checksumsUrl.isEmpty()) {
		beginDownloadWithSha(info, info.expectedSha256);
		return;
	}

	auto *sumReply = _dlNam->get(MakeGitHubRequest(info.checksumsUrl, QString(), false));
	_dlReply = sumReply;
	QObject::connect(sumReply, &QNetworkReply::finished, [this, info, sumReply] {
		if (_dlReply != sumReply) {
			sumReply->deleteLater();
			return;
		}
		_dlReply = nullptr;
		QString expected;
		if (sumReply->error() == QNetworkReply::NoError) {
			expected = ParseSha256FromSums(sumReply->readAll(), info.assetName);
		}
		sumReply->deleteLater();
		if (_state != UpdateState::Downloading) {
			return;
		}
		beginDownloadWithSha(info, expected);
	});
}

void GitHubUpdater::beginDownloadWithSha(
		const GitHubReleaseInfo &info,
		const QString &expectedSha) {
	if (tryUseCachedArchive(info, expectedSha)) {
		cleanupDownloadResources();
		return;
	}

	const auto dir = UpdatesDirPath();
	cleanupOldArchives(dir, info.assetName);

	_dlTargetPath = QDir(dir).filePath(info.assetName);
	_dlPartPath = _dlTargetPath + u".part"_q;

	_dlFile = new QFile(_dlPartPath);
	if (!_dlFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		_lastError = Tr(u"Cannot create update file."_q, u"Не удалось создать файл обновления."_q);
		cleanupDownloadResources();
		setState(UpdateState::Failed);
		return;
	}
	_dlHasher = new QCryptographicHash(QCryptographicHash::Sha256);
	if (!_dlNam) {
		_dlNam = new QNetworkAccessManager();
	}

	auto *reply = _dlNam->get(MakeGitHubRequest(info.assetUrl, QString(), false));
	_dlReply = reply;

	QObject::connect(reply, &QNetworkReply::readyRead, [this, reply] {
		if (_dlReply != reply || !_dlFile || !_dlHasher) {
			return;
		}
		const auto chunk = reply->readAll();
		if (!chunk.isEmpty()) {
			[[maybe_unused]] const auto w = _dlFile->write(chunk);
			_dlHasher->addData(chunk);
		}
	});

	QObject::connect(reply, &QNetworkReply::downloadProgress, [this, info, reply](qint64 rec, qint64 tot) {
		if (_dlReply != reply) {
			return;
		}
		const auto total = (tot > 0) ? tot : info.assetSize;
		const auto pct = (total > 0) ? std::clamp(int((rec * 100) / total), 0, 100) : 0;
		const auto changed = (pct != _downloadPercent) || (rec - _downloadedBytes >= 512 * 1024);
		_downloadedBytes = rec;
		_totalBytes = total;
		_downloadPercent = pct;
		if (changed) {
			_stateChanged.fire({});
		}
	});

	QObject::connect(reply, &QNetworkReply::finished, [this, info, expectedSha, reply] {
		if (_dlReply != reply) {
			reply->deleteLater();
			return;
		}
		_dlReply = nullptr;

		if (_dlFile && _dlHasher) {
			const auto rem = reply->readAll();
			if (!rem.isEmpty()) {
				[[maybe_unused]] const auto w = _dlFile->write(rem);
				_dlHasher->addData(rem);
			}
			_dlFile->flush();
			_dlFile->close();
		}

		const auto ok = (reply->error() == QNetworkReply::NoError);
		const auto err = reply->errorString();
		const auto actualSha = _dlHasher
			? QString::fromLatin1(_dlHasher->result().toHex()).toLower()
			: QString();

		reply->deleteLater();
		delete _dlHasher;
		_dlHasher = nullptr;
		delete _dlFile;
		_dlFile = nullptr;
		if (_dlNam) {
			_dlNam->deleteLater();
			_dlNam = nullptr;
		}

		if (!ok) {
			QFile::remove(_dlPartPath);
			_lastError = err;
			setState(UpdateState::Failed);
			return;
		}

		setState(UpdateState::Verifying);
		if (!expectedSha.isEmpty() && actualSha != expectedSha.toLower()) {
			QFile::remove(_dlPartPath);
			_lastError = Tr(
				u"SHA-256 verification failed! Downloaded file removed."_q,
				u"Ошибка проверки SHA-256! Скачанный файл удалён."_q);
			setState(UpdateState::Failed);
			return;
		}

		QFile::remove(_dlTargetPath);
		if (!QFile::rename(_dlPartPath, _dlTargetPath)) {
			QFile::remove(_dlPartPath);
			_lastError = Tr(
				u"Cannot finalize update file."_q,
				u"Не удалось сохранить файл обновления."_q);
			setState(UpdateState::Failed);
			return;
		}

		_readyArchivePath = _dlTargetPath;
		_readyTag = info.tagName;
		_downloadedBytes = QFileInfo(_dlTargetPath).size();
		_totalBytes = _downloadedBytes;
		_downloadPercent = 100;
		_lastError.clear();
		setState(UpdateState::Ready);
	});
}

void GitHubUpdater::cancelDownload() {
	if (_state != UpdateState::Downloading && _state != UpdateState::Verifying) {
		return;
	}
	cleanupDownloadResources();
	if (!_dlPartPath.isEmpty()) {
		QFile::remove(_dlPartPath);
	}
	_downloadedBytes = 0;
	_downloadPercent = 0;
	setState(_latest ? UpdateState::Available : UpdateState::Idle);
}

bool GitHubUpdater::applyUpdateAndRestart(QString *errorOut) {
	auto setErr = [&](const QString &msg) {
		if (errorOut) {
			*errorOut = msg;
		}
	};
	if (_readyArchivePath.isEmpty() || !QFileInfo::exists(_readyArchivePath)) {
		setErr(Tr(u"Update archive not found."_q, u"Архив обновления не найден."_q));
		return false;
	}

	const auto pid = QCoreApplication::applicationPid();
	const auto exePath = QCoreApplication::applicationFilePath();
	const auto appDir = QCoreApplication::applicationDirPath();

#if defined(Q_OS_WIN)
	const auto scriptPath = QDir::toNativeSeparators(
		QDir(QDir::tempPath()).filePath(QString(u"helix_apply_update_%1.ps1"_q).arg(pid)));
	const QString script =
		u"param([int]$AppPid, [string]$ZipPath, [string]$AppDir, [string]$ExePath)\r\n"
		"$ErrorActionPreference = 'Stop'\r\n"
		"for ($i = 0; $i -lt 120; $i++) {\r\n"
		"  if (-not (Get-Process -Id $AppPid -ErrorAction SilentlyContinue)) { break }\r\n"
		"  Start-Sleep -Milliseconds 250\r\n"
		"}\r\n"
		"Start-Sleep -Milliseconds 400\r\n"
		"$stage = Join-Path $env:TEMP ('helix_stage_' + [guid]::NewGuid().ToString('N'))\r\n"
		"try {\r\n"
		"  Add-Type -AssemblyName System.IO.Compression.FileSystem\r\n"
		"  [System.IO.Compression.ZipFile]::ExtractToDirectory($ZipPath, $stage)\r\n"
		"  $newExe = Get-ChildItem -Path $stage -Recurse -Filter 'HelixGram.exe' | Select-Object -First 1\r\n"
		"  if (-not $newExe) { throw 'HelixGram.exe not found in archive' }\r\n"
		"  $srcDir = $newExe.DirectoryName\r\n"
		"  Copy-Item -Path (Join-Path $srcDir '*') -Destination $AppDir -Recurse -Force\r\n"
		"  Remove-Item -Path $ZipPath -Force -ErrorAction SilentlyContinue\r\n"
		"} finally {\r\n"
		"  Remove-Item -Path $stage -Recurse -Force -ErrorAction SilentlyContinue\r\n"
		"}\r\n"
		"Start-Process -FilePath $ExePath -WorkingDirectory $AppDir\r\n"
		"Remove-Item -Path $PSCommandPath -Force -ErrorAction SilentlyContinue\r\n"_q;

	QFile sf(scriptPath);
	if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		setErr(Tr(u"Cannot write updater script."_q, u"Не удалось создать скрипт обновления."_q));
		return false;
	}
	const QByteArray bom("\xEF\xBB\xBF", 3);
	const auto body = script.toUtf8();
	const auto written = sf.write(bom) + sf.write(body);
	sf.close();
	if (written != bom.size() + body.size()) {
		QFile::remove(scriptPath);
		setErr(Tr(u"Cannot write updater script."_q, u"Не удалось записать скрипт обновления."_q));
		return false;
	}

	const auto nativeZip = QDir::toNativeSeparators(_readyArchivePath);
	const auto nativeDir = QDir::toNativeSeparators(appDir);
	const auto nativeExe = QDir::toNativeSeparators(exePath);

	bool launched = false;
	if (CanWriteDirectory(appDir)) {
		launched = QProcess::startDetached(
			u"powershell.exe"_q,
			QStringList{
				u"-NoProfile"_q,
				u"-ExecutionPolicy"_q, u"Bypass"_q,
				u"-WindowStyle"_q, u"Hidden"_q,
				u"-File"_q, scriptPath,
				QString::number(pid),
				nativeZip,
				nativeDir,
				nativeExe,
			});
	} else {
		const auto params = QString(
			u"-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File %1 %2 %3 %4 %5"_q)
			.arg(
				QuoteWinArg(scriptPath),
				QString::number(pid),
				QuoteWinArg(nativeZip),
				QuoteWinArg(nativeDir),
				QuoteWinArg(nativeExe));
		const auto paramsW = params.toStdWString();
		const auto res = reinterpret_cast<intptr_t>(::ShellExecuteW(
			nullptr,
			L"runas",
			L"powershell.exe",
			paramsW.c_str(),
			nullptr,
			SW_HIDE));
		launched = (res > 32);
	}
	if (!launched) {
		QFile::remove(scriptPath);
		setErr(Tr(u"Failed to launch updater."_q, u"Не удалось запустить установщик обновления."_q));
		return false;
	}
	Core::Quit();
	return true;

#elif defined(Q_OS_MAC)
	QDir bundleDir(appDir);
	QString appBundle;
	for (int depth = 0; depth < 4; ++depth) {
		if (bundleDir.dirName().endsWith(u".app"_q, Qt::CaseInsensitive)) {
			appBundle = bundleDir.absolutePath();
			break;
		}
		if (!bundleDir.cdUp()) {
			break;
		}
	}
	if (appBundle.isEmpty()) {
		setErr(Tr(
			u"Cannot locate .app bundle for auto-replace."_q,
			u"Не удалось определить путь к .app-пакету."_q));
		return false;
	}
	const auto scriptPath = QDir(QDir::tempPath()).filePath(
		QString(u"helix_apply_update_%1.sh"_q).arg(pid));
	const QString script =
		u"#!/bin/sh\n"
		"set -eu\n"
		"APP_PID=\"$1\"\n"
		"ARCHIVE=\"$2\"\n"
		"APP_BUNDLE=\"$3\"\n"
		"i=0\n"
		"while kill -0 \"$APP_PID\" 2>/dev/null && [ \"$i\" -lt 120 ]; do\n"
		"  sleep 0.25\n"
		"  i=$((i + 1))\n"
		"done\n"
		"STAGE=\"$(mktemp -d \"${TMPDIR:-/tmp}/helix_stage.XXXXXX\")\"\n"
		"cleanup() { rm -rf \"$STAGE\"; }\n"
		"trap cleanup EXIT\n"
		"ditto -xk \"$ARCHIVE\" \"$STAGE\"\n"
		"NEW_APP=\"$(find \"$STAGE\" -maxdepth 2 -type d -name '*.app' | head -n 1)\"\n"
		"[ -n \"$NEW_APP\" ] || exit 1\n"
		"BACKUP=\"${APP_BUNDLE}.old\"\n"
		"rm -rf \"$BACKUP\"\n"
		"mv \"$APP_BUNDLE\" \"$BACKUP\"\n"
		"if mv \"$NEW_APP\" \"$APP_BUNDLE\"; then\n"
		"  rm -rf \"$BACKUP\"\n"
		"  rm -f \"$ARCHIVE\"\n"
		"  xattr -dr com.apple.quarantine \"$APP_BUNDLE\" 2>/dev/null || true\n"
		"else\n"
		"  mv \"$BACKUP\" \"$APP_BUNDLE\" || true\n"
		"  exit 1\n"
		"fi\n"
		"open -n \"$APP_BUNDLE\"\n"
		"rm -f \"$0\"\n"_q;

	QFile sf(scriptPath);
	if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		setErr(Tr(u"Cannot write updater script."_q, u"Не удалось создать скрипт обновления."_q));
		return false;
	}
	const auto body = script.toUtf8();
	const auto written = sf.write(body);
	sf.close();
	if (written != body.size()) {
		QFile::remove(scriptPath);
		setErr(Tr(u"Cannot write updater script."_q, u"Не удалось записать скрипт обновления."_q));
		return false;
	}
	[[maybe_unused]] const auto permOk = QFile::setPermissions(
		scriptPath,
		QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);

	if (!QProcess::startDetached(
			u"/bin/sh"_q,
			QStringList{ scriptPath, QString::number(pid), _readyArchivePath, appBundle })) {
		QFile::remove(scriptPath);
		setErr(Tr(u"Failed to launch updater."_q, u"Не удалось запустить установщик обновления."_q));
		return false;
	}
	Core::Quit();
	return true;

#else
	const auto scriptPath = QDir(QDir::tempPath()).filePath(
		QString(u"helix_apply_update_%1.sh"_q).arg(pid));
	const QString script =
		u"#!/bin/sh\n"
		"set -eu\n"
		"APP_PID=\"$1\"\n"
		"ARCHIVE=\"$2\"\n"
		"EXE_PATH=\"$3\"\n"
		"i=0\n"
		"while kill -0 \"$APP_PID\" 2>/dev/null && [ \"$i\" -lt 120 ]; do\n"
		"  sleep 0.25\n"
		"  i=$((i + 1))\n"
		"done\n"
		"STAGE=\"$(mktemp -d \"${TMPDIR:-/tmp}/helix_stage.XXXXXX\")\"\n"
		"cleanup() { rm -rf \"$STAGE\"; }\n"
		"trap cleanup EXIT\n"
		"tar -xJf \"$ARCHIVE\" -C \"$STAGE\"\n"
		"NEW_BIN=\"$(find \"$STAGE\" -maxdepth 3 -type f -name 'HelixGram' | head -n 1)\"\n"
		"[ -n \"$NEW_BIN\" ] || exit 1\n"
		"chmod +x \"$NEW_BIN\"\n"
		"cp -f \"$NEW_BIN\" \"${EXE_PATH}.new\"\n"
		"mv -f \"${EXE_PATH}.new\" \"$EXE_PATH\"\n"
		"rm -f \"$ARCHIVE\"\n"
		"nohup \"$EXE_PATH\" >/dev/null 2>&1 &\n"
		"rm -f \"$0\"\n"_q;

	QFile sf(scriptPath);
	if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		setErr(Tr(u"Cannot write updater script."_q, u"Не удалось создать скрипт обновления."_q));
		return false;
	}
	const auto body = script.toUtf8();
	const auto written = sf.write(body);
	sf.close();
	if (written != body.size()) {
		QFile::remove(scriptPath);
		setErr(Tr(u"Cannot write updater script."_q, u"Не удалось записать скрипт обновления."_q));
		return false;
	}
	[[maybe_unused]] const auto permOk = QFile::setPermissions(
		scriptPath,
		QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);

	if (!QProcess::startDetached(
			u"/bin/sh"_q,
			QStringList{ scriptPath, QString::number(pid), _readyArchivePath, exePath })) {
		QFile::remove(scriptPath);
		setErr(Tr(u"Failed to launch updater."_q, u"Не удалось запустить установщик обновления."_q));
		return false;
	}
	Core::Quit();
	return true;
#endif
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

		const auto primaryText = box->lifetime().make_state<rpl::variable<QString>>(
			Tr(u"Update & Restart"_q, u"Обновить и перезапустить"_q));

		const auto refreshUi = [=] {
			const auto &upd = GitHubUpdater::Instance();
			switch (upd.state()) {
			case UpdateState::Ready:
				statusLabel->setText(Tr(
					u"Update verified (SHA-256) and ready to install."_q,
					u"Обновление проверено (SHA-256) и готово к установке."_q));
				*primaryText = Tr(u"Update & Restart"_q, u"Обновить и перезапустить"_q);
				break;
			case UpdateState::Downloading:
				statusLabel->setText(Tr(
					u"Downloading in background: %1% (%2 / %3)"_q,
					u"Загрузка в фоне: %1% (%2 / %3)"_q)
					.arg(upd.downloadPercent())
					.arg(FormatBytes(upd.downloadedBytes()), FormatBytes(upd.totalBytes())));
				*primaryText = Tr(u"Cancel Download"_q, u"Отменить загрузку"_q);
				break;
			case UpdateState::Verifying:
				statusLabel->setText(Tr(
					u"Verifying SHA-256 checksum..."_q,
					u"Проверка контрольной суммы SHA-256..."_q));
				*primaryText = Tr(u"Verifying..."_q, u"Проверка..."_q);
				break;
			case UpdateState::Failed:
				statusLabel->setText(Tr(u"Error: "_q, u"Ошибка: "_q) + upd.lastError());
				*primaryText = Tr(u"Retry Download"_q, u"Повторить загрузку"_q);
				break;
			default:
				statusLabel->setText(QString());
				*primaryText = Tr(u"Download & Update"_q, u"Скачать и обновить"_q);
				break;
			}
		};

		refreshUi();
		GitHubUpdater::Instance().stateChanged(
		) | rpl::on_next([=] {
			refreshUi();
		}, box->lifetime());

		box->addButton(primaryText->value(), [=] {
			auto &upd = GitHubUpdater::Instance();
			if (upd.state() == UpdateState::Ready) {
				QString err;
				if (!upd.applyUpdateAndRestart(&err)) {
					statusLabel->setText(err);
					if (!upd.readyArchivePath().isEmpty()) {
						QDesktopServices::openUrl(QUrl::fromLocalFile(
							QFileInfo(upd.readyArchivePath()).absolutePath()));
					}
				}
				return;
			}
			if (upd.state() == UpdateState::Downloading) {
				upd.cancelDownload();
				return;
			}
			if (upd.state() == UpdateState::Verifying) {
				return;
			}
			upd.startBackgroundDownload(controller);
		});

		box->addLeftButton(rpl::single(Tr(u"Open GitHub"_q, u"Открыть GitHub"_q)), [=] {
			File::OpenUrl(info.htmlUrl);
		});

		box->addButton(rpl::single(Tr(u"Close"_q, u"Закрыть"_q)), [=] {
			box->closeBox();
		});
	}));
}

} // namespace Helix
