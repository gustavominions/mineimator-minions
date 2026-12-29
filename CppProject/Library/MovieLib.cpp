#include "Generated/Scripts.hpp"

#include "Asset/Sound.hpp"
#include "Asset/Surface.hpp"
#include "AppHandler.hpp"
#include <limits>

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
	// Media file output
	AVFormatContext* outContext;

	// Video
	IntType videoWidth, videoHeight, videoBitRate, videoFrameRate;
	AVStream* videoStream;
	AVCodecContext* videoCodecContext;
	IntType videoFrameNum;
	SwsContext* videoSwsContext;
	uchar* videoFrameData = nullptr;

	// Audio
	BoolType audioEnabled;
	AVStream* audioStream;
	AVCodec* audioCodec;
	AVCodecContext* audioCodecContext;
	AVRational audioTimeBase;
	IntType audioFrameNum;

	// Movie sound
	struct MovieSound
	{
		Sound* sound;
		IntType frame, start, end;
		RealType volume, pitch;
		IntType timelineId = 0;
		BoolType plane = false;
		RealType firstFrame = 0;
		RealType videoDuration = 0;
	};
	QVector<MovieSound*> movieSounds;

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
		videoWidth = width;
		videoHeight = height;
		videoBitRate = bitRate;
		videoFrameRate = frameRate;
		audioEnabled = audio > 0.0;

		return 0;
	}

	RealType lib_movie_start(StringType outFile, StringType outFormat)
	{
		std::string outFileStd = outFile.ToStdString();
		std::string outFormatStd = outFormat.ToStdString();
		
		try
		{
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
			avformat_alloc_output_context2(&outContext, outFmt, 0, 0);
			if (!outContext)
				throw "avformat_alloc_output_context2 failed";

			// Find video encoder
			const AVCodec* videoCodec = avcodec_find_encoder(outContext->oformat->video_codec);
			if (!videoCodec)
				throw "avcodec_find_encoder failed";

			DEBUG("Encoder: " + QString(videoCodec->long_name));

			// Start video stream
			videoStream = avformat_new_stream(outContext, videoCodec);
			if (!videoStream)
				throw "avformat_new_stream failed";

			videoStream->id = 0;
			videoStream->codecpar->width = videoWidth;
			videoStream->codecpar->height = videoHeight;
			videoStream->codecpar->codec_id = videoCodec->id;
			videoStream->codecpar->codec_type = videoCodec->type;
			videoStream->avg_frame_rate = { (int)videoFrameRate, 1 };
			
			// Setup context
			videoCodecContext = avcodec_alloc_context3(videoCodec);
			videoCodecContext->bit_rate = videoBitRate * 5;
			videoCodecContext->width = videoWidth;
			videoCodecContext->height = videoHeight;
			videoCodecContext->time_base = { 1, (int)videoFrameRate };
			videoCodecContext->framerate = { (int)videoFrameRate, 1 };
			videoCodecContext->pix_fmt = STREAM_VIDEO_PIXEL_FORMAT;
			videoCodecContext->gop_size = 12;
			if (outContext->oformat->flags & AVFMT_GLOBALHEADER)
				videoCodecContext->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

			// Open the codec
			AVDictionary* opt = NULL;
			av_dict_set(&opt, "tune", "zerolatency", 0);
			if (avcodec_open2(videoCodecContext, videoCodec, &opt) < 0)
				throw "avcodec_open2 failed";

			videoFrameNum = 0;
			avcodec_parameters_from_context(videoStream->codecpar, videoCodecContext);

			// Scaling context
			videoSwsContext = sws_getContext(videoWidth, videoHeight, INPUT_PIXEL_FORMAT,
											 videoWidth, videoHeight, STREAM_VIDEO_PIXEL_FORMAT,
											 SWS_BILINEAR, nullptr, nullptr, nullptr);
			if (!videoSwsContext)
				throw "sws_getContext failed";

			deleteArrayAndReset(videoFrameData);
			videoFrameData = new uchar[videoWidth * videoHeight * 4];

			if (audioEnabled)
			{
				// Find audio encoder
				const AVCodec* audioCodec = avcodec_find_encoder(outContext->oformat->audio_codec);
				if (!audioCodec)
					throw "avcodec_find_encoder failed";

				// Start audio stream
				audioStream = avformat_new_stream(outContext, audioCodec);
				if (!audioStream)
					throw "avformat_new_stream failed";
				
				audioStream->id = 1;
				audioStream->codecpar->sample_rate = STREAM_AUDIO_SAMPLE_RATE;
				audioStream->codecpar->frame_size = STREAM_AUDIO_FRAME_SIZE;
				audioStream->codecpar->codec_id = audioCodec->id;
				audioStream->codecpar->codec_type = audioCodec->type;

				// Setup context
				audioCodecContext = avcodec_alloc_context3(audioCodec);
				audioCodecContext->sample_fmt = STREAM_AUDIO_SAMPLE_FORMAT_MOVIE;
				audioCodecContext->sample_rate = STREAM_AUDIO_SAMPLE_RATE;
				audioCodecContext->bit_rate = STREAM_AUDIO_BIT_RATE;
				
				av_channel_layout_default(&audioCodecContext->ch_layout, STREAM_AUDIO_CHANNELS);
				
				if (outContext->oformat->flags & AVFMT_GLOBALHEADER)
					audioCodecContext->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

				// Open the codec
				if (avcodec_open2(audioCodecContext, audioCodec, nullptr) < 0)
					throw "avcodec_open2 failed";

				audioFrameNum = 0;
				audioTimeBase = { audioCodecContext->frame_size, STREAM_AUDIO_SAMPLE_RATE };
				
				avcodec_parameters_from_context(audioStream->codecpar, audioCodecContext);
			}

			// Open the output file
			if (avio_open(&outContext->pb, outFileStd.c_str(), AVIO_FLAG_WRITE) < 0)
				throw "avio_open failed";

			// Write the stream header, if any
			if (avformat_write_header(outContext, nullptr) < 0)
				throw "avformat_write_header failed";

			return 0;
		}
		catch (const char* err)
		{
			log({ err });
			WARNING(err);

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
		if (!audioEnabled)
			return 0.0;

		movieSounds.append(
			new MovieSound({
				FindSound(id),
				av_rescale_q(time * 1000, { 1, 1000 }, audioTimeBase),
				av_rescale_q(start * 1000, { 1, 1000 }, audioTimeBase),
				av_rescale_q(end * 1000, { 1, 1000 }, audioTimeBase),
				volume,
				pitch,
				global::_app->exportmovie_current_timeline
			})
		);

		return 0.0;
	}

	void movie_audio_plane_add(IntType timelineId, IntType soundId, RealType firstFrame, RealType duration)
	{
		if (!audioEnabled)
			return;
		if (Sound* sound = FindSound(soundId))
			movieSounds.append(new MovieSound({ sound, 0, 0, 0, 1, 1, timelineId, true, firstFrame, duration }));
	}

	void Encode(AVCodecContext* context, AVFrame* frame, AVStream* stream)
	{
		AVPacket* packet = av_packet_alloc();
		if (!packet)
			throw "av_packet_alloc failed";

		// Send in a frame, a nullptr will enable flush mode
		if (avcodec_send_frame(context, frame) < 0)
			throw "avcodec_send_frame failed";

		// Encode a submitted video or audio frame to the stream
		while (true)
		{
			switch (avcodec_receive_packet(context, packet))
			{
				case 0:
				{
					av_packet_rescale_ts(packet, context->time_base, stream->time_base);
					packet->stream_index = stream->index;

					if (av_interleaved_write_frame(outContext, packet) < 0)
						throw "av_interleaved_write_frame failed";
					
					break;
				}

				case AVERROR(EAGAIN):
				case AVERROR_EOF:
					av_packet_free(&packet);
					return;

				default:
					throw "avcodec_receive_packet failed";
			}
		}

		av_packet_free(&packet);
	}

	RealType lib_movie_frame(StringType)
	{
		try
		{
			Surface* surface = FindSurface(global::_app->export_surface);
			if (!surface || !surface->frameBuffer || !videoFrameData || !videoCodecContext || !videoSwsContext ||
				surface->size.width() != videoWidth || surface->size.height() != videoHeight ||
				videoCodecContext->width != videoWidth || videoCodecContext->height != videoHeight ||
				surface->frameBuffer->size != surface->size)
				throw "invalid export surface";

			if (audioEnabled && (!audioCodecContext || !audioStream || audioCodecContext->frame_size <= 0))
				throw "invalid audio stream";

			// Allocate and init frame
			AVFrame* videoFrame = av_frame_alloc();
			if (!videoFrame)
				throw "av_frame_alloc failed";

			videoFrame->pts = videoFrameNum++;
			videoFrame->format = videoCodecContext->pix_fmt;
			videoFrame->width = videoCodecContext->width;
			videoFrame->height = videoCodecContext->height;

			if (av_frame_get_buffer(videoFrame, 0) < 0)
				throw "av_frame_get_buffer failed";

			// Convert surface into frame
			surface->frameBuffer->CopyColorData(videoFrameData);
			uint8_t* inData[1] = { videoFrameData }; // RGBA have one plane
			int inLinesize[1] = { 4 * (int)videoWidth }; // RGBA stride
			sws_scale(videoSwsContext, inData, inLinesize, 0, videoHeight, videoFrame->data, videoFrame->linesize);
			
			// Submit frame and encode
			Encode(videoCodecContext, videoFrame, videoStream);

			// Cleanup video
			av_frame_free(&videoFrame);

			// Write interleaved audio
			while (audioEnabled && av_compare_ts(videoFrameNum, videoCodecContext->time_base, audioFrameNum, audioTimeBase) > 0)
			{
				// Allocate frame
				AVFrame* audioFrame = av_frame_alloc();
				if (!audioFrame)
					throw "av_frame_alloc failed";

				audioFrame->nb_samples = audioCodecContext->frame_size;
				audioFrame->format = STREAM_AUDIO_SAMPLE_FORMAT_MOVIE;
				av_channel_layout_default(&audioFrame->ch_layout, STREAM_AUDIO_CHANNELS);
				audioFrame->sample_rate = STREAM_AUDIO_SAMPLE_RATE;

				if (av_frame_get_buffer(audioFrame, 0) < 0)
					throw "av_frame_get_buffer failed";

				if (av_frame_make_writable(audioFrame) < 0)
					throw "av_frame_make_writable failed";

				struct FrameSound
				{
					const int16_t* data;
					IntType samples;
					uint64_t offset = 0;
					RealType pitch;
					BoolType plane, spatial, loop = false;
					RealType firstSecond = 0, start = 0, duration = 0;
					float gain[2];
				};
				QVector<FrameSound> frameSounds;
				IntType frameSize = audioCodecContext->frame_size;
				IntType frameStart = audioFrameNum * frameSize;
				RealType projectStart = 0;
				BoolType hasPlane = false;

				for (MovieSound* sound : movieSounds)
				{
					if (!sound->sound || sound->sound->samples <= 0 ||
						sound->sound->samples > sound->sound->pcm.size() / (2 * IntType(sizeof(int16_t))))
						continue;

					FrameSound entry;
					entry.data = (const int16_t*)sound->sound->pcm.constData();
					entry.samples = sound->sound->samples;
					entry.pitch = sound->pitch;
					entry.plane = sound->plane;
					RealType volume = sound->volume;
					obj_timeline* timeline;

					if (entry.plane)
					{
						timeline = ObjTypeOpt(obj_timeline, sound->timelineId);
						if (!timeline || !timeline->value_inherit[e_value_VISIBLE] || sound->videoDuration <= 0)
							continue;

						if (!hasPlane)
						{
							projectStart = (RealType)global::_app->exportmovie_marker_start / global::_app->project_tempo;
							hasPlane = true;
						}

						entry.firstSecond = sound->firstFrame / global::_app->project_tempo;
						entry.start = timeline->video_start;
						entry.duration = sound->videoDuration;
						entry.loop = timeline->video_loop;
						volume = timeline->video_volume;
					}
					else
					{
						if (!(sound->pitch > 0) || !std::isfinite(sound->pitch))
							continue;

						RealType period = entry.samples / sound->pitch;
						if (!(period >= 1 && period < 0x1p64) ||
							audioFrameNum < sound->frame ||
							audioFrameNum >= sound->frame + entry.samples / frameSize / sound->pitch - sound->start + sound->end)
							continue;

						entry.offset = ((audioFrameNum - sound->frame + sound->start) * frameSize) % uint64_t(period);
						timeline = ObjTypeOpt(obj_timeline, sound->timelineId);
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
							sample = (sound.offset + s) * sound.pitch;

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

				audioFrame->pts = av_rescale_q(audioFrameNum++, audioTimeBase, audioCodecContext->time_base);

				// Submit frame and encode
				Encode(audioCodecContext, audioFrame, audioStream);

				// Cleanup audio
				av_frame_free(&audioFrame);
			}

			return 0;
		}
		catch (const char* err)
		{
			log({ err });
			WARNING(err);

			return -1;
		}
	}

	RealType lib_movie_done()
	{
		try
		{
			// Flush video & audio
			Encode(videoCodecContext, nullptr, videoStream);

			if (audioEnabled)
				Encode(audioCodecContext, nullptr, audioStream);

			// Write the trailer
			if (av_write_trailer(outContext) < 0)
				throw "av_write_trailer failed";

			// Close video
			sws_freeContext(videoSwsContext);
			avcodec_close(videoCodecContext);

			// Close audio
			if (audioEnabled)
			{
				avcodec_close(audioCodecContext);

				for (MovieSound* snd : movieSounds)
					delete snd;
				
				movieSounds.clear();
			}

			// Close the output file.
			if (avio_close(outContext->pb) < 0)
				throw "avio_close failed";

			// Free the stream
			avformat_free_context(outContext);

			deleteArrayAndReset(videoFrameData);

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
