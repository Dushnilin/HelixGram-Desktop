// HelixGram Desktop — built-in GitHub Releases Auto-Updater (Win/Linux/macOS + SHA-256).
#pragma once

#include <QtCore/QString>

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

class GitHubUpdater final {
public:
	static GitHubUpdater &Instance();

	void checkForUpdates(
		Window::SessionController *controller,
		bool force);

	[[nodiscard]] static bool IsVersionNewer(
		const QString &remoteTag,
		const QString &localVersion);

private:
	GitHubUpdater() = default;
	bool _checking = false;
};

void ShowUpdateDialog(
	not_null<Window::SessionController*> controller,
	const GitHubReleaseInfo &info);

} // namespace Helix
