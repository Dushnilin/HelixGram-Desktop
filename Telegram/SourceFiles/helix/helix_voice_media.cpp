// HelixGram Desktop — Whisper Transcription & FFmpeg Media Converter (Voice / Round Video).
#include "helix/helix_voice_media.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "base/weak_ptr.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_origin.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "helix/helix_config.h"
#include "helix/helix_version.h"
#include "history/history.h"
#include "history/history_item.h"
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

#include <crl/crl_async.h>
#include <crl/crl_on_main.h>

#include <QtCore/QBuffer>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryDir>
#include <QtCore/QUrl>
#include <QtNetwork/QHttpMultiPart>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <QtWidgets/QFileDialog>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
} // extern "C"

namespace Helix {
namespace {

QMutex &WhisperCacheMutex() {
	static QMutex m;
	return m;
}

QHash<QString, QString> &WhisperCacheMap() {
	static QHash<QString, QString> cache;
	return cache;
}

bool &WhisperCacheLoaded() {
	static bool loaded = false;
	return loaded;
}

QString WhisperCachePath() {
	return QDir(Config::DataDir()).filePath(u"whisper_cache.json"_q);
}

void EnsureWhisperCacheLoadedLocked() {
	if (WhisperCacheLoaded()) {
		return;
	}
	WhisperCacheLoaded() = true;
	QFile f(WhisperCachePath());
	if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isObject()) {
		return;
	}
	const auto obj = doc.object();
	for (auto it = obj.begin(); it != obj.end(); ++it) {
		const auto val = it.value().toString().trimmed();
		if (!val.isEmpty()) {
			WhisperCacheMap().insert(it.key(), val);
		}
	}
}

void SaveWhisperCacheLocked() {
	QJsonObject obj;
	const auto &map = WhisperCacheMap();
	for (auto it = map.cbegin(); it != map.cend(); ++it) {
		obj.insert(it.key(), it.value());
	}
	QSaveFile f(WhisperCachePath());
	if (f.open(QIODevice::WriteOnly)) {
		f.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
		f.commit();
	}
}

QNetworkAccessManager &WhisperNam() {
	static QNetworkAccessManager nam;
	return nam;
}

void UploadToWhisperApi(
		const QByteArray &audioBytes,
		const QString &fileName,
		const QString &mimeType,
		const QString &cacheKey,
		Fn<void(QString, QString)> done) {
	const auto apiKey = Config::WhisperApiKey().trimmed();
	auto baseUrl = Config::WhisperBaseUrl().trimmed();
	auto model = Config::WhisperModel().trimmed();
	if (apiKey.isEmpty()) {
		done({}, Tr(
			u"Whisper API key is not configured. Open Settings → HelixGram+ → Voice & Media."_q,
			u"API-ключ Whisper не задан. Откройте Настройки → HelixGram+ → Голос и медиа."_q));
		return;
	}
	if (baseUrl.isEmpty()) {
		baseUrl = u"https://api.groq.com/openai/v1/audio/transcriptions"_q;
	}
	if (model.isEmpty()) {
		model = u"whisper-large-v3-turbo"_q;
	}

	auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);

	QHttpPart filePart;
	filePart.setHeader(
		QNetworkRequest::ContentTypeHeader,
		mimeType.isEmpty() ? u"audio/ogg"_q : mimeType);
	filePart.setHeader(
		QNetworkRequest::ContentDispositionHeader,
		QString(u"form-data; name=\"file\"; filename=\"%1\""_q).arg(fileName));
	filePart.setBody(audioBytes);
	multiPart->append(filePart);

	QHttpPart modelPart;
	modelPart.setHeader(
		QNetworkRequest::ContentDispositionHeader,
		u"form-data; name=\"model\""_q);
	modelPart.setBody(model.toUtf8());
	multiPart->append(modelPart);

	QHttpPart fmtPart;
	fmtPart.setHeader(
		QNetworkRequest::ContentDispositionHeader,
		u"form-data; name=\"response_format\""_q);
	fmtPart.setBody("json");
	multiPart->append(fmtPart);

	QNetworkRequest req{ QUrl(baseUrl) };
	req.setRawHeader("Authorization", ("Bearer " + apiKey).toUtf8());
	req.setTransferTimeout(60000);

	auto *reply = WhisperNam().post(req, multiPart);
	multiPart->setParent(reply);

	QObject::connect(reply, &QNetworkReply::finished, [reply, cacheKey, done = std::move(done)] {
		const auto raw = reply->readAll();
		const auto netErr = reply->error();
		const auto errStr = reply->errorString();
		reply->deleteLater();

		if (netErr != QNetworkReply::NoError && raw.isEmpty()) {
			done({}, errStr);
			return;
		}
		const auto doc = QJsonDocument::fromJson(raw);
		if (doc.isObject()) {
			const auto obj = doc.object();
			if (obj.contains(u"error"_q)) {
				const auto eObj = obj.value(u"error"_q).toObject();
				const auto msg = eObj.value(u"message"_q).toString();
				done({}, msg.isEmpty() ? errStr : msg);
				return;
			}
			const auto text = obj.value(u"text"_q).toString().trimmed();
			if (!text.isEmpty()) {
				{
					QMutexLocker lock(&WhisperCacheMutex());
					EnsureWhisperCacheLoadedLocked();
					WhisperCacheMap().insert(cacheKey, text);
					SaveWhisperCacheLocked();
				}
				done(text, {});
				return;
			}
		}
		const auto plain = QString::fromUtf8(raw).trimmed();
		if (netErr == QNetworkReply::NoError && !plain.isEmpty()) {
			{
				QMutexLocker lock(&WhisperCacheMutex());
				EnsureWhisperCacheLoadedLocked();
				WhisperCacheMap().insert(cacheKey, plain);
				SaveWhisperCacheLocked();
			}
			done(plain, {});
			return;
		}
		done({}, errStr.isEmpty()
			? Tr(u"Empty Whisper response"_q, u"Пустой ответ Whisper"_q)
			: errStr);
	});
}

// =========================================================================
// FFmpeg Native Audio -> OGG/Opus Voice Converter
// =========================================================================

struct VoiceConversionResult {
	QByteArray oggBytes;
	VoiceWaveform waveform;
	crl::time durationMs = 0;
	QString error;
};

VoiceConversionResult ConvertFileToOggOpus(const QString &inputPath) {
	VoiceConversionResult res;

	AVFormatContext *inFmt = nullptr;
	const auto utf8In = inputPath.toUtf8();
	if (avformat_open_input(&inFmt, utf8In.constData(), nullptr, nullptr) < 0) {
		res.error = Tr(u"Could not open input audio file"_q, u"Не удалось открыть аудиофайл"_q);
		return res;
	}
	const auto inFmtGuard = gsl::finally([&] {
		avformat_close_input(&inFmt);
	});

	if (avformat_find_stream_info(inFmt, nullptr) < 0) {
		res.error = Tr(u"Could not read audio stream info"_q, u"Не удалось прочитать метаданные аудио"_q);
		return res;
	}

	const int audioStreamIdx = av_find_best_stream(
		inFmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
	if (audioStreamIdx < 0) {
		res.error = Tr(u"No audio stream found in file"_q, u"В файле не найдена аудиодорожка"_q);
		return res;
	}

	AVStream *inStream = inFmt->streams[audioStreamIdx];
	const AVCodec *dec = avcodec_find_decoder(inStream->codecpar->codec_id);
	if (!dec) {
		res.error = Tr(u"Unsupported audio codec"_q, u"Неподдерживаемый аудиокодек"_q);
		return res;
	}

	AVCodecContext *decCtx = avcodec_alloc_context3(dec);
	if (!decCtx) {
		res.error = u"Out of memory (decoder)"_q;
		return res;
	}
	const auto decGuard = gsl::finally([&] { avcodec_free_context(&decCtx); });
	if (avcodec_parameters_to_context(decCtx, inStream->codecpar) < 0
		|| avcodec_open2(decCtx, dec, nullptr) < 0) {
		res.error = Tr(u"Failed to initialize audio decoder"_q, u"Ошибка инициализации декодера"_q);
		return res;
	}

	// Output temp file (.ogg)
	QTemporaryDir tmpDir;
	if (!tmpDir.isValid()) {
		res.error = u"Failed to create temp directory"_q;
		return res;
	}
	const auto outPath = tmpDir.filePath(u"voice.ogg"_q);
	const auto utf8Out = outPath.toUtf8();

	const AVCodec *enc = avcodec_find_encoder(AV_CODEC_ID_OPUS);
	if (!enc) {
		enc = avcodec_find_encoder_by_name("libopus");
	}
	if (!enc) {
		res.error = Tr(u"Opus encoder is unavailable"_q, u"Кодек Opus недоступен"_q);
		return res;
	}

	AVFormatContext *outFmt = nullptr;
	if (avformat_alloc_output_context2(&outFmt, nullptr, "ogg", utf8Out.constData()) < 0
		|| !outFmt) {
		res.error = Tr(u"Failed to create OGG muxer"_q, u"Ошибка создания OGG-контейнера"_q);
		return res;
	}
	const auto outFmtGuard = gsl::finally([&] {
		if (outFmt) {
			if (!(outFmt->oformat->flags & AVFMT_NOFILE) && outFmt->pb) {
				avio_closep(&outFmt->pb);
			}
			avformat_free_context(outFmt);
		}
	});

	AVStream *outStream = avformat_new_stream(outFmt, nullptr);
	AVCodecContext *encCtx = avcodec_alloc_context3(enc);
	if (!outStream || !encCtx) {
		res.error = u"Out of memory (encoder)"_q;
		return res;
	}
	const auto encGuard = gsl::finally([&] { avcodec_free_context(&encCtx); });

	encCtx->sample_rate = 48000;
	AVChannelLayout monoLayout = AV_CHANNEL_LAYOUT_MONO;
	av_channel_layout_copy(&encCtx->ch_layout, &monoLayout);
	encCtx->bit_rate = 32000;
	encCtx->sample_fmt = AV_SAMPLE_FMT_FLT;
	if (enc->sample_fmts) {
		bool supportsFlt = false;
		for (const AVSampleFormat *p = enc->sample_fmts; *p != AV_SAMPLE_FMT_NONE; ++p) {
			if (*p == AV_SAMPLE_FMT_FLT) {
				supportsFlt = true;
				break;
			}
		}
		if (!supportsFlt) {
			encCtx->sample_fmt = enc->sample_fmts[0];
		}
	}
	encCtx->time_base = { 1, 48000 };
	outStream->time_base = encCtx->time_base;
	if (outFmt->oformat->flags & AVFMT_GLOBALHEADER) {
		encCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
	}

	if (avcodec_open2(encCtx, enc, nullptr) < 0) {
		res.error = Tr(u"Failed to open Opus encoder"_q, u"Не удалось открыть энкодер Opus"_q);
		return res;
	}
	if (avcodec_parameters_from_context(outStream->codecpar, encCtx) < 0) {
		res.error = u"Failed to copy Opus stream params"_q;
		return res;
	}
	if (avio_open(&outFmt->pb, utf8Out.constData(), AVIO_FLAG_WRITE) < 0) {
		res.error = u"Failed to open output file"_q;
		return res;
	}
	if (avformat_write_header(outFmt, nullptr) < 0) {
		res.error = u"Failed to write OGG header"_q;
		return res;
	}

	SwrContext *swr = nullptr;
	if (swr_alloc_set_opts2(
			&swr,
			&encCtx->ch_layout,
			encCtx->sample_fmt,
			encCtx->sample_rate,
			&decCtx->ch_layout,
			decCtx->sample_fmt,
			decCtx->sample_rate,
			0,
			nullptr) < 0
		|| !swr
		|| swr_init(swr) < 0) {
		if (swr) {
			swr_free(&swr);
		}
		res.error = u"Failed to init audio resampler"_q;
		return res;
	}
	const auto swrGuard = gsl::finally([&] { swr_free(&swr); });

	const int frameSize = (encCtx->frame_size > 0) ? encCtx->frame_size : 960;
	const bool isFloat = (encCtx->sample_fmt == AV_SAMPLE_FMT_FLT);
	std::vector<float> fifoFlt;
	std::vector<int16_t> fifoS16;
	std::vector<float> peaks;

	AVPacket *inPkt = av_packet_alloc();
	AVPacket *outPkt = av_packet_alloc();
	AVFrame *decFrame = av_frame_alloc();
	AVFrame *encFrame = av_frame_alloc();
	const auto frameGuard = gsl::finally([&] {
		av_packet_free(&inPkt);
		av_packet_free(&outPkt);
		av_frame_free(&decFrame);
		av_frame_free(&encFrame);
	});

	int64_t nextPts = 0;
	const auto flushEncoded = [&] {
		while (avcodec_receive_packet(encCtx, outPkt) == 0) {
			av_packet_rescale_ts(outPkt, encCtx->time_base, outStream->time_base);
			outPkt->stream_index = outStream->index;
			av_interleaved_write_frame(outFmt, outPkt);
			av_packet_unref(outPkt);
		}
	};

	const auto pushFifoFrames = [&](bool padFinal) {
		const auto avail = isFloat ? fifoFlt.size() : fifoS16.size();
		if (padFinal && avail > 0 && static_cast<int>(avail) < frameSize) {
			if (isFloat) {
				fifoFlt.resize(frameSize, 0.f);
			} else {
				fifoS16.resize(frameSize, 0);
			}
		}
		while (static_cast<int>(isFloat ? fifoFlt.size() : fifoS16.size()) >= frameSize) {
			av_frame_unref(encFrame);
			encFrame->nb_samples = frameSize;
			encFrame->format = encCtx->sample_fmt;
			encFrame->sample_rate = encCtx->sample_rate;
			av_channel_layout_copy(&encFrame->ch_layout, &encCtx->ch_layout);
			if (av_frame_get_buffer(encFrame, 0) < 0) {
				break;
			}
			float maxAbs = 0.f;
			if (isFloat) {
				std::memcpy(encFrame->data[0], fifoFlt.data(), frameSize * sizeof(float));
				for (int i = 0; i < frameSize; ++i) {
					maxAbs = std::max(maxAbs, std::fabs(fifoFlt[i]));
				}
				fifoFlt.erase(fifoFlt.begin(), fifoFlt.begin() + frameSize);
			} else {
				std::memcpy(encFrame->data[0], fifoS16.data(), frameSize * sizeof(int16_t));
				for (int i = 0; i < frameSize; ++i) {
					maxAbs = std::max(maxAbs, std::fabs(fifoS16[i] / 32768.f));
				}
				fifoS16.erase(fifoS16.begin(), fifoS16.begin() + frameSize);
			}
			peaks.push_back(maxAbs);
			encFrame->pts = nextPts;
			nextPts += frameSize;
			if (avcodec_send_frame(encCtx, encFrame) >= 0) {
				flushEncoded();
			}
		}
	};

	const auto handleDecoded = [&](AVFrame *fr) {
		const int outCount = av_rescale_rnd(
			swr_get_delay(swr, decCtx->sample_rate) + fr->nb_samples,
			encCtx->sample_rate,
			decCtx->sample_rate,
			AV_ROUND_UP);
		if (outCount <= 0) {
			return;
		}
		if (isFloat) {
			std::vector<float> tmp(outCount);
			uint8_t *outBuf[1] = { reinterpret_cast<uint8_t*>(tmp.data()) };
			const int got = swr_convert(
				swr, outBuf, outCount,
				const_cast<const uint8_t**>(fr->extended_data), fr->nb_samples);
			if (got > 0) {
				fifoFlt.insert(fifoFlt.end(), tmp.begin(), tmp.begin() + got);
			}
		} else {
			std::vector<int16_t> tmp(outCount);
			uint8_t *outBuf[1] = { reinterpret_cast<uint8_t*>(tmp.data()) };
			const int got = swr_convert(
				swr, outBuf, outCount,
				const_cast<const uint8_t**>(fr->extended_data), fr->nb_samples);
			if (got > 0) {
				fifoS16.insert(fifoS16.end(), tmp.begin(), tmp.begin() + got);
			}
		}
		pushFifoFrames(false);
	};

	while (av_read_frame(inFmt, inPkt) >= 0) {
		if (inPkt->stream_index == audioStreamIdx) {
			if (avcodec_send_packet(decCtx, inPkt) >= 0) {
				while (avcodec_receive_frame(decCtx, decFrame) == 0) {
					handleDecoded(decFrame);
					av_frame_unref(decFrame);
				}
			}
		}
		av_packet_unref(inPkt);
	}
	avcodec_send_packet(decCtx, nullptr);
	while (avcodec_receive_frame(decCtx, decFrame) == 0) {
		handleDecoded(decFrame);
		av_frame_unref(decFrame);
	}
	pushFifoFrames(true);
	avcodec_send_frame(encCtx, nullptr);
	flushEncoded();
	av_write_trailer(outFmt);
	avio_closep(&outFmt->pb);

	QFile outFile(outPath);
	if (!outFile.open(QIODevice::ReadOnly)) {
		res.error = u"Failed to read encoded OGG file"_q;
		return res;
	}
	res.oggBytes = outFile.readAll();
	res.durationMs = std::max<crl::time>(1000, (nextPts * 1000) / 48000);

	// Downsample peaks into 100-bar Telegram waveform (0..31)
	constexpr int kBars = 100;
	res.waveform.resize(kBars);
	if (!peaks.empty()) {
		for (int i = 0; i < kBars; ++i) {
			const auto start = (static_cast<size_t>(i) * peaks.size()) / kBars;
			const auto end = std::max(
				start + 1,
				(static_cast<size_t>(i + 1) * peaks.size()) / kBars);
			float p = 0.f;
			for (size_t j = start; j < std::min(end, peaks.size()); ++j) {
				p = std::max(p, peaks[j]);
			}
			res.waveform[i] = static_cast<signed char>(
				std::clamp(static_cast<int>(std::round(p * 31.f)), 0, 31));
		}
	}
	return res;
}

// =========================================================================
// FFmpeg Native Video -> 1:1 384x384 H.264/AAC MP4 Round Video Converter
// =========================================================================

struct RoundConversionResult {
	QByteArray mp4Bytes;
	crl::time durationMs = 0;
	QString error;
};

RoundConversionResult ConvertFileToRoundMp4(const QString &inputPath) {
	RoundConversionResult res;

	AVFormatContext *inFmt = nullptr;
	const auto utf8In = inputPath.toUtf8();
	if (avformat_open_input(&inFmt, utf8In.constData(), nullptr, nullptr) < 0) {
		res.error = Tr(u"Could not open input video file"_q, u"Не удалось открыть видеофайл"_q);
		return res;
	}
	const auto inFmtGuard = gsl::finally([&] { avformat_close_input(&inFmt); });
	if (avformat_find_stream_info(inFmt, nullptr) < 0) {
		res.error = Tr(u"Could not read video metadata"_q, u"Не удалось прочитать метаданные видео"_q);
		return res;
	}

	const int vidIdx = av_find_best_stream(inFmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
	const int audIdx = av_find_best_stream(inFmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
	if (vidIdx < 0) {
		res.error = Tr(u"No video stream found in file"_q, u"В файле не найдена видеодорожка"_q);
		return res;
	}

	AVStream *inVid = inFmt->streams[vidIdx];
	const AVCodec *vDec = avcodec_find_decoder(inVid->codecpar->codec_id);
	if (!vDec) {
		res.error = Tr(u"Unsupported video codec"_q, u"Неподдерживаемый видеокодек"_q);
		return res;
	}
	AVCodecContext *vDecCtx = avcodec_alloc_context3(vDec);
	if (!vDecCtx
		|| avcodec_parameters_to_context(vDecCtx, inVid->codecpar) < 0
		|| avcodec_open2(vDecCtx, vDec, nullptr) < 0) {
		if (vDecCtx) avcodec_free_context(&vDecCtx);
		res.error = Tr(u"Failed to open video decoder"_q, u"Ошибка открытия видеодекодера"_q);
		return res;
	}
	const auto vDecGuard = gsl::finally([&] { avcodec_free_context(&vDecCtx); });

	// Optional audio decoder
	AVCodecContext *aDecCtx = nullptr;
	const auto aDecGuard = gsl::finally([&] {
		if (aDecCtx) avcodec_free_context(&aDecCtx);
	});
	if (audIdx >= 0) {
		AVStream *inAud = inFmt->streams[audIdx];
		if (const AVCodec *aDec = avcodec_find_decoder(inAud->codecpar->codec_id)) {
			aDecCtx = avcodec_alloc_context3(aDec);
			if (aDecCtx
				&& (avcodec_parameters_to_context(aDecCtx, inAud->codecpar) < 0
					|| avcodec_open2(aDecCtx, aDec, nullptr) < 0)) {
				avcodec_free_context(&aDecCtx);
				aDecCtx = nullptr;
			}
		}
	}

	const AVCodec *vEnc = avcodec_find_encoder_by_name("libopenh264");
	if (!vEnc) {
		vEnc = avcodec_find_encoder(AV_CODEC_ID_H264);
	}
	if (!vEnc) {
		res.error = Tr(u"H.264 encoder is unavailable"_q, u"Кодек H.264 недоступен"_q);
		return res;
	}

	QTemporaryDir tmpDir;
	if (!tmpDir.isValid()) {
		res.error = u"Failed to create temp directory"_q;
		return res;
	}
	const auto outPath = tmpDir.filePath(u"round.mp4"_q);
	const auto utf8Out = outPath.toUtf8();

	AVFormatContext *outFmt = nullptr;
	if (avformat_alloc_output_context2(&outFmt, nullptr, "mp4", utf8Out.constData()) < 0
		|| !outFmt) {
		res.error = u"Failed to create MP4 muxer"_q;
		return res;
	}
	const auto outFmtGuard = gsl::finally([&] {
		if (outFmt) {
			if (!(outFmt->oformat->flags & AVFMT_NOFILE) && outFmt->pb) {
				avio_closep(&outFmt->pb);
			}
			avformat_free_context(outFmt);
		}
	});

	constexpr int kRoundSize = 384;
	constexpr int kMaxRoundSeconds = 60;
	constexpr int kFps = 30;

	AVStream *outVid = avformat_new_stream(outFmt, nullptr);
	AVCodecContext *vEncCtx = avcodec_alloc_context3(vEnc);
	if (!outVid || !vEncCtx) {
		res.error = u"Out of memory (video encoder)"_q;
		return res;
	}
	const auto vEncGuard = gsl::finally([&] { avcodec_free_context(&vEncCtx); });

	vEncCtx->width = kRoundSize;
	vEncCtx->height = kRoundSize;
	vEncCtx->pix_fmt = AV_PIX_FMT_YUV420P;
	vEncCtx->time_base = { 1, kFps };
	vEncCtx->framerate = { kFps, 1 };
	vEncCtx->bit_rate = 650000;
	vEncCtx->gop_size = kFps * 2;
	vEncCtx->max_b_frames = 0;
	if (outFmt->oformat->flags & AVFMT_GLOBALHEADER) {
		vEncCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
	}
	if (avcodec_open2(vEncCtx, vEnc, nullptr) < 0) {
		res.error = Tr(u"Failed to open H.264 encoder"_q, u"Ошибка открытия энкодера H.264"_q);
		return res;
	}
	outVid->time_base = vEncCtx->time_base;
	if (avcodec_parameters_from_context(outVid->codecpar, vEncCtx) < 0) {
		res.error = u"Failed to copy video codec params"_q;
		return res;
	}

	// Optional AAC audio encoder
	AVStream *outAud = nullptr;
	AVCodecContext *aEncCtx = nullptr;
	SwrContext *swr = nullptr;
	const auto aEncGuard = gsl::finally([&] {
		if (swr) swr_free(&swr);
		if (aEncCtx) avcodec_free_context(&aEncCtx);
	});
	if (aDecCtx) {
		if (const AVCodec *aEnc = avcodec_find_encoder(AV_CODEC_ID_AAC)) {
			aEncCtx = avcodec_alloc_context3(aEnc);
			if (aEncCtx) {
				aEncCtx->sample_rate = 44100;
				AVChannelLayout mono = AV_CHANNEL_LAYOUT_MONO;
				av_channel_layout_copy(&aEncCtx->ch_layout, &mono);
				aEncCtx->sample_fmt = AV_SAMPLE_FMT_FLTP;
				aEncCtx->bit_rate = 48000;
				aEncCtx->time_base = { 1, 44100 };
				if (outFmt->oformat->flags & AVFMT_GLOBALHEADER) {
					aEncCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
				}
				if (avcodec_open2(aEncCtx, aEnc, nullptr) == 0) {
					outAud = avformat_new_stream(outFmt, nullptr);
					outAud->time_base = aEncCtx->time_base;
					avcodec_parameters_from_context(outAud->codecpar, aEncCtx);
					if (swr_alloc_set_opts2(
							&swr,
							&aEncCtx->ch_layout,
							aEncCtx->sample_fmt,
							aEncCtx->sample_rate,
							&aDecCtx->ch_layout,
							aDecCtx->sample_fmt,
							aDecCtx->sample_rate,
							0,
							nullptr) < 0
						|| !swr
						|| swr_init(swr) < 0) {
						if (swr) swr_free(&swr);
						swr = nullptr;
					}
				} else {
					avcodec_free_context(&aEncCtx);
					aEncCtx = nullptr;
				}
			}
		}
	}

	if (avio_open(&outFmt->pb, utf8Out.constData(), AVIO_FLAG_WRITE) < 0) {
		res.error = u"Failed to open output MP4"_q;
		return res;
	}
	AVDictionary *muxOpts = nullptr;
	av_dict_set(&muxOpts, "movflags", "+faststart", 0);
	const int hdrRes = avformat_write_header(outFmt, &muxOpts);
	av_dict_free(&muxOpts);
	if (hdrRes < 0) {
		res.error = u"Failed to write MP4 header"_q;
		return res;
	}

	AVPacket *inPkt = av_packet_alloc();
	AVPacket *outPkt = av_packet_alloc();
	AVFrame *decFrame = av_frame_alloc();
	AVFrame *rgbSrc = av_frame_alloc();
	AVFrame *yuvDst = av_frame_alloc();
	AVFrame *aEncFrame = av_frame_alloc();
	SwsContext *swsToRgb = nullptr;
	SwsContext *swsCropToYuv = nullptr;
	const auto loopGuard = gsl::finally([&] {
		if (swsToRgb) sws_freeContext(swsToRgb);
		if (swsCropToYuv) sws_freeContext(swsCropToYuv);
		av_packet_free(&inPkt);
		av_packet_free(&outPkt);
		av_frame_free(&decFrame);
		av_frame_free(&rgbSrc);
		av_frame_free(&yuvDst);
		av_frame_free(&aEncFrame);
	});

	yuvDst->format = AV_PIX_FMT_YUV420P;
	yuvDst->width = kRoundSize;
	yuvDst->height = kRoundSize;
	av_frame_get_buffer(yuvDst, 32);

	std::vector<float> audioFifo;
	int64_t nextAudioPts = 0;
	int64_t lastVideoPts = -1;
	int64_t firstVideoTsMs = -1;
	crl::time maxDurationMs = 0;

	const auto flushVid = [&] {
		while (avcodec_receive_packet(vEncCtx, outPkt) == 0) {
			av_packet_rescale_ts(outPkt, vEncCtx->time_base, outVid->time_base);
			outPkt->stream_index = outVid->index;
			av_interleaved_write_frame(outFmt, outPkt);
			av_packet_unref(outPkt);
		}
	};

	const auto flushAud = [&] {
		if (!aEncCtx || !outAud) return;
		while (avcodec_receive_packet(aEncCtx, outPkt) == 0) {
			av_packet_rescale_ts(outPkt, aEncCtx->time_base, outAud->time_base);
			outPkt->stream_index = outAud->index;
			av_interleaved_write_frame(outFmt, outPkt);
			av_packet_unref(outPkt);
		}
	};

	const auto pushAudio = [&](bool pad) {
		if (!aEncCtx || !outAud) return;
		const int fsz = (aEncCtx->frame_size > 0) ? aEncCtx->frame_size : 1024;
		if (pad && !audioFifo.empty() && static_cast<int>(audioFifo.size()) < fsz) {
			audioFifo.resize(fsz, 0.f);
		}
		while (static_cast<int>(audioFifo.size()) >= fsz) {
			if (nextAudioPts >= int64_t(kMaxRoundSeconds) * aEncCtx->sample_rate) {
				audioFifo.clear();
				break;
			}
			av_frame_unref(aEncFrame);
			aEncFrame->nb_samples = fsz;
			aEncFrame->format = aEncCtx->sample_fmt;
			aEncFrame->sample_rate = aEncCtx->sample_rate;
			av_channel_layout_copy(&aEncFrame->ch_layout, &aEncCtx->ch_layout);
			if (av_frame_get_buffer(aEncFrame, 0) < 0) break;
			std::memcpy(aEncFrame->data[0], audioFifo.data(), fsz * sizeof(float));
			audioFifo.erase(audioFifo.begin(), audioFifo.begin() + fsz);
			aEncFrame->pts = nextAudioPts;
			nextAudioPts += fsz;
			if (avcodec_send_frame(aEncCtx, aEncFrame) >= 0) {
				flushAud();
			}
		}
	};

	const auto encodeVideoFrame = [&](AVFrame *src) {
		const int w = src->width;
		const int h = src->height;
		if (w <= 0 || h <= 0) return;

		int64_t tsMs = 0;
		const int64_t bestTs = src->best_effort_timestamp;
		if (bestTs != AV_NOPTS_VALUE) {
			tsMs = av_rescale_q(bestTs, inVid->time_base, AVRational{ 1, 1000 });
		} else {
			tsMs = (lastVideoPts + 1) * 1000 / kFps;
		}
		if (firstVideoTsMs < 0) {
			firstVideoTsMs = tsMs;
		}
		const int64_t relMs = std::max<int64_t>(0, tsMs - firstVideoTsMs);
		if (relMs > kMaxRoundSeconds * 1000) {
			return;
		}
		int64_t pts = (relMs * kFps) / 1000;
		if (pts <= lastVideoPts) {
			pts = lastVideoPts + 1;
		}
		if (pts >= kMaxRoundSeconds * kFps) {
			return;
		}
		lastVideoPts = pts;
		maxDurationMs = std::max<crl::time>(maxDurationMs, static_cast<crl::time>(relMs));

		// Convert to RGBA, center-crop 1:1 square, scale to 384x384 YUV420P.
		if (!swsToRgb || rgbSrc->width != w || rgbSrc->height != h) {
			if (swsToRgb) sws_freeContext(swsToRgb);
			av_frame_unref(rgbSrc);
			rgbSrc->format = AV_PIX_FMT_RGBA;
			rgbSrc->width = w;
			rgbSrc->height = h;
			av_frame_get_buffer(rgbSrc, 32);
			swsToRgb = sws_getContext(
				w, h, static_cast<AVPixelFormat>(src->format),
				w, h, AV_PIX_FMT_RGBA,
				SWS_BILINEAR, nullptr, nullptr, nullptr);
		}
		if (!swsToRgb) return;
		sws_scale(swsToRgb, src->data, src->linesize, 0, h, rgbSrc->data, rgbSrc->linesize);

		const int side = std::min(w, h);
		const int cropX = (w - side) / 2;
		const int cropY = (h - side) / 2;
		if (!swsCropToYuv) {
			swsCropToYuv = sws_getContext(
				side, side, AV_PIX_FMT_RGBA,
				kRoundSize, kRoundSize, AV_PIX_FMT_YUV420P,
				SWS_BICUBIC, nullptr, nullptr, nullptr);
		}
		if (!swsCropToYuv) return;

		const uint8_t *cropData[4] = {
			rgbSrc->data[0] + cropY * rgbSrc->linesize[0] + cropX * 4,
			nullptr, nullptr, nullptr
		};
		const int cropStride[4] = { rgbSrc->linesize[0], 0, 0, 0 };
		av_frame_make_writable(yuvDst);
		sws_scale(swsCropToYuv, cropData, cropStride, 0, side, yuvDst->data, yuvDst->linesize);
		yuvDst->pts = pts;
		if (avcodec_send_frame(vEncCtx, yuvDst) >= 0) {
			flushVid();
		}
	};

	while (av_read_frame(inFmt, inPkt) >= 0) {
		if (inPkt->stream_index == vidIdx) {
			if (avcodec_send_packet(vDecCtx, inPkt) >= 0) {
				while (avcodec_receive_frame(vDecCtx, decFrame) == 0) {
					encodeVideoFrame(decFrame);
					av_frame_unref(decFrame);
				}
			}
		} else if (aDecCtx && swr && outAud && inPkt->stream_index == audIdx) {
			if (avcodec_send_packet(aDecCtx, inPkt) >= 0) {
				while (avcodec_receive_frame(aDecCtx, decFrame) == 0) {
					const int outCount = av_rescale_rnd(
						swr_get_delay(swr, aDecCtx->sample_rate) + decFrame->nb_samples,
						aEncCtx->sample_rate,
						aDecCtx->sample_rate,
						AV_ROUND_UP);
					if (outCount > 0) {
						std::vector<float> tmp(outCount);
						uint8_t *outBuf[1] = { reinterpret_cast<uint8_t*>(tmp.data()) };
						const int got = swr_convert(
							swr, outBuf, outCount,
							const_cast<const uint8_t**>(decFrame->extended_data),
							decFrame->nb_samples);
						if (got > 0) {
							audioFifo.insert(audioFifo.end(), tmp.begin(), tmp.begin() + got);
							pushAudio(false);
						}
					}
					av_frame_unref(decFrame);
				}
			}
		}
		av_packet_unref(inPkt);
	}

	avcodec_send_packet(vDecCtx, nullptr);
	while (avcodec_receive_frame(vDecCtx, decFrame) == 0) {
		encodeVideoFrame(decFrame);
		av_frame_unref(decFrame);
	}
	avcodec_send_frame(vEncCtx, nullptr);
	flushVid();

	if (aEncCtx && outAud) {
		pushAudio(true);
		avcodec_send_frame(aEncCtx, nullptr);
		flushAud();
	}

	av_write_trailer(outFmt);
	avio_closep(&outFmt->pb);

	QFile outFile(outPath);
	if (!outFile.open(QIODevice::ReadOnly)) {
		res.error = u"Failed to read encoded MP4 file"_q;
		return res;
	}
	res.mp4Bytes = outFile.readAll();
	res.durationMs = std::max<crl::time>(1000, maxDurationMs);
	return res;
}

} // namespace

// =========================================================================
// Public API
// =========================================================================

void TranscribeWithWhisper(
		not_null<HistoryItem*> item,
		Fn<void(QString text, QString error)> done) {
	const auto media = item->media();
	const auto doc = media ? media->document() : nullptr;
	if (!doc || (!doc->isVoiceMessage() && !doc->isVideoMessage())) {
		done({}, Tr(u"Not a voice or round video message"_q, u"Это не голосовое или кружок"_q));
		return;
	}
	const auto fid = item->fullId();
	const auto cacheKey = QString(u"%1_%2"_q)
		.arg(fid.peer.value)
		.arg(fid.msg.bare);

	{
		QMutexLocker lock(&WhisperCacheMutex());
		EnsureWhisperCacheLoadedLocked();
		const auto it = WhisperCacheMap().find(cacheKey);
		if (it != WhisperCacheMap().end() && !it.value().isEmpty()) {
			const auto cached = it.value();
			crl::on_main([cached, done = std::move(done)] {
				done(cached, {});
			});
			return;
		}
	}

	const auto isRound = doc->isVideoMessage();
	const auto defaultName = isRound ? u"round.mp4"_q : u"voice.ogg"_q;
	const auto defaultMime = isRound ? u"video/mp4"_q : u"audio/ogg"_q;

	const auto tryReadAndSend = [=](DocumentData *d) -> bool {
		QByteArray bytes;
		const auto view = d->createMediaView();
		if (view && !view->bytes().isEmpty()) {
			bytes = view->bytes();
		} else {
			const auto path = d->filepath(true);
			if (!path.isEmpty() && QFileInfo::exists(path)) {
				QFile f(path);
				if (f.open(QIODevice::ReadOnly)) {
					bytes = f.readAll();
				}
			}
		}
		if (bytes.isEmpty()) {
			return false;
		}
		UploadToWhisperApi(bytes, defaultName, defaultMime, cacheKey, done);
		return true;
	};

	if (tryReadAndSend(doc)) {
		return;
	}

	// Trigger download and listen once for completion.
	const auto session = &item->history()->session();
	doc->save(fid, QString());
	const auto lifetime = std::make_shared<rpl::lifetime>();
	const auto weakSession = base::make_weak(session);
	session->downloaderTaskFinished() | rpl::on_next([=] {
		if (!weakSession) {
			lifetime->destroy();
			return;
		}
		const auto msg = weakSession->data().message(fid);
		const auto d = (msg && msg->media()) ? msg->media()->document() : nullptr;
		if (!d) {
			lifetime->destroy();
			return;
		}
		if (tryReadAndSend(d)) {
			lifetime->destroy();
		}
	}, *lifetime);
}

void ClearWhisperCache() {
	QMutexLocker lock(&WhisperCacheMutex());
	WhisperCacheMap().clear();
	WhisperCacheLoaded() = true;
	QFile::remove(WhisperCachePath());
}

void ShowWhisperSettingsBox(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(Tr(
			u"Whisper Transcription (No Premium)"_q,
			u"Расшифровка Whisper (без Premium)"_q)));

		const auto content = box->verticalLayout();
		const auto snap = Config::Instance().snapshot();

		box->addRow(object_ptr<Ui::FlatLabel>(
			content,
			rpl::single(Tr(
				u"Uses Groq (free tier) or OpenAI-compatible Whisper API to transcribe voice messages and round videos directly inside Telegram bubbles."_q,
				u"Использует Groq (бесплатный лимит) или OpenAI-совместимый Whisper API для расшифровки голосовых и кружков прямо под сообщением."_q)),
			st::boxLabel));
		Ui::AddSkip(content);

		const auto urlField = box->addRow(object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(Tr(u"Whisper Endpoint URL"_q, u"URL Whisper API"_q)),
			snap.whisperBaseUrl));
		const auto keyField = box->addRow(object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(Tr(u"API Key (Bearer)"_q, u"API-ключ (Bearer)"_q)),
			snap.whisperApiKey));
		const auto modelField = box->addRow(object_ptr<Ui::InputField>(
			content,
			st::defaultInputField,
			rpl::single(Tr(u"Model name"_q, u"Название модели"_q)),
			snap.whisperModel));

		Ui::AddSkip(content);
		Settings::AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Preset: Groq (whisper-large-v3-turbo)"_q, u"Пресет: Groq (whisper-large-v3-turbo)"_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			urlField->setText(u"https://api.groq.com/openai/v1/audio/transcriptions"_q);
			modelField->setText(u"whisper-large-v3-turbo"_q);
		});
		Settings::AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Preset: OpenAI (whisper-1)"_q, u"Пресет: OpenAI (whisper-1)"_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			urlField->setText(u"https://api.openai.com/v1/audio/transcriptions"_q);
			modelField->setText(u"whisper-1"_q);
		});
		Settings::AddButtonWithIcon(
			content,
			rpl::single(Tr(u"Clear local transcription cache"_q, u"Очистить локальный кэш расшифровок"_q)),
			st::settingsButtonNoIcon
		)->setClickedCallback([=] {
			ClearWhisperCache();
			controller->showToast(Tr(u"Whisper cache cleared"_q, u"Кэш расшифровок очищен"_q));
		});

		box->addButton(rpl::single(Tr(u"Save"_q, u"Сохранить"_q)), [=] {
			const auto url = urlField->getLastText().trimmed();
			const auto key = keyField->getLastText().trimmed();
			const auto model = modelField->getLastText().trimmed();
			Config::Instance().update([&](ConfigData &d) {
				if (!url.isEmpty()) d.whisperBaseUrl = url;
				d.whisperApiKey = key;
				if (!model.isEmpty()) d.whisperModel = model;
				if (!key.isEmpty()) d.whisperTranscribeEnabled = true;
			});
			controller->showToast(Tr(u"Whisper settings saved"_q, u"Настройки Whisper сохранены"_q));
			box->closeBox();
		});
		box->addButton(rpl::single(Tr(u"Cancel"_q, u"Отмена"_q)), [=] {
			box->closeBox();
		});
	}));
}

void ConvertAndSendAsVoice(
		not_null<Window::SessionController*> controller,
		not_null<History*> history,
		const QString &sourcePath) {
	if (sourcePath.isEmpty() || !QFileInfo::exists(sourcePath)) {
		controller->showToast(Tr(u"Audio file not found"_q, u"Аудиофайл не найден"_q));
		return;
	}
	controller->showToast(Tr(
		u"Converting audio to OGG/Opus voice..."_q,
		u"Конвертация аудио в голосовое OGG/Opus..."_q));

	const auto weakCtrl = base::make_weak(controller);
	const auto peerId = history->peer->id;
	crl::async([=] {
		auto converted = ConvertFileToOggOpus(sourcePath);
		crl::on_main([=, converted = std::move(converted)]() mutable {
			const auto ctrl = weakCtrl.get();
			if (!ctrl) return;
			if (!converted.error.isEmpty() || converted.oggBytes.isEmpty()) {
				ctrl->showToast(Tr(u"Conversion failed: "_q, u"Ошибка конвертации: "_q)
					+ converted.error);
				return;
			}
			const auto hist = ctrl->session().data().history(peerId);
			Api::SendAction action(hist);
			ctrl->session().api().sendVoiceMessage(
				std::move(converted.oggBytes),
				std::move(converted.waveform),
				converted.durationMs,
				false,
				nullptr,
				action);
			ctrl->showToast(Tr(u"Voice message sent!"_q, u"Голосовое сообщение отправлено!"_q));
		});
	});
}

void ConvertAndSendAsRound(
		not_null<Window::SessionController*> controller,
		not_null<History*> history,
		const QString &sourcePath) {
	if (sourcePath.isEmpty() || !QFileInfo::exists(sourcePath)) {
		controller->showToast(Tr(u"Video file not found"_q, u"Видеофайл не найден"_q));
		return;
	}
	controller->showToast(Tr(
		u"Converting video to 1:1 round video note..."_q,
		u"Конвертация видео в кружок 1:1 (384×384)..."_q));

	const auto weakCtrl = base::make_weak(controller);
	const auto peerId = history->peer->id;
	crl::async([=] {
		auto converted = ConvertFileToRoundMp4(sourcePath);
		crl::on_main([=, converted = std::move(converted)]() mutable {
			const auto ctrl = weakCtrl.get();
			if (!ctrl) return;
			if (!converted.error.isEmpty() || converted.mp4Bytes.isEmpty()) {
				ctrl->showToast(Tr(u"Conversion failed: "_q, u"Ошибка конвертации: "_q)
					+ converted.error);
				return;
			}
			const auto hist = ctrl->session().data().history(peerId);
			Api::SendAction action(hist);
			ctrl->session().api().sendVoiceMessage(
				std::move(converted.mp4Bytes),
				{},
				converted.durationMs,
				true,
				nullptr,
				action);
			ctrl->showToast(Tr(u"Round video note sent!"_q, u"Видеокружок отправлен!"_q));
		});
	});
}

void PickAndSendAsVoice(
		not_null<Window::SessionController*> controller,
		not_null<History*> history) {
	const auto startDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
	const auto path = QFileDialog::getOpenFileName(
		nullptr,
		Tr(u"Select Audio to Send as Voice"_q, u"Выберите аудио для отправки голосовым"_q),
		startDir,
		u"Audio (*.mp3 *.wav *.ogg *.opus *.m4a *.flac *.aac *.wma);;All (*.*)"_q);
	if (!path.isEmpty()) {
		ConvertAndSendAsVoice(controller, history, path);
	}
}

void PickAndSendAsRound(
		not_null<Window::SessionController*> controller,
		not_null<History*> history) {
	const auto startDir = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
	const auto path = QFileDialog::getOpenFileName(
		nullptr,
		Tr(u"Select Video to Send as Round Note"_q, u"Выберите видео для отправки кружком"_q),
		startDir,
		u"Video (*.mp4 *.mov *.mkv *.webm *.avi);;All (*.*)"_q);
	if (!path.isEmpty()) {
		ConvertAndSendAsRound(controller, history, path);
	}
}

} // namespace Helix
