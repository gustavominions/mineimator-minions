#include "Generated/Scripts.hpp"

#include "Asset/Sound.hpp"
#include "Library/AudioClipTiming.hpp"
#include "Asset/Surface.hpp"
#include "AppHandler.hpp"
#include <limits>
#include <memory>
#include <QElapsedTimer>
#include <QCryptographicHash>
#include <QJsonObject>

extern "C"
{
	#include <libavutil/channel_layout.h>
	#include <libavutil/mathematics.h>
	#include <libavcodec/avcodec.h>
	#include <libavformat/avformat.h>
	#include <libswscale/swscale.h>
}

#define INPUT_PIXEL_FORMAT					AV_PIX_FMT_RGBA
#define STREAM_VIDEO_PIXEL_FORMAT			AV_PIX_FMT_YUV420P

#define STREAM_AUDIO_BIT_RATE				320000
#define STREAM_AUDIO_SAMPLE_RATE			44100
#define STREAM_AUDIO_FRAME_SIZE				1152
#define STREAM_AUDIO_SAMPLE_FORMAT_MOVIE	AV_SAMPLE_FMT_FLTP
#define STREAM_AUDIO_CHANNELS				2

namespace CppProject
{
	IntType videoWidth, videoHeight, videoBitRate, videoFrameRate;
	BoolType audioEnabled;

	struct MovieSound
	{
		Sound* sound;
		AudioClipTiming timing;
		RealType volume;
		IntType timelineId = 0;
		BoolType plane = false;
		RealType firstFrame = 0;
		RealType videoDuration = 0;
	};

	struct MovieSession
	{
		MovieSession() = default;
		MovieSession(const MovieSession&) = delete;
		MovieSession& operator=(const MovieSession&) = delete;

		~MovieSession()
		{
			Close();
		}

		int Close()
		{
			av_packet_free(&packet);
			av_frame_free(&videoFrame);
			av_frame_free(&audioFrame);
			sws_freeContext(videoSwsContext);
			videoSwsContext = nullptr;
			avcodec_free_context(&videoCodecContext);
			avcodec_free_context(&audioCodecContext);

			int result = 0;
			if (outContext)
			{
				if (outContext->pb)
					result = avio_closep(&outContext->pb);

				avformat_free_context(outContext);
				outContext = nullptr;
			}

			videoStream = audioStream = nullptr;
			videoFrameData.reset();
			movieSounds.clear();
			return result;
		}

		AVFormatContext* outContext = nullptr;
		AVStream* videoStream = nullptr;
		AVStream* audioStream = nullptr;
		AVCodecContext* videoCodecContext = nullptr;
		AVCodecContext* audioCodecContext = nullptr;
		SwsContext* videoSwsContext = nullptr;
		AVFrame* videoFrame = nullptr;
		AVFrame* audioFrame = nullptr;
		AVPacket* packet = nullptr;
		std::unique_ptr<uchar[]> videoFrameData;
		QVector<MovieSound> movieSounds;
		IntType videoFrameNum = 0, audioFrameNum = 0;
		AVRational audioTimeBase = { 0, 1 };
	};

	static std::unique_ptr<MovieSession> movie;

	static bool NativeMixerMeasure = false, NativeMixerLegacy = false;
	static QCryptographicHash NativeMixerHash(QCryptographicHash::Sha256);
	static qint64 NativeMixerNs = 0, NativeMixerFrames = 0, NativeMixerPairs = 0, NativeMixerSaturated = 0, NativeMixerPlaneFrames = 0;

	void NativeMixerBegin(bool measure, bool legacy)
	{
		NativeMixerMeasure = measure;
		NativeMixerLegacy = legacy;
		NativeMixerHash.reset();
		NativeMixerNs = NativeMixerFrames = NativeMixerPairs = NativeMixerSaturated = NativeMixerPlaneFrames = 0;
	}

	QJsonObject NativeMixerMetrics()
	{
		return QJsonObject{{"mix_ms", NativeMixerNs / 1000000.0},
			{"frames", NativeMixerFrames}, {"pairs", NativeMixerPairs},
			{"saturated", NativeMixerSaturated}, {"plane_frames", NativeMixerPlaneFrames},
			{"pcm_sha256", QString::fromLatin1(NativeMixerHash.result().toHex())}};
	}

	static AVFrame* PrepareVideoFrame(MovieSession& session)
	{
		AVFrame* frame = session.videoFrame;
		if (!av_frame_is_writable(frame))
		{
			av_frame_unref(frame);
			frame->format = session.videoCodecContext->pix_fmt;
			frame->width = session.videoCodecContext->width;
			frame->height = session.videoCodecContext->height;

			if (av_frame_get_buffer(frame, 0) < 0)
				throw "av_frame_get_buffer failed";
		}

		return frame;
	}

	static AVFrame* PrepareAudioFrame(MovieSession& session)
	{
		AVFrame* frame = session.audioFrame;
		if (!av_frame_is_writable(frame))
		{
			av_frame_unref(frame);
			frame->nb_samples = session.audioCodecContext->frame_size;
			frame->format = STREAM_AUDIO_SAMPLE_FORMAT_MOVIE;
			av_channel_layout_default(&frame->ch_layout, STREAM_AUDIO_CHANNELS);
			frame->sample_rate = STREAM_AUDIO_SAMPLE_RATE;

			if (av_frame_get_buffer(frame, 0) < 0)
				throw "av_frame_get_buffer failed";
		}

		return frame;
	}

	RealType lib_movie_init()
	{
		// Do nothing
		return 0;
	}

	RealType lib_movie_audio_file_decode(StringType, StringType)
	{
		// Unused
		return 0;
	}

	RealType lib_movie_set(RealType width, RealType height, RealType bitRate, RealType frameRate, RealType audio)
	{
		if (movie)
			return -1;

		if (!(width >= 1 && width <= std::numeric_limits<int>::max() &&
			height >= 1 && height <= std::numeric_limits<int>::max() &&
			frameRate >= 1 && frameRate <= std::numeric_limits<int>::max() &&
			bitRate >= 0 && bitRate < std::numeric_limits<IntType>::max() / 5.0))
		{
			videoWidth = videoHeight = videoBitRate = videoFrameRate = 0;
			return -1;
		}

		videoWidth = width;
		videoHeight = height;
		videoBitRate = bitRate;
		videoFrameRate = frameRate;
		audioEnabled = audio > 0.0;

		return 0;
	}

	RealType lib_movie_start(StringType outFile, StringType outFormat)
	{
		if (movie)
			return -1;

		try
		{
			auto session = std::make_unique<MovieSession>();
			std::string outFileStd = outFile.ToStdString();
			std::string outFormatStd = outFormat.ToStdString();

			if (videoWidth <= 0 || videoHeight <= 0 || videoFrameRate <= 0 ||
				videoWidth > std::numeric_limits<int>::max() / 4 ||
				videoHeight > std::numeric_limits<int>::max() ||
				videoFrameRate > std::numeric_limits<int>::max() ||
				videoWidth * videoHeight > std::numeric_limits<int>::max() / 4)
				throw "invalid video dimensions or frame rate";

			// Find format
			const AVOutputFormat* outFmt = av_guess_format(outFormatStd.c_str(), 0, 0);
			if (!outFmt)
				throw "av_guess_format failed";

			// Allocate the output media context
			if (avformat_alloc_output_context2(&session->outContext, outFmt, 0, 0) < 0 || !session->outContext)
				throw "avformat_alloc_output_context2 failed";

			// Find video encoder
			const AVCodec* videoCodec = avcodec_find_encoder(session->outContext->oformat->video_codec);
			if (!videoCodec)
				throw "avcodec_find_encoder failed";

			DEBUG("Encoder: " + QString(videoCodec->long_name));

			// Start video stream
			session->videoStream = avformat_new_stream(session->outContext, videoCodec);
			if (!session->videoStream)
				throw "avformat_new_stream failed";

			session->videoStream->id = 0;
			session->videoStream->codecpar->width = videoWidth;
			session->videoStream->codecpar->height = videoHeight;
			session->videoStream->codecpar->codec_id = videoCodec->id;
			session->videoStream->codecpar->codec_type = videoCodec->type;
			session->videoStream->avg_frame_rate = { (int)videoFrameRate, 1 };
			
			// Setup context
			session->videoCodecContext = avcodec_alloc_context3(videoCodec);
			if (!session->videoCodecContext)
				throw "avcodec_alloc_context3 failed";

			session->videoCodecContext->bit_rate = videoBitRate * 5;
			session->videoCodecContext->width = videoWidth;
			session->videoCodecContext->height = videoHeight;
			session->videoCodecContext->time_base = { 1, (int)videoFrameRate };
			session->videoCodecContext->framerate = { (int)videoFrameRate, 1 };
			session->videoCodecContext->pix_fmt = STREAM_VIDEO_PIXEL_FORMAT;
			session->videoCodecContext->gop_size = 12;
			if (session->outContext->oformat->flags & AVFMT_GLOBALHEADER)
				session->videoCodecContext->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

			// Open the codec
			AVDictionary* opt = nullptr;
			int result = av_dict_set(&opt, "tune", "zerolatency", 0);
			if (result >= 0)
				result = avcodec_open2(session->videoCodecContext, videoCodec, &opt);

			av_dict_free(&opt);
			if (result < 0)
				throw "video codec setup failed";

			if (avcodec_parameters_from_context(session->videoStream->codecpar, session->videoCodecContext) < 0)
				throw "avcodec_parameters_from_context failed";

			// Scaling context
			session->videoSwsContext = sws_getContext(videoWidth, videoHeight, INPUT_PIXEL_FORMAT,
											 videoWidth, videoHeight, STREAM_VIDEO_PIXEL_FORMAT,
											 SWS_BILINEAR, nullptr, nullptr, nullptr);
			if (!session->videoSwsContext)
				throw "sws_getContext failed";

			session->videoFrameData.reset(new uchar[videoWidth * videoHeight * 4]);

			if (audioEnabled)
			{
				// Find audio encoder
				const AVCodec* audioCodec = avcodec_find_encoder(session->outContext->oformat->audio_codec);
				if (!audioCodec)
					throw "avcodec_find_encoder failed";

				// Start audio stream
				session->audioStream = avformat_new_stream(session->outContext, audioCodec);
				if (!session->audioStream)
					throw "avformat_new_stream failed";
				
				session->audioStream->id = 1;
				session->audioStream->codecpar->sample_rate = STREAM_AUDIO_SAMPLE_RATE;
				session->audioStream->codecpar->frame_size = STREAM_AUDIO_FRAME_SIZE;
				session->audioStream->codecpar->codec_id = audioCodec->id;
				session->audioStream->codecpar->codec_type = audioCodec->type;

				// Setup context
				session->audioCodecContext = avcodec_alloc_context3(audioCodec);
				if (!session->audioCodecContext)
					throw "avcodec_alloc_context3 failed";

				session->audioCodecContext->sample_fmt = STREAM_AUDIO_SAMPLE_FORMAT_MOVIE;
				session->audioCodecContext->sample_rate = STREAM_AUDIO_SAMPLE_RATE;
				session->audioCodecContext->bit_rate = STREAM_AUDIO_BIT_RATE;
				
				av_channel_layout_default(&session->audioCodecContext->ch_layout, STREAM_AUDIO_CHANNELS);
				
				if (session->outContext->oformat->flags & AVFMT_GLOBALHEADER)
					session->audioCodecContext->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

				// Open the codec
				if (avcodec_open2(session->audioCodecContext, audioCodec, nullptr) < 0)
					throw "avcodec_open2 failed";

				if (session->audioCodecContext->frame_size <= 0)
					throw "invalid audio frame size";

				session->audioTimeBase = { session->audioCodecContext->frame_size, STREAM_AUDIO_SAMPLE_RATE };

				if (avcodec_parameters_from_context(session->audioStream->codecpar, session->audioCodecContext) < 0)
					throw "avcodec_parameters_from_context failed";
			}

			session->packet = av_packet_alloc();
			session->videoFrame = av_frame_alloc();
			if (!session->packet || !session->videoFrame)
				throw "frame or packet allocation failed";

			PrepareVideoFrame(*session);
			if (audioEnabled)
			{
				session->audioFrame = av_frame_alloc();
				if (!session->audioFrame)
					throw "av_frame_alloc failed";

				PrepareAudioFrame(*session);
			}

			// Open the output file
			if (avio_open(&session->outContext->pb, outFileStd.c_str(), AVIO_FLAG_WRITE) < 0)
				throw "avio_open failed";

			// Write the stream header, if any
			if (avformat_write_header(session->outContext, nullptr) < 0)
				throw "avformat_write_header failed";

			movie = std::move(session);
			return 0;
		}
		catch (const char* err)
		{
			log({ err });
			WARNING(err);

			return -1;
		}
		catch (const std::bad_alloc&)
		{
			WARNING("movie allocation failed");
			return -1;
		}
	}

	RealType lib_movie_audio_file_add(StringType)
	{
		if (Sound* sound = FindSound(global::_app->exportmovie_current_sound))
			return sound->id;

		return -1;
	}

	RealType lib_movie_audio_sound_add(RealType id, RealType time, RealType volume, RealType pitch, RealType start, RealType end)
	{
		if (!movie || !movie->audioCodecContext)
			return 0.0;

		AudioClipTiming timing;
		if (!MakeAudioClipTiming(time, start, end, pitch, STREAM_AUDIO_SAMPLE_RATE, timing))
			return -1;
		movie->movieSounds.append(MovieSound{
			FindSound(id),
			timing,
			volume,
			global::_app->exportmovie_current_timeline
		});

		return 0.0;
	}

	void movie_audio_plane_add(IntType timelineId, IntType soundId, RealType firstFrame, RealType duration)
	{
		if (!movie || !movie->audioCodecContext)
			return;
		if (Sound* sound = FindSound(soundId))
			movie->movieSounds.append(MovieSound{ sound, {}, 1, timelineId, true, firstFrame, duration });
	}

	static void Encode(MovieSession& session, AVCodecContext* context, AVFrame* frame, AVStream* stream)
	{
		AVPacket* packet = session.packet;
		if (avcodec_send_frame(context, frame) < 0)
			throw "avcodec_send_frame failed";

		while (true)
		{
			switch (avcodec_receive_packet(context, packet))
			{
				case 0:
				{
					av_packet_rescale_ts(packet, context->time_base, stream->time_base);
					packet->stream_index = stream->index;

					if (av_interleaved_write_frame(session.outContext, packet) < 0)
						throw "av_interleaved_write_frame failed";

					break;
				}

				case AVERROR(EAGAIN):
				case AVERROR_EOF:
					return;

				default:
					throw "avcodec_receive_packet failed";
			}
		}
	}

	RealType lib_movie_frame(StringType)
	{
		if (!movie)
			return -1;

		try
		{
			MovieSession& session = *movie;
			Surface* surface = FindSurface(global::_app->export_surface);
			if (!surface || !surface->frameBuffer || !session.videoFrameData || !session.videoCodecContext || !session.videoSwsContext ||
				surface->size.width() != videoWidth || surface->size.height() != videoHeight ||
				session.videoCodecContext->width != videoWidth || session.videoCodecContext->height != videoHeight ||
				surface->frameBuffer->size != surface->size)
				throw "invalid export surface";

			if (audioEnabled && (!session.audioCodecContext || !session.audioStream || session.audioCodecContext->frame_size <= 0))
				throw "invalid audio stream";

			AVFrame* videoFrame = PrepareVideoFrame(session);
			videoFrame->pts = session.videoFrameNum++;

			// Convert surface into frame
			surface->frameBuffer->CopyColorData(session.videoFrameData.get());
			uint8_t* inData[1] = { session.videoFrameData.get() }; // RGBA have one plane
			int inLinesize[1] = { 4 * (int)videoWidth }; // RGBA stride
			if (sws_scale(session.videoSwsContext, inData, inLinesize, 0, videoHeight, videoFrame->data, videoFrame->linesize) != videoHeight)
				throw "sws_scale failed";
			
			// Submit frame and encode
			Encode(session, session.videoCodecContext, videoFrame, session.videoStream);

			// Write interleaved audio
			while (audioEnabled && av_compare_ts(session.videoFrameNum, session.videoCodecContext->time_base, session.audioFrameNum, session.audioTimeBase) > 0)
			{
				AVFrame* audioFrame = PrepareAudioFrame(session);

				struct FrameSound
				{
					const int16_t* data;
					IntType samples;
					AudioClipWindow clip;
					BoolType plane, spatial, loop = false;
					RealType firstSecond = 0, start = 0, duration = 0;
					float gain[2];
				};
				QVector<FrameSound> frameSounds;
				IntType frameSize = session.audioCodecContext->frame_size;
				IntType frameStart = session.audioFrameNum * frameSize;
				RealType projectStart = 0;
				BoolType hasPlane = false;

				for (const MovieSound& sound : session.movieSounds)
				{
					if (!sound.sound || sound.sound->samples <= 0 ||
						sound.sound->samples > sound.sound->pcm.size() / (2 * IntType(sizeof(int16_t))))
						continue;

					FrameSound entry;
					entry.data = (const int16_t*)sound.sound->pcm.constData();
					entry.samples = sound.sound->samples;
					entry.plane = sound.plane;
					RealType volume = sound.volume;
					obj_timeline* timeline;

					if (entry.plane)
					{
						timeline = ObjTypeOpt(obj_timeline, sound.timelineId);
						if (!timeline || !timeline->value_inherit[e_value_VISIBLE] || sound.videoDuration <= 0)
							continue;

						if (!hasPlane)
						{
							projectStart = (RealType)global::_app->exportmovie_marker_start / global::_app->project_tempo;
							hasPlane = true;
						}

						entry.firstSecond = sound.firstFrame / global::_app->project_tempo;
						entry.start = timeline->video_start;
						entry.duration = sound.videoDuration;
						entry.loop = timeline->video_loop;
						volume = timeline->video_volume;
					}
					else
					{
						entry.clip = GetAudioClipWindow(sound.timing, entry.samples, frameStart, frameSize);
						if (entry.clip.first >= entry.clip.last)
							continue;

						timeline = ObjTypeOpt(obj_timeline, sound.timelineId);
					}

					entry.spatial = timeline && (entry.plane ? timeline->video_spatial : timeline->audio_spatial);
					VecType spatial = entry.spatial ? SpatialAudioGains(timeline) : VecType(1, 0);
					for (IntType c = 0; c < 2; c++)
					{
						RealType channelVolume = volume;
						if (entry.spatial)
							channelVolume *= std::sqrt(std::max(0.0, (c == 0 ? 1 - spatial.y : 1 + spatial.y) * 0.5));

						entry.gain[c] = (float)(channelVolume * spatial.x);
					}

					frameSounds.append(entry);
				}

				QElapsedTimer mixerTimer;
				if (NativeMixerMeasure)
					mixerTimer.start();
				if (NativeMixerLegacy)
				{
					float* left = (float*)audioFrame->data[0];
					float* right = (float*)audioFrame->data[1];
					for (IntType s = 0; s < frameSize; s++)
					{
						float dstLeft = 0.f, dstRight = 0.f;
						RealType projectSeconds = hasPlane ? projectStart + (RealType)(frameStart + s) / STREAM_AUDIO_SAMPLE_RATE : 0;
						for (const FrameSound& sound : frameSounds)
						{
							RealType sample;
							if (sound.plane)
							{
								RealType elapsed = projectSeconds - sound.firstSecond;
								RealType seconds = sound.start + elapsed;
								if (elapsed < 0 || (!sound.loop && seconds >= sound.duration))
									continue;
								if (sound.loop)
									seconds = std::fmod(seconds, sound.duration);

								sample = seconds * STREAM_AUDIO_SAMPLE_RATE;
							}
							else
								sample = sound.clip.SourceSample(s);

							if (!(sample > -1 && sample < sound.samples))
								continue;

							IntType srcSample = IntType(sample) * 2;
							float srcLeft, srcRight;
							if (sound.spatial)
								srcLeft = srcRight = ((float)sound.data[srcSample] + sound.data[srcSample + 1]) / (2 * sample_max);
							else
							{
								srcLeft = (float)sound.data[srcSample] / sample_max;
								srcRight = (float)sound.data[srcSample + 1] / sample_max;
							}

							dstLeft = std::clamp(dstLeft + srcLeft * sound.gain[0], -1.f, 1.f);
							dstRight = std::clamp(dstRight + srcRight * sound.gain[1], -1.f, 1.f);
						}

						left[s] = dstLeft;
						right[s] = dstRight;
					}

				}
				else
				{
					float* left = (float*)audioFrame->data[0];
					float* right = (float*)audioFrame->data[1];
					std::fill_n(left, frameSize, 0.f);
					std::fill_n(right, frameSize, 0.f);
					for (const FrameSound& sound : frameSounds)
					{
						const IntType first = sound.plane ? 0 : sound.clip.first;
						const IntType last = sound.plane ? frameSize : sound.clip.last;
						for (IntType s = first; s < last; ++s)
						{
							RealType sample;
							if (sound.plane)
							{
								RealType projectSeconds = projectStart + (RealType)(frameStart + s) / STREAM_AUDIO_SAMPLE_RATE;
								RealType elapsed = projectSeconds - sound.firstSecond;
								RealType seconds = sound.start + elapsed;
								if (elapsed < 0 || (!sound.loop && seconds >= sound.duration))
									continue;
								if (sound.loop)
									seconds = std::fmod(seconds, sound.duration);

								sample = seconds * STREAM_AUDIO_SAMPLE_RATE;
							}
							else
								sample = sound.clip.SourceSample(s);

							if (!(sample > -1 && sample < sound.samples))
								continue;

							IntType srcSample = IntType(sample) * 2;
							float srcLeft, srcRight;
							if (sound.spatial)
								srcLeft = srcRight = ((float)sound.data[srcSample] + sound.data[srcSample + 1]) / (2 * sample_max);
							else
							{
								srcLeft = (float)sound.data[srcSample] / sample_max;
								srcRight = (float)sound.data[srcSample + 1] / sample_max;
							}

							left[s] = std::clamp(left[s] + srcLeft * sound.gain[0], -1.f, 1.f);
							right[s] = std::clamp(right[s] + srcRight * sound.gain[1], -1.f, 1.f);
						}
					}

				}
				if (NativeMixerMeasure)
				{
					NativeMixerNs += mixerTimer.nsecsElapsed();
					++NativeMixerFrames;
					if (hasPlane) ++NativeMixerPlaneFrames;
					for (const FrameSound& sound : frameSounds)
						NativeMixerPairs += NativeMixerLegacy || sound.plane ? frameSize : sound.clip.last - sound.clip.first;
					const float* left = (const float*)audioFrame->data[0];
					const float* right = (const float*)audioFrame->data[1];
					for (IntType s = 0; s < frameSize; ++s)
						NativeMixerSaturated += (std::abs(left[s]) == 1.f) + (std::abs(right[s]) == 1.f);
					NativeMixerHash.addData(reinterpret_cast<const char*>(left), int(frameSize * sizeof(float)));
					NativeMixerHash.addData(reinterpret_cast<const char*>(right), int(frameSize * sizeof(float)));
				}

				audioFrame->pts = av_rescale_q(session.audioFrameNum++, session.audioTimeBase, session.audioCodecContext->time_base);

				// Submit frame and encode
				Encode(session, session.audioCodecContext, audioFrame, session.audioStream);
			}

			return 0;
		}
		catch (const char* err)
		{
			log({ err });
			WARNING(err);

			return -1;
		}
		catch (const std::bad_alloc&)
		{
			WARNING("movie allocation failed");
			return -1;
		}
		catch (const QString& err)
		{
			WARNING(err);
			return -1;
		}
	}

	RealType lib_movie_done()
	{
		auto session = std::move(movie);
		if (!session)
			return 0;

		try
		{
			Encode(*session, session->videoCodecContext, nullptr, session->videoStream);
			if (session->audioCodecContext)
				Encode(*session, session->audioCodecContext, nullptr, session->audioStream);

			if (av_write_trailer(session->outContext) < 0)
				throw "av_write_trailer failed";

			if (session->Close() < 0)
				throw "avio_close failed";

			return 0;
		}
		catch (const char* err)
		{
			log({ err });
			WARNING(err);

			return -1;
		}
	}
}
