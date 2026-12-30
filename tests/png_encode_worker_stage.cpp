#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageWriter>
#include <QSaveFile>
#include <QTemporaryDir>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace
{
	constexpr qint64 ByteLimit = 64LL * 1024 * 1024;
	constexpr size_t SlotLimit = 2;

	void check(bool ok, const char* message)
	{
		if (!ok)
			qFatal("%s", message);
	}

	QByteArray bytes(const QString& path)
	{
		QFile file(path);
		check(file.open(QIODevice::ReadOnly), "could not read fixture output");
		return file.readAll();
	}

	struct Frame
	{
		int ordinal;
		int level;
		QString directory;
		QImage image;
		qint64 size;
	};

	struct Result
	{
		int ordinal;
		qint64 size;
		std::unique_ptr<QTemporaryDir> stage;
		bool saved = false;
	};

	QString target(const QString& directory, int ordinal)
	{
		return QDir(directory).filePath(QString("frame_%1.png").arg(ordinal, 2, 10, QLatin1Char('0')));
	}

	bool unused(const QString& directory, const QString& path)
	{
		QFileInfo info(path);
		return QFileInfo(directory).isDir() && QFileInfo(directory).canonicalFilePath() == directory &&
			!info.exists() && !info.isSymLink();
	}

	Result encode(Frame&& frame)
	{
		Result result{frame.ordinal, frame.size, std::make_unique<QTemporaryDir>(
			QDir(frame.directory).filePath(".frame-XXXXXX"))};
		if (!result.stage->isValid())
			return result;
		QSaveFile output(result.stage->filePath("frame.png"));
		if (!output.open(QIODevice::WriteOnly))
			return result;
		bool wrote;
		if (frame.level < 0)
			wrote = frame.image.save(&output, "png");
		else
		{
			QImageWriter writer(&output, "png");
			if (!writer.supportsOption(QImageIOHandler::CompressionRatio))
				return result;
			writer.setCompression((frame.level * 91 + 8) / 9);
			wrote = writer.write(frame.image);
		}
		result.saved = wrote && output.commit();
		return result;
	}

	bool publish(const QString& directory, Result& result, int expected)
	{
		const QString path = target(directory, expected);
		if (!result.saved || result.ordinal != expected || !unused(directory, path) ||
			!QFile::rename(result.stage->filePath("frame.png"), path))
		{
			if (result.stage && result.stage->isValid())
				result.stage->setAutoRemove(false);
			return false;
		}
		return true;
	}

	struct Latch
	{
		std::mutex mutex;
		std::condition_variable cv;
		bool entered = false;
		bool released = false;

		void pause()
		{
			std::unique_lock<std::mutex> lock(mutex);
			entered = true;
			cv.notify_all();
			cv.wait(lock, [&] { return released; });
		}

		void waitEntered()
		{
			std::unique_lock<std::mutex> lock(mutex);
			cv.wait(lock, [&] { return entered; });
		}

		void release()
		{
			std::lock_guard<std::mutex> lock(mutex);
			released = true;
			cv.notify_all();
		}
	};

	class Encoder
	{
		std::mutex mutex;
		std::condition_variable cv;
		std::deque<Frame> pending;
		std::deque<Result> ready;
		size_t outstandingCount = 0, peakSlots = 0;
		qint64 outstandingBytes = 0, peakBytes = 0;
		bool stopped = false;
		Latch* latch;
		std::thread worker;

		void run()
		{
			for (;;)
			{
				std::optional<Frame> frame;
				{
					std::unique_lock<std::mutex> lock(mutex);
					cv.wait(lock, [&] { return stopped || !pending.empty(); });
					if (stopped)
						return;
					frame.emplace(std::move(pending.front()));
					pending.pop_front();
				}
				if (latch)
					latch->pause();
				Result result = encode(std::move(*frame));
				frame.reset();
				{
					std::lock_guard<std::mutex> lock(mutex);
					if (stopped)
						return;
					ready.push_back(std::move(result));
				}
				cv.notify_all();
			}
		}

	public:
		explicit Encoder(Latch* latch = nullptr) : latch(latch), worker([this] { run(); }) {}
		Encoder(const Encoder&) = delete;
		Encoder& operator=(const Encoder&) = delete;
		~Encoder() { cancel(); join(); }

		bool submit(const QImage& source, int ordinal, int level, const QString& directory)
		{
			const qint64 size = source.sizeInBytes();
			std::lock_guard<std::mutex> lock(mutex);
			if (stopped || source.isNull() || size <= 0 || size > ByteLimit - outstandingBytes || outstandingCount >= SlotLimit)
				return false;
			QImage copy = source.copy();
			check(!copy.isNull() && copy.sizeInBytes() == size, "independent image capture failed");
			pending.push_back(Frame{ordinal, level, directory, std::move(copy), size});
			++outstandingCount;
			outstandingBytes += size;
			peakSlots = std::max(peakSlots, outstandingCount);
			peakBytes = std::max(peakBytes, outstandingBytes);
			cv.notify_all();
			return true;
		}

		std::optional<Result> take()
		{
			std::unique_lock<std::mutex> lock(mutex);
			cv.wait(lock, [&] { return stopped || !ready.empty(); });
			if (stopped)
				return std::nullopt;
			Result result = std::move(ready.front());
			ready.pop_front();
			--outstandingCount;
			outstandingBytes -= result.size;
			return std::optional<Result>(std::move(result));
		}

		void cancel()
		{
			{
				std::lock_guard<std::mutex> lock(mutex);
				stopped = true;
				pending.clear();
				ready.clear();
				cv.notify_all();
			}
			if (latch)
				latch->release();
		}

		void join()
		{
			if (worker.joinable())
				worker.join();
		}

		size_t maxSlots() const { return peakSlots; }
		qint64 maxBytes() const { return peakBytes; }
	};

	QString directory(const QString& root, const QString& name)
	{
		const QDir parent(root);
		check(parent.mkdir(name), "new fixture directory unavailable");
		const QString path = QFileInfo(parent.filePath(name)).canonicalFilePath();
		check(!path.isEmpty(), "fixture directory not canonical");
		return path;
	}

	struct Trial
	{
		qint64 ns;
		size_t peakCount;
		qint64 bytes;
	};

	Trial trial(const std::vector<QImage>& images, const QString& root, int level, bool threaded)
	{
		QElapsedTimer clock;
		clock.start();
		size_t peakSlots = 0;
		qint64 peakBytes = 0;
		if (!threaded)
		{
			for (int i = 0; i < int(images.size()); ++i)
			{
				Result result = encode(Frame{i + 1, level, root, images[i], images[i].sizeInBytes()});
				check(publish(root, result, i + 1), "serial publish failed");
			}
		}
		else
		{
			Encoder worker;
			int submitted = 0, published = 0;
			while (published < int(images.size()))
			{
				while (submitted < int(images.size()) &&
					worker.submit(images[submitted], submitted + 1, level, root))
					++submitted;
				check(submitted > published, "worker made no progress within bound");
				auto result = worker.take();
				check(result && publish(root, *result, published + 1), "worker FIFO publish failed");
				++published;
			}
			worker.cancel();
			worker.join();
			peakSlots = worker.maxSlots();
			peakBytes = worker.maxBytes();
		}
		const qint64 elapsed = clock.nsecsElapsed();
		check(QDir(root).entryList(QDir::Files).size() == int(images.size()) &&
			QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty(), "output count or staging cleanup differs");
		return Trial{elapsed, peakSlots, peakBytes};
	}

	void compare(const QString& a, const QString& b, int count)
	{
		for (int i = 1; i <= count; ++i)
			check(bytes(target(a, i)) == bytes(target(b, i)), "PNG bytes differ");
	}
}

int main(int argc, char** argv)
{
	QCoreApplication app(argc, argv);
	check(argc == 3, "usage: png worker stage captured-directory new-output-directory");
	const QString capture = QFileInfo(QString::fromLocal8Bit(argv[1])).canonicalFilePath();
	const QString requested = QString::fromLocal8Bit(argv[2]);
	check(!capture.isEmpty() && !QFileInfo(requested).exists(), "invalid disposable fixture paths");
	check(QDir().mkdir(requested), "could not create disposable worker fixture");
	const QString root = QFileInfo(requested).canonicalFilePath();
	check(!root.isEmpty(), "worker fixture directory not canonical");
	std::vector<QImage> images;
	for (const QString& name : QDir(capture).entryList(QStringList{"frame_*.png"}, QDir::Files, QDir::Name))
	{
		QImage image(QDir(capture).filePath(name));
		check(!image.isNull() && image.width() == 1280 && image.height() == 720, "expected native HD capture");
		image = image.convertToFormat(QImage::Format_RGBA8888);
		check(image.sizeInBytes() == 1280 * 720 * 4, "unexpected native RGBA stride");
		images.push_back(std::move(image));
	}
	check(images.size() == 12, "expected 12 native animated PNG frames");
	const QString reference = directory(root, "serial-default");
	trial(images, reference, -1, false);
	compare(capture, reference, 12);

	for (int level : {0, 1, 9})
	{
		const QString serial = directory(root, QString("serial-%1").arg(level));
		const QString worker = directory(root, QString("worker-%1").arg(level));
		trial(images, serial, level, false);
		const Trial measured = trial(images, worker, level, true);
		check(measured.peakCount == 2 && measured.bytes == 2 * images[0].sizeInBytes(), "worker bound not exercised");
		compare(serial, worker, 12);
		for (int i = 1; i <= 12; ++i)
			{
				const QImage decoded = QImage(target(serial, i)).convertToFormat(QImage::Format_RGBA8888);
				check(decoded.size() == images[i - 1].size() && decoded.sizeInBytes() == images[i - 1].sizeInBytes() &&
					std::memcmp(decoded.constBits(), images[i - 1].constBits(), size_t(decoded.sizeInBytes())) == 0,
					"compression changed RGBA");
			}
	}

	const QString cancelled = directory(root, "cancelled");
	Latch gate;
	{
		Encoder worker(&gate);
		check(worker.submit(images[0], 1, -1, cancelled), "cancel first submit");
		gate.waitEntered();
		check(worker.submit(images[1], 2, -1, cancelled), "cancel second submit");
		check(!worker.submit(images[2], 3, -1, cancelled), "worker exceeded slot bound");
		worker.cancel();
		gate.release();
		worker.join();
		check(!worker.take(), "cancelled worker returned a publishable frame");
	}
	check(QDir(cancelled).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty(), "cancel left a file or temporary directory");

	const QString collision = directory(root, "collision");
	{
		Encoder worker;
		check(worker.submit(images[0], 1, -1, collision), "collision submit");
		auto result = worker.take();
		check(result && result->saved, "collision encode failed");
		QFile occupied(target(collision, 1));
		check(occupied.open(QIODevice::WriteOnly | QIODevice::NewOnly) && occupied.write("sentinel") == 8, "could not place disposable sentinel");
		occupied.close();
		check(!publish(collision, *result, 1), "overwrote occupied target");
		check(bytes(target(collision, 1)) == "sentinel" && bytes(result->stage->filePath("frame.png")) == bytes(target(reference, 1)), "collision lost output or staged recovery");
		worker.cancel();
		worker.join();
	}

	const QString bounds = directory(root, "bounds");
	{
		QImage large(3840, 2160, QImage::Format_RGBA8888);
		large.fill(0xff123456);
		Latch blocked;
		Encoder worker(&blocked);
		check(worker.submit(large, 1, -1, bounds), "4K first submit");
		blocked.waitEntered();
		check(worker.submit(large, 2, -1, bounds), "4K second submit");
		check(!worker.submit(large, 3, -1, bounds), "4K bound exceeded");
		check(worker.maxSlots() == 2 && worker.maxBytes() == 2 * large.sizeInBytes() && worker.maxBytes() <= ByteLimit, "4K byte bound differs");
		worker.cancel();
		blocked.release();
		worker.join();
	}
	check(QDir(bounds).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty(), "4K cancel left files");

	for (int i = 0; i < 12; ++i)
	{
		const bool threaded = (i % 4 == 1 || i % 4 == 2) != ((i / 4) % 2 != 0);
		const QString name = directory(root, QString("trial-%1").arg(i));
		const Trial measured = trial(images, name, -1, threaded);
		compare(reference, name, 12);
		std::printf("png worker trial %s %s %d wall_ns %lld peak_slots %zu peak_bytes %lld\n",
			i < 4 ? "warmup" : "timed", threaded ? "worker" : "serial", i,
			static_cast<long long>(measured.ns), measured.peakCount, static_cast<long long>(measured.bytes));
		std::fflush(stdout);
	}
	std::puts("native Qt PNG worker exact default and levels 0/1/9, FIFO, cancellation, 4K memory bound and collision retention passed");
	return 0;
}
