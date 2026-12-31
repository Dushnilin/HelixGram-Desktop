// HelixGram Desktop — Built-in Local MCP Server (127.0.0.1, Streamable HTTP + SSE).
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <memory>
#include <vector>

#include <rpl/event_stream.h>
#include <rpl/lifetime.h>

class PeerData;
class QTcpServer;
class QTcpSocket;

namespace Main {
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

namespace Helix {

struct McpAuditEntry {
	qint64 timestampSec = 0;
	QString tool;
	QString summary;
	QString status; // "OK", "DENIED", "ERR"
};

class McpServer final {
public:
	static McpServer &Instance();

	void attachSession(not_null<Main::Session*> session);
	void detachSession(Main::Session *session);
	void syncRunningState();

	[[nodiscard]] bool isRunning() const;
	[[nodiscard]] quint16 listeningPort() const;
	[[nodiscard]] QString lastError() const;
	[[nodiscard]] QString endpointUrl() const;
	[[nodiscard]] QString sseEndpointUrl() const;
	[[nodiscard]] QString statusBadgeText() const;
	[[nodiscard]] QString buildClientConfigJson() const;

	[[nodiscard]] bool isPeerAllowed(not_null<PeerData*> peer) const;
	[[nodiscard]] std::vector<McpAuditEntry> auditLog() const;
	void clearAuditLog();

	[[nodiscard]] rpl::producer<> stateChanges() const;

private:
	struct ConnectionState {
		QByteArray buffer;
		bool isSse = false;
		QString sseSessionId;
	};

	McpServer();
	~McpServer();

	void startServer();
	void stopServer();
	void handleNewConnection();
	void processSocketBuffer(QTcpSocket *socket);
	void handleHttpRequest(
		QTcpSocket *socket,
		const QByteArray &method,
		const QByteArray &rawPath,
		const QHash<QByteArray, QByteArray> &headers,
		const QByteArray &body);
	void recordAudit(
		const QString &tool,
		const QString &summary,
		const QString &status);

	Main::Session *_session = nullptr;
	std::unique_ptr<QTcpServer> _server;
	QHash<QTcpSocket*, ConnectionState> _connections;
	QHash<QString, QPointer<QTcpSocket>> _sseClients;
	QString _lastError;
	std::vector<McpAuditEntry> _audit;
	rpl::event_stream<> _stateChanges;
	rpl::lifetime _configLifetime;
};

void ShowMcpAllowlistBox(not_null<Window::SessionController*> controller);
void ShowMcpAuditLogBox(not_null<Window::SessionController*> controller);
void ShowMcpConfigSnippetBox(not_null<Window::SessionController*> controller);

} // namespace Helix
