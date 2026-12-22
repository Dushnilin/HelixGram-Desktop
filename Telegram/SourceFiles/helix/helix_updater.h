// HelixGram Desktop — native GitHub Releases Auto-Updater (background download, SHA-256, self-apply & restart).
#pragma once

#include <QtCore/QString>
#include <rpl/event_stream.h>

#include <optional>

class QCryptographicHash;
class QFile;
class QNetworkAccessManager;
class QNetworkReply;

namespace Window {
class SessionController;
} // namespace Window

namespace Helix {

struct GitHubReleaseInfo {
	QString tagName;
	QString title;
	QString changelog;
	QString htmlUrl;
	bool prerelease = false;
	QString assetName;
	QString assetUrl;
	qint64 assetSize = 0;
	QString checksumsUrl;
	QString expectedSha256;
};

enum class UpdateState {
	Idle,
	Checking,
	Available,
	Downloading,
	Verifying,
	Ready,
	Failed,
};

class GitHubUpdater final {
public:
	static GitHubUpdater &Instance();

	void checkForUpdates(
		Window::SessionController *controller,
		bool force);

	void startBackgroundDownload(
		Window::SessionController *controller = nullptr);

	void cancelDownload();

	bool applyUpdateAndRestart(QString *errorOut = nullptr);

	[[nodiscard]] UpdateState state() const {
		return _state;
	}
	[[nodiscard]] std::optional<GitHubReleaseInfo> latestRelease() const {
		return _latest;
	}
	[[nodiscard]] qint64 downloadedBytes() const {
		return _downloadedBytes;
	}
	[[nodiscard]] qint64 totalBytes() const {
		return _totalBytes;
	}
	[[nodiscard]] int downloadPercent() const {
		return _downloadPercent;
	}
	[[nodiscard]] QString readyArchivePath() const {
		return _readyArchivePath;
	}
	[[nodiscard]] QString lastError() const {
		return _lastError;
	}
	[[nodiscard]] rpl::producer<> stateChanged() const {
		return _stateChanged.events();
	}

	[[nodiscard]] static bool IsVersionNewer(
		const QString &remoteTag,
		const QString &localVersion);

private:
	GitHubUpdater() = default;

	void setState(UpdateState state);
	void beginDownloadWithSha(const GitHubReleaseInfo &info, const QString &expectedSha);
	void cleanupDownloadResources();
	void cleanupOldArchives(const QString &dir, const QString &keepFileName);
	bool tryUseCachedArchive(const GitHubReleaseInfo &info, const QString &expectedSha);
	void restoreCachedRelease(bool includeBeta, bool allowAutoDownload);

	UpdateState _state = UpdateState::Idle;
	std::optional<GitHubReleaseInfo> _latest;
	qint64 _downloadedBytes = 0;
	qint64 _totalBytes = 0;
	int _downloadPercent = 0;
	QString _readyArchivePath;
	QString _readyTag;
	QString _lastError;

	QNetworkAccessManager *_dlNam = nullptr;
	QNetworkReply *_dlReply = nullptr;
	QFile *_dlFile = nullptr;
	QCryptographicHash *_dlHasher = nullptr;
	QString _dlTargetPath;
	QString _dlPartPath;

	rpl::event_stream<> _stateChanged;
};

void ShowUpdateDialog(
	not_null<Window::SessionController*> controller,
	const GitHubReleaseInfo &info);

} // namespace Helix
