#include "Video.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <cstdio>
#include <QFileInfo>

extern "C"
{
	#include <libavcodec/avcodec.h>
	#include <libavformat/avformat.h>
	#include <libswscale/swscale.h>
}

namespace CppProject
{
	Video::Video(const QString& filename)
	{
		QByteArray path = filename.toUtf8();
		const QFileInfo info(filename);
		std::fprintf(stderr, "VIDEO_DIAG path=%s exists=%d size=%lld mov=%d h264=%d\n", path.constData(), int(info.isFile()), static_cast<long long>(info.size()), av_find_input_format("mov") != nullptr, avcodec_find_decoder(AV_CODEC_ID_H264) != nullptr);
		const int opened = avformat_open_input(&format, path.constData(), nullptr, nullptr);
		const int inspected = opened < 0 ? opened : avformat_find_stream_info(format, nullptr);
		std::fprintf(stderr, "VIDEO_DIAG open=%d stream_info=%d streams=%u\n", opened, inspected, format ? format->nb_streams : 0);
		if (opened < 0 || inspected < 0)
		{
			error = "Could not open video";
			return;
		}

		const AVCodec* decoder = nullptr;
		stream = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
		hasAudio = av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) >= 0;
		std::fprintf(stderr, "VIDEO_DIAG stream=%d decoder=%s audio=%d\n", stream, decoder ? decoder->name : "none", int(hasAudio));
		if (stream < 0 || !decoder)
		{
			error = "No supported video stream";
			return;
		}

		AVStream* input = format->streams[stream];
		if (input->duration != AV_NOPTS_VALUE)
			duration = input->duration * av_q2d(input->time_base);
		else if (format->duration != AV_NOPTS_VALUE)
			duration = (double)format->duration / AV_TIME_BASE;

		codec = avcodec_alloc_context3(decoder);
		const int params = codec ? avcodec_parameters_to_context(codec, input->codecpar) : -1;
		const int codecOpen = params < 0 ? params : avcodec_open2(codec, decoder, nullptr);
		std::fprintf(stderr, "VIDEO_DIAG duration=%.9f params=%d codec_open=%d\n", duration, params, codecOpen);
		if (!codec || params < 0 || codecOpen < 0 || !(duration > 0))
		{
			error = "Could not initialize video decoder or determine duration";
			return;
		}

		frame = av_frame_alloc();
		selected = av_frame_alloc();
		packet = av_packet_alloc();
		if (!frame || !selected || !packet)
		{
			error = "Could not allocate video decoder buffers";
			return;
		}
		valid = true;
	}

	Video::~Video()
	{
		sws_freeContext(scaler);
		av_packet_free(&packet);
		av_frame_free(&frame);
		av_frame_free(&selected);
		avcodec_free_context(&codec);
		avformat_close_input(&format);
	}

	bool Video::ReadFrame(double& seconds)
	{
		while (true)
		{
			int result = avcodec_receive_frame(codec, frame);
			if (result == 0)
			{
				AVStream* input = format->streams[stream];
				if (frame->best_effort_timestamp == AV_NOPTS_VALUE)
				{
					error = "Video frame has no timestamp";
					av_frame_unref(frame);
					return false;
				}
				if (frame->width <= 0 || frame->height <= 0 || !sws_isSupportedInput(static_cast<AVPixelFormat>(frame->format)))
				{
					error = "Could not convert video frame";
					av_frame_unref(frame);
					return false;
				}
				int64_t start = input->start_time == AV_NOPTS_VALUE ? 0 : input->start_time;
				seconds = (frame->best_effort_timestamp - start) * av_q2d(input->time_base);
				return true;
			}
			if (result == AVERROR_EOF)
				return false;
			if (result != AVERROR(EAGAIN))
			{
				error = "Could not decode video frame";
				return false;
			}

			if (!packetPending && !draining)
			{
				while (true)
				{
					result = av_read_frame(format, packet);
					if (result < 0)
					{
						if (result != AVERROR_EOF)
						{
							error = "Could not read video packet";
							return false;
						}
						draining = true;
						break;
					}
					if (packet->stream_index == stream)
					{
						packetPending = true;
						break;
					}
					av_packet_unref(packet);
				}
			}
			result = avcodec_send_packet(codec, packetPending ? packet : nullptr);
			if (result == AVERROR(EAGAIN))
				continue;
			av_packet_unref(packet);
			packetPending = false;
			if (result < 0 && result != AVERROR_EOF)
			{
				error = "Could not submit video packet";
				return false;
			}
			if (result == AVERROR_EOF)
				return false;
		}
	}

	bool Video::ConvertFrame(AVFrame* selected, QImage& output)
	{
		output = QImage(selected->width, selected->height, QImage::Format_RGBA8888);
		scaler = sws_getCachedContext(scaler, selected->width, selected->height, (AVPixelFormat)selected->format,
			selected->width, selected->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
		if (output.isNull() || !scaler)
		{
			error = "Could not allocate video texture";
			return false;
		}
		uint8_t* data[] = { output.bits(), nullptr, nullptr, nullptr };
		int stride[] = { output.bytesPerLine(), 0, 0, 0 };
		int rows = sws_scale(scaler, selected->data, selected->linesize, 0, selected->height, data, stride);
		if (rows != output.height())
		{
			error = "Could not convert video frame";
			return false;
		}
		return true;
	}

	bool Video::FrameAt(double seconds)
	{
		if (!valid || !std::isfinite(seconds))
			return false;
		seconds = std::clamp(seconds, 0.0, std::max(0.0, duration - 0.000001));
		if (currentTime < 0 || seconds < currentTime || seconds > currentTime + 1)
		{
			AVStream* input = format->streams[stream];
			int64_t start = input->start_time == AV_NOPTS_VALUE ? 0 : input->start_time;
			int64_t timestamp = start + (int64_t)(seconds / av_q2d(input->time_base));
			if (av_seek_frame(format, stream, timestamp, AVSEEK_FLAG_BACKWARD) < 0)
			{
				error = "Could not seek video";
				valid = false;
				return false;
			}
			avcodec_flush_buffers(codec);
			av_packet_unref(packet);
			packetPending = false;
			draining = false;
			currentTime = -1;
			nextTime = -1;
			av_frame_unref(frame);
			nextPending = false;
		}

		bool changed = false;
		while (true)
		{
			if (!nextPending)
			{
				if (!ReadFrame(nextTime))
				{
					if (!error.isEmpty())
						valid = false;
					break;
				}
				nextPending = true;
			}
			if ((changed || !image.isNull()) && currentTime >= 0 && nextTime > seconds)
				break;
			av_frame_unref(selected);
			av_frame_move_ref(selected, frame);
			nextPending = false;
			currentTime = nextTime;
			changed = true;
		}
		if (!changed)
			return false;
		QImage output;
		const bool converted = ConvertFrame(selected, output);
		av_frame_unref(selected);
		if (!converted)
		{
			valid = false;
			return false;
		}
		image = std::move(output);
		return true;
	}
}
