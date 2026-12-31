#pragma once

#include <QImage>
#include <QString>

struct AVFormatContext;
struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwsContext;

namespace CppProject
{
	class Video
	{
	public:
		explicit Video(const QString& filename);
		~Video();
		Video(const Video&) = delete;
		Video& operator=(const Video&) = delete;

		bool FrameAt(double seconds);
		bool valid = false;
		bool hasAudio = false;
		double duration = 0;
		QImage image;
		QString error;

	private:
		bool ReadFrame(double& seconds);
		bool ConvertFrame(AVFrame* selected, QImage& output);
		AVFormatContext* format = nullptr;
		AVCodecContext* codec = nullptr;
		AVFrame* frame = nullptr;
		AVFrame* selected = nullptr;
		AVPacket* packet = nullptr;
		SwsContext* scaler = nullptr;
		int stream = -1;
		bool draining = false;
		bool packetPending = false;
		double currentTime = -1;
		double nextTime = -1;
		bool nextPending = false;
	};
}
