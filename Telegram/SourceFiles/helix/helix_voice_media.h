// HelixGram Desktop — Whisper Transcription (no Premium) & Media Converter (Round Video / Voice).
#pragma once

#include <QtCore/QString>

class History;
class HistoryItem;

namespace Window {
class SessionController;
} // namespace Window

namespace Helix {

// Transcribes a voice or round video message via Groq / OpenAI / custom Whisper API with local cache.
void TranscribeWithWhisper(
	not_null<HistoryItem*> item,
	Fn<void(QString text, QString error)> done);

void ClearWhisperCache();
void ShowWhisperSettingsBox(not_null<Window::SessionController*> controller);

// Converts any audio file to OGG/Opus and sends it as a native voice message.
void ConvertAndSendAsVoice(
	not_null<Window::SessionController*> controller,
	not_null<History*> history,
	const QString &sourcePath);

// Converts any video file to a 1:1 384x384 H.264/AAC MP4 and sends it as a native round video note.
void ConvertAndSendAsRound(
	not_null<Window::SessionController*> controller,
	not_null<History*> history,
	const QString &sourcePath);

// Interactive file pickers for converting & sending voice / round messages.
void PickAndSendAsVoice(
	not_null<Window::SessionController*> controller,
	not_null<History*> history);

void PickAndSendAsRound(
	not_null<Window::SessionController*> controller,
	not_null<History*> history);

} // namespace Helix
